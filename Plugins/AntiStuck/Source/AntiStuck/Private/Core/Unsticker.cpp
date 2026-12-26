#include "Core/Unsticker.h"

#include "Core/RecoveryPlanner.h"

#include <algorithm>

namespace reuse::antistuck
{
namespace
{
constexpr double LongestEpisode = 25;
constexpr double BetweenRelocations = 10;
constexpr double FirstPatience = 5;
constexpr double LongestPatience = 60;
/** Coming back to a place more often than this in a short time, it is going round in circles. */
constexpr int MostReturns = 3;
/** In cm/s. Whoever moves faster than this is walking. */
constexpr double SlowestWalk = 20;

bool IsTrouble(Motion State)
{
	return State == Motion::Stuck || State == Motion::Jittering || State == Motion::Orbiting || State == Motion::Jammed;
}

bool IsMoving(Motion State)
{
	return State == Motion::Flowing || State == Motion::Slowed;
}
}

Unsticker::Unsticker(std::uint32_t InSeed, const Settings& InSettings)
	: Config(InSettings.Sanitized()), Seed(InSeed), Watch(InSettings) {}
Unsticker::~Unsticker() = default;
Unsticker::Unsticker(Unsticker&&) noexcept = default;
Unsticker& Unsticker::operator=(Unsticker&&) noexcept = default;

void Unsticker::Reset()
{
	Watch.Reset();
	Phase = Stage::Watching;
	bStarted = false;
	Seen = {};
	Doing = Action::None;
	Doable.reset();
	Found.reset();
	Search.reset();
	bInFlight = false;
	IdleTime = Unasked = 0;
}

int Unsticker::QueueDepth() const
{
	// Nobody should wait behind a character that does not know how to go on.
	return Phase == Stage::GivenUp ? 2 * Config.MaxQueueDepth : Watch.QueueDepth();
}

Contact Unsticker::Look(const Vec& Feet, const Vec& Heading, const Body& Size, World& Around) const
{
	Contact Touch;
	Touch.bKnown = true;
	const auto Move = [&](const Vec& Way, double Lift)
	{
		const double Radius = Size.Radius - 1.5;
		return Around.Sweep(Feet.Up(Lift), (Feet + Way).Up(Lift), Radius, std::max(Size.Height - Lift - 1.5, 2 * Radius), false);
	};
	const SweepHit Front = Move(Heading * 8, 2.5);
	Touch.bInside = Front.bInside;
	Touch.bWorld = Front.bHit && !Front.bInside && Front.Normal.Dot2(Heading) < -0.2 && Front.Normal.Z < 0.7;

	Neighbour Others[16];
	const int Num = Around.FindNeighbours(Feet, 0.8 * Size.Radius, Others, 16);
	Touch.bPeerParked = true;
	// Close to its goal it is just part of the crowd around it.
	Touch.bGoesFirst = Left > 4 * Size.Radius;
	for (int I = 0; I < Num; ++I)
	{
		const Vec To = Others[I].Feet - Feet;
		const double Gap = To.Length2() - Size.Radius - Others[I].Radius;
		if (To.Unit2().Dot2(Heading) < 0.1 || std::fabs(To.Z) > Size.Height
			|| (Touch.bWorld && Move(To.Unit2() * std::max(Gap, 1.0), Size.StepHeight).bHit))
		{
			continue; // Beside or behind it, or on the other side of the obstacle.
		}
		Touch.PeerDepth = Touch.bPeer ? std::min(Touch.PeerDepth, Others[I].QueueDepth) : Others[I].QueueDepth;
		Touch.bPeerParked = Touch.bPeerParked && Others[I].bParked;
		Touch.bGoesFirst = Touch.bGoesFirst && Others[I].DistanceLeft > Left;
		Touch.bPeer = true;
	}
	return Touch;
}

void Unsticker::Describe(const Sample& Now, const Body& Size, World& Around, Situation& Who)
{
	if (!Search && (Now.bHasPath || !Now.bHasGoal || !Around.HasNav() || !Around.FindRoute(Now.Feet, Now.Goal, Route)))
	{
		Route.clear();
	}
	Who.Feet = Now.Feet;
	Who.Heading = Now.Desired.Unit2();
	if (Who.Heading.Length2() < 0.5)
	{
		Who.Heading = StartHeading;
	}
	Who.State = Watch.GetMotion();
	Who.bWedgedInAir = Watch.IsWedgedInAir() || (bWedged && !Now.bGrounded);
	Who.bHasGoal = Now.bHasGoal;
	Who.Goal = Now.Goal;
	Who.bHasPath = Now.bHasPath;
	Who.Target = Now.bHasPath || Route.size() < 2 ? Now.Target : Route[1];
	Who.Route = Route;
	Who.DistanceLeft = Left;
	Who.bHasAnchor = bHasAnchor;
	Who.Anchor = Anchor;
	Who.Size = Size;
	Who.Seed = Seed;
	Who.Where = Where;
}

void Unsticker::Begin(const Sample& Now, const Body& Size, World& Around, PlaceMemory& Places, Command& Result)
{
	StartFeet = Now.Feet;
	StartHeading = Now.Desired.Unit2();
	StartGoal = Now.Goal;
	bStartGoal = Now.bHasGoal;
	StartRemaining = Now.Remaining;
	bStartPath = Now.bHasPath;
	StartTime = Clock;
	Search.reset();
	bWedged = Watch.IsWedgedInAir();
	if (bIdleStart)
	{
		Vec Nav;
		Around.NearestNav(Now.Feet, Config.MaxLocalWalk, Nav);
		StartHeading = (Nav - Now.Feet).Unit2();
	}

	Situation Who;
	Describe(Now, Size, Around, Who);
	Found = std::make_unique<Diagnosis>(Planner(Around, Who, Config, Places).Diagnose());
	Why = Found->Why;
	Where = Places.Confirm(StartFeet, StartHeading, Why, Clock);
	Places.Describe(Where, Found->Height, Size.StepHeight, Found->WidthLeft, Found->WidthRight,
		Found->Object ? Around.ObjectName(Found->Object) : std::string());
	const auto IsReturn = [&](const Visit& V)
	{
		return !V.bSure && Clock - V.End < 20 + Patience && Where.Index == V.Where.Index && Where.Serial == V.Where.Serial;
	};
	const auto Before = std::find_if(Visits.begin(), Visits.end(), IsReturn);
	if (Before != Visits.end())
	{
		// It got away and came straight back, so what seemed to work did not. Go on with the rest.
		Here = static_cast<std::size_t>(Before - Visits.begin());
		Before->Returns += !Before->bCutShort;
		Before->bCutShort = false;
		if (Before->Did != Action::None)
		{
			Places.Learn(Where, Before->Did, false, nullptr);
		}
	}
	else
	{
		const auto Oldest = std::min_element(Visits.begin(), Visits.end(), [](const Visit& A, const Visit& B) { return A.End < B.End; });
		Here = static_cast<std::size_t>(Oldest - Visits.begin());
		*Oldest = {};
		Oldest->Where = Where;
	}
	Doing = Action::None;
	Phase = Stage::Planning;
	Result.bBecameStuck = true;
	Watch.Reset();
}

void Unsticker::PlanNext(const Sample& Now, const Body& Size, World& Around, PlaceMemory& Places, double Dt, Command& Result)
{
	if (!Now.bGrounded && !bWedged)
	{
		return;
	}
	if (IsCalledOff())
	{
		CallOff(Now, Size, Around, Places, Result);
		return;
	}
	if (!Around.MayPlanNow())
	{
		StartTime += Dt; // Waiting for its turn is no reason to give up.
		return;
	}

	Situation Who;
	Describe(Now, Size, Around, Who);
	Planner Plans(Around, Who, Config, Places);
	if (!Search && (Now.Feet - StartFeet).Length() > 0.5 * Size.Radius && Found->Why != Cause::CrowdJam)
	{
		*Found = Plans.Diagnose(); // An action has moved it; the obstacle looks different from here.
	}
	Action Best = Search ? Doing : Action::None; // A search that takes several updates goes on first.
	double BestChance = 0, Prior = 0.7;
	for (const Action* A = Planner::Ladder(Found->Why); !Search && *A != Action::None; ++A, Prior -= 0.1)
	{
		const double Chance = Places.Expect(Where, *A, Prior);
		if (*A != Action::Relocate && !HasTried(*A) && Chance > BestChance)
		{
			Best = *A;
			BestChance = Chance;
		}
	}
	if (Best == Action::None || Clock - StartTime > LongestEpisode || Visits[Here].Returns >= MostReturns)
	{
		// Always last, however well it worked before.
		if (!TryRelocate(Plans, Result))
		{
			GiveUp(Places, Result);
		}
		return;
	}

	Doing = Best;
	Plan Next;
	const Verdict Outcome = Plans.Make(Best, *Found, Best == Action::Detour ? Visits[Here].Detours : 0, Search, Next);
	if (Outcome == Verdict::Working)
	{
		return;
	}
	if (Best != Action::Detour || ++Visits[Here].Detours >= Planner::DetourRounds)
	{
		Visits[Here].Tried |= 1u << static_cast<int>(Best);
		if (Outcome == Verdict::Impossible && Found->Why != Cause::CrowdJam)
		{
			Places.RuleOut(Where, Best);
		}
	}
	if (Outcome == Verdict::Impossible)
	{
		return; // The next update tries the next one.
	}
	Result.bStartedAction = true;
	PhaseTime = Holding = SinceCloser = 0;
	BestDistance = 1e18;
	Leg = 0;
	bInFlight = false;
	Doable = std::make_unique<Plan>(std::move(Next));
	Phase = Stage::Acting;
}

bool Unsticker::TryRelocate(Planner& Plans, Command& Result)
{
	Plan Next;
	if (*Planner::Ladder(Found->Why) == Action::None || Clock - LastRelocated < BetweenRelocations
		|| !Plans.MakeRelocation(NextRefuge, Next))
	{
		return false;
	}
	Doing = Action::Relocate;
	Result.bStartedAction = true;
	Result.What = Command::Kind::Teleport;
	Result.Destination = Next.Way.front();
	Result.bRepath = true;
	LastRelocated = Clock;
	PhaseTime = 0;
	Phase = Stage::Verifying;
	Watch.Reset();
	return true;
}

void Unsticker::Act(const Sample& Now, const Body& Size, World& Around, PlaceMemory& Places, double Dt, Command& Result)
{
	const Plan& Course = *Doable;
	PhaseTime += Dt;
	Result.StepHeight = Course.StepHeight;
	Result.bThroughCharacters = Course.bThroughCharacters;
	if (bInFlight)
	{
		// Many characters brake in the air, so it must be told to fly on.
		Result.What = Command::Kind::Fly;
		Result.Velocity = (Course.Way.back() - Now.Feet).Dot2(Course.Launch) > 0 ? Vec{Course.Launch.X, Course.Launch.Y, 0} : Vec{};
		bLeftGround |= !Now.bGrounded;
		Airtime += Dt;
		if (bLeftGround && Now.bGrounded)
		{
			bInFlight = false;
			const bool bShort = (Course.Way.back() - Now.Feet).Dot2(Course.Launch) > 0;
			Leg = bShort ? Leg + 1 : Course.Way.size();
		}
		else if (Airtime > (bLeftGround ? 1.5 * Course.FlightTime + 1 : 0.5))
		{
			Fail(Places, true);
		}
		if (bInFlight || Phase != Stage::Acting)
		{
			return;
		}
	}
	if (IsCalledOff())
	{
		CallOff(Now, Size, Around, Places, Result);
		return;
	}
	if (PhaseTime > Course.TimeLimit)
	{
		Fail(Places, true);
		return;
	}
	if (!Now.bGrounded && !Course.bLaunch)
	{
		return; // It walked off a ledge, or something hit it.
	}
	if (Holding > 0)
	{
		Holding -= Dt;
		Result.What = Command::Kind::Hold;
		return;
	}

	while (Leg < Course.Way.size())
	{
		const Vec To = Course.Way[Leg] - Now.Feet;
		const double Distance = To.Length2();
		if (Distance > Plan::ReachedWithin(Size.Radius))
		{
			if (Distance < BestDistance - 2)
			{
				BestDistance = Distance;
				SinceCloser = 0;
			}
			else if ((SinceCloser += Dt) > 0.35 && Clock >= NextPeerLook)
			{
				NextPeerLook = Clock + 0.1;
				const bool bPeer = Look(Now.Feet, To.Unit2(), Size, Around).bPeer;
				if (bPeer && Config.bMaySqueeze && !Course.bThroughCharacters)
				{
					Doable->bThroughCharacters = Result.bThroughCharacters = true;
					SinceCloser = 0;
				}
				else if (SinceCloser > 0.7)
				{
					if (bPeer)
					{
						Found->Why = Cause::CrowdJam; // The action itself is not to blame.
					}
					else if ((Now.Feet - StartFeet).Length2() > Size.Radius)
					{
						Places.Confirm(Now.Feet, To.Unit2(), Cause::Wall, Clock); // This way is no good either.
					}
					Fail(Places, !bPeer);
					return;
				}
			}
			Result.What = Command::Kind::Steer;
			Result.Velocity = To.Unit2() * std::min(Size.Speed * Course.SpeedScale, Distance / std::max(Dt, 0.005));
			return;
		}
		BestDistance = 1e18;
		SinceCloser = 0;
		if (Leg == 0 && Course.bLaunch)
		{
			Result.What = Command::Kind::Launch;
			Result.Velocity = Course.Launch;
			bInFlight = true;
			bLeftGround = false;
			Airtime = 0;
			return;
		}
		if (Leg++ == 0 && Course.Hold > 0)
		{
			Holding = Course.Hold;
			Result.What = Command::Kind::Hold;
			return;
		}
		if (Course.bRoute && Leg < Course.Way.size())
		{
			Situation Who;
			Who.Feet = Now.Feet;
			Who.Size = Size;
			Prober Probe(Around, Who, Config);
			Vec End;
			const double Goal = (Now.Goal - Now.Feet).Length2();
			if (!Now.bHasPath && Now.bHasGoal && ((Now.Goal - StartGoal).Length() > 500
				|| (Goal < 1500 && Probe.Walk(Now.Feet, Now.Goal, End) && std::fabs(End.Z - Now.Goal.Z) < 100)))
			{
				break; // The goal has moved, or come into reach of a character that only walks straight.
			}
			// Only the beginning of a long route was tested, and corners of a navmesh can be too tight.
			Vec& Next = Doable->Way[Leg];
			Probe.Fit(Next, (Next - Now.Feet).Unit2().Side());
		}
	}
	Result.bRepath = true;
	Phase = Stage::Verifying;
	PhaseTime = 0;
	Watch.Reset();
}

bool Unsticker::IsAhead(const Sample& Now, const Body& Size) const
{
	return bIdleStart || Doing == Action::Relocate || (Now.Feet - StartFeet).Dot2(StartHeading) > 1.5 * Size.Radius;
}

bool Unsticker::HasPassed(const Sample& Now, const Body& Size, World& Around) const
{
	const Vec Moved = Now.Feet - StartFeet;
	const double Radius = Size.Radius;
	if (Why == Cause::Embedded)
	{
		return Moved.Length() > Radius;
	}
	if (bIdleStart)
	{
		Vec Nav;
		return Around.NearestNav(Now.Feet, 0.7 * Radius, Nav);
	}
	if (Doing == Action::Relocate)
	{
		return Moved.Length2() > 1.5 * Radius;
	}
	const bool bSameGoal = bStartGoal && Now.bHasGoal && (Now.Goal - StartGoal).Length() < 100;
	return IsAhead(Now, Size) || Moved.Length() > 6 * Radius
		|| (bSameGoal && bStartPath && Now.bHasPath && Now.Remaining < StartRemaining - std::max(1.5 * Radius, 50.0)
			&& Moved.Length() > Radius);
}

void Unsticker::Verify(const Sample& Now, const Body& Size, World& Around, PlaceMemory& Places, double Dt, Command& Result)
{
	const Motion State = Watch.GetMotion();
	if (State != Motion::Queued && Now.bGrounded)
	{
		PhaseTime += Dt;
	}
	const bool bPassed = Now.bGrounded && HasPassed(Now, Size, Around);
	if (IsTrouble(State) || (PhaseTime > 0.4 && Watch.IsHeldAtOnce()))
	{
		if (bPassed)
		{
			Finish(Places, true, IsAhead(Now, Size), Result); // Past this place, and stuck at the next one.
		}
		else
		{
			Fail(Places, State != Motion::Jammed);
		}
		return;
	}
	if (IsCalledOff())
	{
		CallOff(Now, Size, Around, Places, Result);
	}
	else if (bPassed && (bIdleStart || (IsMoving(State) && PhaseTime > 0.3)))
	{
		Finish(Places, true, IsAhead(Now, Size), Result);
	}
	else if (PhaseTime > 4)
	{
		Fail(Places, true);
	}
	else if (Clock - StartTime > LongestEpisode)
	{
		Finish(Places, false, true, Result); // Nothing is wrong now; it waits in a queue.
	}
}

void Unsticker::CallOff(const Sample& Now, const Body& Size, World& Around, PlaceMemory& Places, Command& Result)
{
	const bool bCloser = bStartGoal && (Now.Feet - StartGoal).Length() < (StartFeet - StartGoal).Length() - Size.Radius;
	const bool bWorked = Phase != Stage::Planning && (bCloser || HasPassed(Now, Size, Around));
	Finish(Places, bWorked, bWorked, Result);
	Visits[Here].bCutShort = !bWorked;
}

void Unsticker::Finish(PlaceMemory& Places, bool bWorked, bool bSure, Command& Result)
{
	if (bWorked)
	{
		const Vec* Hint = Doing == Action::Detour && Doable ? &Doable->Way.back() : nullptr;
		Places.Learn(Where, Doing, true, Hint);
		Places.NoteEnd(Where, true);
		Result.bFreed = true;
	}
	Doable.reset();
	Phase = Stage::Watching;
	Visits[Here].End = Clock;
	Visits[Here].Did = Doing;
	Visits[Here].bSure = bSure;
}

void Unsticker::Fail(PlaceMemory& Places, bool bCounts)
{
	if (bCounts)
	{
		Places.Learn(Where, Doing, false, nullptr);
	}
	Doable.reset();
	Search.reset();
	bInFlight = false;
	Phase = Stage::Planning;
	Watch.Reset();
}

void Unsticker::GiveUp(PlaceMemory& Places, Command& Result)
{
	const bool bAgain = Visits[Here].Returns > 0 || (StartFeet - LastGivenUp).Length() < 200;
	Patience = Patience > 0 && bAgain ? std::min(2 * Patience, LongestPatience) : FirstPatience;
	LastGivenUp = StartFeet;
	RetryAt = Clock + Patience;
	NextLook = Clock + 0.5;
	Places.NoteEnd(Where, false);
	Visits[Here].End = Clock;
	Visits[Here].Did = Action::None;
	Visits[Here].bSure = false;
	Result.bGaveUp = true;
	Doing = Action::None;
	Search.reset();
	Phase = Stage::GivenUp;
	Watch.Reset();
}

void Unsticker::Wait(const Sample& Now, const Body& Size, World& Around, PlaceMemory& Places, Command& Result)
{
	if ((Now.Feet - StartFeet).Length() > 3 * Size.Radius && IsMoving(Watch.GetMotion()))
	{
		// Something moved it. Only a real step ahead counts as success.
		Visits[Here].bSure = Result.bFreed = HasPassed(Now, Size, Around);
		Phase = Stage::Watching;
		return;
	}
	if (IdleTime > 1 && !bIdleStart)
	{
		Phase = Stage::Watching;
		return;
	}
	if (Clock < NextLook || (!Now.bGrounded && !bWedged) || !Around.MayPlanNow())
	{
		return;
	}
	NextLook = Clock + 0.5;
	if (Clock >= RetryAt)
	{
		StartTime = Clock;
		Seed += 0x9E37; // Choose differently this time.
		Visits[Here].Tried = 0;
		Visits[Here].Detours = 0;
		Visits[Here].Returns = std::min(Visits[Here].Returns, MostReturns - 1);
		Search.reset();
		Phase = Stage::Planning;
		return;
	}
	Situation Who;
	Describe(Now, Size, Around, Who);
	Planner Plans(Around, Who, Config, Places);
	TryRelocate(Plans, Result); // Perhaps nobody is looking now.
}

bool Unsticker::FarFromNav(const Sample& Now, const Body& Size, World& Around)
{
	if (!Config.bReturnToNavmesh || !bHasWalked || IdleTime < 3 || Clock < NextNavLook || !Now.bGrounded)
	{
		return false;
	}
	NextNavLook = Clock + 1;
	Vec Nav;
	return Around.HasNav() && !Around.NearestNav(Now.Feet, 1.5 * Size.Radius, Nav)
		&& Around.NearestNav(Now.Feet, Config.MaxLocalWalk, Nav);
}

void Unsticker::Ride(const Vec& Carried)
{
	StartFeet = StartFeet + Carried;
	Found->Landing = Found->Landing + Carried;
	Found->Opening[0] = Found->Opening[0] + Carried;
	Found->Opening[1] = Found->Opening[1] + Carried;
	if (Search)
	{
		Search->Shift(Carried);
	}
	for (Vec& P : Route)
	{
		P = P + Carried;
	}
	for (std::size_t I = 0; Doable && I < Doable->Way.size(); ++I)
	{
		Doable->Way[I] = Doable->Way[I] + Carried;
	}
}

Command Unsticker::Update(const Sample& Now, const Body& Size, World& Around, PlaceMemory& Places)
{
	Command Result;
	if (!Now.IsValid() || !Size.IsValid())
	{
		return Result;
	}
	const double Dt = bStarted ? std::clamp(Now.Time - Clock, 0.0, 0.25) : 0;
	Clock = Now.Time;
	bStarted = true;

	if (Now.bHasPath || Now.bHasGoal)
	{
		Left = Now.bHasPath ? Now.Remaining : (Now.Goal - Now.Feet).Length();
	}

	Contact Touch;
	const bool bWants = Now.Desired.Length2() >= 1;
	IdleTime = bWants ? 0 : IdleTime + Dt;
	const double Drift = (Now.Feet - UnaskedFrom - Now.Carried).Length2();
	Unasked = !bWants && Now.bGrounded && Dt > 0 && Drift > SlowestWalk * Dt && Drift < 5 * std::max(Size.Speed, 200.0) * Dt ? Unasked + Dt : 0;
	UnaskedFrom = Now.Feet;
	bHasWalked |= bWants && Now.bHasPath;
	if (!Now.bGrounded || !Watch.WantsContact() || IsRecovering())
	{
		Seen = {};
	}
	else if (bWants)
	{
		if (Around.MayLookNow())
		{
			Seen = Look(Now.Feet, Now.Desired.Unit2(), Size, Around);
		}
		Touch = Seen;
	}
	const Motion State = Watch.Update(Now, Touch);
	Anchor = Anchor + Now.Carried;
	if (State == Motion::Flowing && Now.bGrounded)
	{
		Anchor = Now.Feet;
		bHasAnchor = true;
	}

	if (Phase != Stage::Watching && Now.Carried.Length() > 0)
	{
		Ride(Now.Carried);
	}
	switch (Phase)
	{
	case Stage::Watching:
		bIdleStart = FarFromNav(Now, Size, Around);
		if ((bIdleStart || IsTrouble(State)
			|| (Watch.IsHeldAtOnce() && Places.HasWayOut(Places.Find(Now.Feet, Now.Desired.Unit2()))))
			&& Around.MayPlanNow())
		{
			Begin(Now, Size, Around, Places, Result);
		}
		break;
	case Stage::Planning: PlanNext(Now, Size, Around, Places, Dt, Result); break;
	case Stage::Acting: Act(Now, Size, Around, Places, Dt, Result); break;
	case Stage::Verifying: Verify(Now, Size, Around, Places, Dt, Result); break;
	case Stage::GivenUp: Wait(Now, Size, Around, Places, Result); break;
	}
	if (!Result.Velocity.IsFinite() || !Result.Destination.IsFinite())
	{
		Reset();
		return {};
	}
	return Result;
}
}
