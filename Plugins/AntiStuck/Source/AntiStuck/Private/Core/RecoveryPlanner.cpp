#include "Core/RecoveryPlanner.h"

#include <algorithm>

namespace reuse::antistuck
{
namespace
{
/** Upper limit of world queries for one detour. */
constexpr int MaxDetourSweeps = 200;

Vec Turned(const Vec& V, double Degrees)
{
	const double A = Degrees * 0.017453292519943295, C = std::cos(A), S = std::sin(A);
	return {V.X * C - V.Y * S, V.X * S + V.Y * C, 0};
}
}

const Action* Planner::Ladder(Cause Why)
{
	using enum Action;
	static constexpr Action Corner[] = {Slide, SteerClear, BackOff, Detour, Relocate, None};
	static constexpr Action Blocked[] = {SteerClear, Detour, BackOff, Relocate, None};
	static constexpr Action Ledge[] = {StepUp, SteerClear, Hop, Detour, Relocate, None};
	static constexpr Action Railing[] = {SteerClear, Hop, StepUp, Detour, BackOff, Relocate, None};
	static constexpr Action Crowd[] = {Squeeze, SteerClear, BackOff, Detour, Relocate, None};
	static constexpr Action Under[] = {Detour, SteerClear, BackOff, Relocate, None};
	static constexpr Action Over[] = {SteerClear, Hop, Detour, BackOff, Relocate, None};
	static constexpr Action Loose[] = {BackOff, SteerClear, Relocate, None};
	static constexpr Action Nothing[] = {None};
	switch (Why)
	{
	case Cause::WallCorner: return Corner;
	case Cause::StepTooHigh: return Ledge;
	case Cause::LowObstacle: return Railing;
	case Cause::CrowdJam: return Crowd;
	case Cause::TargetAbove: return Under;
	case Cause::TargetBelow: return Over;
	case Cause::Embedded: return Loose;
	case Cause::None:
	case Cause::GoalUnreachable: return Nothing;
	default: return Blocked;
	}
}

void Planner::ProbeObstacle(Diagnosis& Found)
{
	const double Radius = Who.Size.Radius;
	SweepHit Front = Move(Who.Feet, Who.Feet + Who.Heading * (2 * Radius), FloorSkin);
	if (!Front.bHit || Front.Fraction * 2 * Radius > 15)
	{
		return;
	}
	Found.bObstacle = true;
	Found.Object = Front.Object;
	// Cross it squarely when it is roughly ahead.
	Vec Cross = Who.Heading;
	const Vec Into = Front.Normal.Unit2() * -1;
	if (Into.Dot2(Who.Heading) > 0.5)
	{
		const SweepHit Square = Move(Who.Feet, Who.Feet + Into * (2 * Radius), FloorSkin);
		if (Square.bHit)
		{
			Front = Square;
			Cross = Into;
		}
	}
	Found.Gap = Front.Fraction * 2 * Radius;

	const Vec Touching = Who.Feet + Cross * (Found.Gap + 10);
	for (const double Sign : {1.0, -1.0})
	{
		double& Width = Sign > 0 ? Found.WidthLeft : Found.WidthRight;
		Width = 1.5 * Radius;
		for (const double Offset : {1.5, 3.0, 5.0, 8.0, 12.0})
		{
			const Vec Shift = Cross.Side() * (Sign * Offset * Radius);
			if (!Move(Who.Feet + Shift, Touching + Shift, FloorSkin).bHit)
			{
				break;
			}
			Width = (Offset + 1) * Radius;
		}
	}

	// The lower end of a capsule is round. It must be right above the edge to feel its whole height.
	const Vec OnEdge = Who.Feet + Cross * (Found.Gap + 1.1 * Radius);
	double High = std::max(Config.MaxAssistedStep, Config.MaxHopHeight), Low = FloorSkin;
	if (High <= Low || Move(Who.Feet, OnEdge, High).bHit)
	{
		return;
	}
	while (High - Low > 2)
	{
		const double Half = 0.5 * (High + Low);
		(Move(Who.Feet, OnEdge, Half).bHit ? Low : High) = Half;
	}
	Found.Height = High;

	double TopFrom = -1;
	for (double T = Found.Gap + 0.4 * Radius; T < Found.Gap + 8 * Radius; T += 0.35 * Radius)
	{
		Vec Floor;
		if (!Around.FindFloor((Who.Feet + Cross * T).Up(High), 4, High + Config.MaxDrop, Floor))
		{
			TopFrom = -1;
			continue;
		}
		const bool bTop = Floor.Z >= Who.Feet.Z + High - 10;
		if (!bTop)
		{
			TopFrom = -1;
		}
		else if (TopFrom < 0)
		{
			TopFrom = T;
		}
		if ((bTop && (Found.bLanding || T - TopFrom < 1.05 * Radius)) || !Lands(Floor))
		{
			continue;
		}
		Found.bLanding = true;
		Found.bOnTop = bTop;
		Found.Landing = Floor;
		Vec Nav;
		if (!bTop || !Around.HasNav() || Around.NearestNav(Floor, Radius, Nav))
		{
			return;
		}
		// No path leads on from the top of this one. Look for ground behind it.
	}
}

void Planner::ProbeOpening(Diagnosis& Found)
{
	const double Radius = Who.Size.Radius;
	const Vec Across = Who.Heading.Side();
	const bool bThinPasses = !Move(Who.Feet, Who.Feet + Who.Heading * (Found.Gap + 3 * Radius), Who.Size.StepHeight, 0.5).bHit;
	const double First = Who.Seed % 2 ? 1 : -1;
	Vec Edge[2] = {Who.Feet, Who.Feet};
	bool bOpen[2] = {true, true};
	int Tries = 0;
	for (int K = 1; K <= 7 && !Found.bOpening; ++K)
	{
		for (int S = 0; S < 2 && !Found.bOpening; ++S)
		{
			const double Sign = S == 0 ? First : -First;
			Vec End;
			if (bOpen[S] && Walk(Edge[S], Edge[S] + Across * (Sign * 0.5 * Radius), Edge[S]))
			{
				if (Walk(Edge[S], Edge[S] + Who.Heading * (Found.Gap + 2.4 * Radius), End))
				{
					Found.bOpening = true;
					Found.Opening[0] = Edge[S];
					Found.Opening[1] = End;
					Tries = K;
				}
			}
			else
			{
				bOpen[S] = false;
			}
		}
	}
	if (Found.bOpening)
	{
		bCharacters = true;
		Vec End;
		const bool bFree = Walk(Who.Feet, Found.Opening[0], End) && Walk(End, Found.Opening[1], End);
		bCharacters = false;
		if (!bFree)
		{
			Found.Why = Cause::CrowdJam; // There is a way, and somebody stands in it.
			return;
		}
	}
	Found.Why = bThinPasses && (!Found.bOpening || Tries > 3) ? Cause::NarrowGap
		: Found.bOpening ? Cause::WallCorner : Cause::Wall;
}

Diagnosis Planner::Diagnose()
{
	Diagnosis Found;
	const double Radius = Who.Size.Radius;
	if (Who.State == Motion::Jammed)
	{
		Found.Why = Cause::CrowdJam;
		return Found;
	}
	const SweepHit Here = Move(Who.Feet, Who.Feet, FloorSkin, 0.75);
	if (Who.bWedgedInAir || Here.bHit)
	{
		Found.Why = Cause::Embedded;
		Found.Object = Here.Object;
		return Found;
	}
	if (Who.State == Motion::Orbiting)
	{
		Found.Why = Cause::Orbiting;
		return Found;
	}
	Vec Nav;
	if (Around.HasNav() && !Around.NearestNav(Who.Feet, 1.5 * Radius, Nav))
	{
		Found.Why = Cause::OffNavmesh;
		return Found;
	}

	ProbeObstacle(Found);
	if (Found.bLanding)
	{
		Found.Why = Found.bOnTop ? Cause::StepTooHigh : Cause::LowObstacle;
		return Found;
	}
	std::vector<Vec> Route;
	if (Who.bHasPath && Who.bHasGoal && Around.HasNav() && !Around.FindRoute(Who.Feet, Who.Goal, Route))
	{
		PathPoints(4 * Radius, Radius, Route);
		if ((Route.back() - Who.Feet).Length2() < 2.5 * Radius)
		{
			Found.Why = Cause::GoalUnreachable;
			return Found;
		}
	}
	if (Found.bObstacle)
	{
		ProbeOpening(Found);
		return Found;
	}
	const double Rise = Who.Target.Z - Who.Feet.Z;
	const bool bAtTarget = (Who.bHasPath || !Who.Route.empty()) && (Who.Target - Who.Feet).Length2() < 2 * Radius;
	Vec Floor;
	if (Rise > Who.Size.StepHeight && bAtTarget)
	{
		Found.Why = Cause::TargetAbove;
	}
	else if (!Around.FindFloor(Who.Feet + Who.Heading * (1.3 * Radius), Who.Size.StepHeight, Who.Size.StepHeight, Floor)
		|| (Rise < -Who.Size.StepHeight && bAtTarget))
	{
		Found.Why = Cause::TargetBelow; // It stands at an edge, and does not walk over it.
		Found.Height = 5;
		Found.bLanding = Around.FindFloor(Who.Feet + Who.Heading * (2.2 * Radius), 5, Config.MaxDrop, Found.Landing)
			&& Lands(Found.Landing);
	}
	else
	{
		bCharacters = true;
		if (Move(Who.Feet, Who.Feet + Who.Heading * 8, FloorSkin).bHit)
		{
			Found.Why = Cause::CrowdJam;
		}
		bCharacters = false;
	}
	return Found;
}

Verdict Planner::Make(Action What, const Diagnosis& Found, int Round, std::unique_ptr<WaySearch>& Search, Plan& Result)
{
	Result = {};
	Result.What = What;
	Sweeps = 0;
	bCharacters = Found.Why == Cause::CrowdJam && What != Action::Squeeze;
	const auto Known = [](bool bMade) { return bMade ? Verdict::Ready : Verdict::Impossible; };
	Verdict Outcome = Verdict::Impossible;
	switch (What)
	{
	case Action::Slide:
		if (Found.bOpening)
		{
			Result.Way = {Found.Opening[0], Found.Opening[1]};
			Outcome = Verdict::Ready;
		}
		break;
	case Action::SteerClear:
		Outcome = PlanSteer(Found.Why, Config.MaxLocalWalk, Search, Result);
		break;
	case Action::Squeeze:
		if (Config.bMaySqueeze && (Search || GoesFirst()))
		{
			Outcome = PlanSteer(Found.Why, Config.MaxLocalWalk, Search, Result);
			Result.bThroughCharacters = true;
		}
		break;
	case Action::Detour:
		// When no known route will do, look for one step by step, much further than SteerClear does.
		Outcome = Round == DetourRounds - 1 ? PlanSteer(Found.Why, 4 * Config.MaxLocalWalk, Search, Result)
			: Known(PlanDetour(Round, Result));
		break;
	case Action::StepUp: Outcome = Known(PlanStep(Found, Result)); break;
	case Action::Hop: Outcome = Known(PlanHop(Found, Result)); break;
	case Action::BackOff: Outcome = Known(PlanBackOff(Result)); break;
	default: break;
	}
	if (Outcome == Verdict::Ready)
	{
		double Length = 0;
		Vec At = Who.Feet;
		for (const Vec& P : Result.Way)
		{
			Length += (P - At).Length2();
			At = P;
		}
		Result.TimeLimit = 1.5 + 1.6 * Length / (Who.Size.Speed * Result.SpeedScale) + Result.Hold + 1.5 * Result.FlightTime;
	}
	return Outcome;
}

Verdict Planner::PlanSteer(Cause Why, double Reach, std::unique_ptr<WaySearch>& Search, Plan& Result)
{
	const double Radius = Who.Size.Radius, Spacing = 0.75 * Radius;
	if (Search && (Search->Start() - Who.Feet).Length() > Radius)
	{
		Search.reset(); // Pushed away meanwhile.
	}
	if (!Search)
	{
		std::vector<Vec> Ahead;
		Vec Nav;
		// Rejoining the path right before the obstacle would only lead back into it.
		int FirstGoal = 2;
		if (Why == Cause::OffNavmesh && Around.NearestNav(Who.Feet, Reach, Nav))
		{
			Ahead = {Nav};
		}
		else if (Why == Cause::Orbiting)
		{
			PathPoints(3 * Radius, Spacing, Ahead);
			FirstGoal = 0;
		}
		else
		{
			PathPoints(0.9 * Reach, Spacing, Ahead);
		}
		Search = std::make_unique<WaySearch>(*this, Reach, std::move(Ahead), Spacing, FirstGoal);
	}
	constexpr int PerUpdate = 150;
	const WaySearch::Outcome Outcome = Search->Advance(*this, PerUpdate, Result.Way);
	if (Outcome == WaySearch::Outcome::Working)
	{
		return Verdict::Working;
	}
	if (Outcome == WaySearch::Outcome::Found && !Who.bHasPath)
	{
		// Left alone it would walk straight into the next wall. Lead it on along the route.
		double Length = 0;
		for (std::size_t I = 1; I < Who.Route.size(); ++I)
		{
			Length += (Who.Route[I] - Who.Route[I - 1]).Length2();
			if (Length > Search->Rejoined())
			{
				Result.Way.push_back(Who.Route[I]);
				Result.bRoute = true;
			}
		}
	}
	Search.reset();
	if (Why == Cause::Orbiting)
	{
		Result.SpeedScale = 0.4; // Slower means a tighter turn.
	}
	return Outcome == WaySearch::Outcome::Found ? Verdict::Ready : Verdict::Impossible;
}

bool Planner::GoesFirst()
{
	Neighbour Others[16];
	const int Num = Around.FindNeighbours(Who.Feet, 0.8 * Who.Size.Radius, Others, 16);
	return std::none_of(Others, Others + Num, [this](const Neighbour& N)
	{
		return N.DistanceLeft < Who.DistanceLeft && (N.Feet - Who.Feet).Dot2(Who.Heading) > 0;
	});
}

bool Planner::PlanStep(const Diagnosis& Found, Plan& Result)
{
	if (!Found.bLanding || !Found.bOnTop || Found.Height > Config.MaxAssistedStep)
	{
		return false;
	}
	Result.Way = {Found.Landing};
	Result.StepHeight = std::max(Found.Height + 4, Who.Size.StepHeight);
	return true;
}

bool Planner::PlanHop(const Diagnosis& Found, Plan& Result)
{
	if (!Found.bLanding || Found.Height > Config.MaxHopHeight || Who.Size.Gravity < 50)
	{
		return false;
	}
	const Vec Side = (Found.Landing - Who.Feet).Unit2().Side() * Who.Size.Radius;
	// In a corner there may be no room for the jump, but there is a step further along.
	for (const double Aside : {0.0, 1.5, -1.5, 3.0, -3.0, 5.0, -5.0})
	{
		Vec Floor;
		if (Aside == 0)
		{
			Floor = Found.Landing;
		}
		else if (!Around.FindFloor((Found.Landing + Side * Aside).Up(5), 5, 10, Floor) || !Lands(Floor))
		{
			continue;
		}
		if (HopTo(Found, Who.Feet + Side * Aside, Floor, Result))
		{
			return true;
		}
	}
	return false;
}

bool Planner::HopTo(const Diagnosis& Found, const Vec& From, const Vec& Landing, Plan& Result)
{
	const double Gravity = Who.Size.Gravity, Clear = Found.Height + 8;
	const Vec Cross = (Landing - From).Unit2();
	// From the first touch until the body has passed the far side, or stands well on top.
	const double Width = Found.bOnTop ? 1.6 * Who.Size.Radius : (Landing - From).Length2() - Found.Gap;
	const double Tolerance = Plan::ReachedWithin(Who.Size.Radius);
	for (double Apex = Clear + 8; Apex <= Clear + 90; Apex += 12)
	{
		const double Up = std::sqrt(2 * Gravity * Apex), Root = std::sqrt(2 * Gravity * (Apex - Clear));
		const double Above = (Up - Root) / Gravity, Below = (Up + Root) / Gravity;
		const double Forward = (Width + 2 * Tolerance) / (Below - Above);
		// Leave the ground so far back that it is high enough when it arrives.
		const Vec TakeOff = From - Cross * (Forward * Above + Tolerance + 2 - Found.Gap);
		Vec Ground;
		if (Forward > 450 || !Walk(Who.Feet, TakeOff, Ground) || std::fabs(Ground.Z - Who.Feet.Z) > 5)
		{
			continue;
		}
		const Vec Over{Landing.X, Landing.Y, Ground.Z};
		if (Move(Ground, Ground.Up(Apex), FloorSkin).bHit || Move(Ground.Up(Apex), Over.Up(Apex), FloorSkin).bHit
			|| Move(Ground.Up(Clear), Over.Up(Clear), FloorSkin).bHit)
		{
			continue;
		}
		const double Fall = std::max(0.0, Apex - (Landing.Z - Ground.Z));
		Result.Way = {Ground, Landing};
		Result.bLaunch = true;
		Result.Launch = Cross * Forward + Vec{0, 0, Up};
		Result.FlightTime = Up / Gravity + std::sqrt(2 * Fall / Gravity);
		return true;
	}
	return false;
}

bool Planner::PlanBackOff(Plan& Result)
{
	const double Radius = Who.Size.Radius;
	if (Who.bWedgedInAir || Move(Who.Feet, Who.Feet, FloorSkin, 0.75).bHit)
	{
		// Inside something: head for the closest spot where it fits.
		for (const double Distance : {0.5, 1.0, 1.5, 2.0, 3.0})
		{
			for (int I = 0; I < 12; ++I)
			{
				const Vec P = Who.Feet + Turned(Who.Heading, 180 + 30 * ((I + 1) / 2) * (I % 2 ? 1 : -1)) * (Distance * Radius);
				Vec Floor;
				if (Around.FindFloor(P, Who.Size.StepHeight, Config.MaxDrop, Floor) && Stands(Floor))
				{
					Result.Way = {Who.Feet, Floor};
					if (Who.bWedgedInAir)
					{
						Result.bLaunch = true;
						Result.Launch = (P - Who.Feet).Unit2() * 200 + Vec{0, 0, 250};
						Result.FlightTime = 0.6;
					}
					return true;
				}
			}
		}
		return false;
	}

	const double Room = (2.2 + 0.6 * (Who.Seed / 2 % 4)) * Radius;
	double BestScore = 0;
	Vec Back;
	for (int I = 0; I < 9; ++I)
	{
		const double Angle = 180 + 25 * ((I + 1) / 2) * ((I + Who.Seed) % 2 ? 1 : -1);
		const Vec Way = Turned(Who.Heading, Angle);
		const double Free = Room * Move(Who.Feet, Who.Feet + Way * Room, Who.Size.StepHeight).Fraction - 2;
		const double Score = Free * (0.5 - 0.5 * Way.Dot2(Who.Heading));
		Vec End;
		if (Free > 1.2 * Radius && Score > BestScore && Walk(Who.Feet, Who.Feet + Way * Free, End))
		{
			BestScore = Score;
			Back = End;
		}
	}
	if (BestScore <= 0)
	{
		return false;
	}
	Result.Way = {Back};
	if (bCharacters)
	{
		Result.Hold = 0.3 + 0.2 * (Who.Seed / 8 % 7); // Not all at once, or they meet again.
	}
	const double Run = (Back - Who.Feet).Length2() + 2.5 * Radius;
	for (int I = 0; I < 6; ++I)
	{
		const double Angle = (25 + 20 * (I / 2)) * ((I + Who.Seed) % 2 ? 1 : -1);
		Vec End;
		if (Walk(Back, Back + Turned(Who.Heading, Angle) * (Run / std::cos(Angle * 0.0174533)), End))
		{
			Result.Way.push_back(End);
			return true;
		}
	}
	return bCharacters || !Who.bHasPath;
}

bool Planner::FitsThrough(std::vector<Vec>& Route)
{
	double Length = 0;
	for (std::size_t I = 1; I < Route.size() && Length < 800 && Sweeps < MaxDetourSweeps; ++I)
	{
		const Vec Leg = Route[I] - Route[I - 1];
		Vec End;
		if (Leg.Length2() < 1)
		{
			continue;
		}
		if (!Fit(Route[I], Leg.Unit2().Side()) || !Walk(Route[I - 1], Route[I], End))
		{
			return false;
		}
		Length += Leg.Length2();
	}
	return true;
}

bool Planner::PlanDetour(int Round, Plan& Result)
{
	if (!Who.bHasGoal)
	{
		return false;
	}
	const Place* Here = Places.Get(Who.Where);
	const ActionRecord* Known = Here ? &Here->Actions[static_cast<std::size_t>(Action::Detour)] : nullptr;
	// The navmesh was wrong once here. Believe it a second time only when nothing better was found,
	// and never again when that has failed all the time.
	const bool bCareful = Round < DetourRounds / 2;
	if (!bCareful && Known && Known->Tries > 4 && Known->Wins < 0.1 * Known->Tries)
	{
		return false;
	}
	double BestCost = 1e18;
	std::vector<Vec> There, Onward;
	const auto Try = [&](const Vec& Via)
	{
		Sweeps += 2 * budget::Route;
		if (!Around.FindRoute(Via, Who.Goal, Onward) || Places.Crosses(Who.Where, Onward)
			|| !Around.FindRoute(Who.Feet, Via, There) || There.empty() || Places.Crosses(Who.Where, There))
		{
			return false;
		}
		const double Cost = Places.RouteCost(There) + Places.RouteCost(Onward);
		if (Cost >= BestCost || (bCareful && !(FitsThrough(There) && FitsThrough(Onward))))
		{
			return false;
		}
		BestCost = Cost;
		Result.Way = There;
		Result.bRoute = true;
		if (!Who.bHasPath)
		{
			// Nobody finds the way on from there for it.
			Result.Way.insert(Result.Way.end(), Onward.begin(), Onward.end());
		}
		return true;
	};

	if (Round == 0 && Known && Known->bHasHint && Try(Known->Hint))
	{
		return true;
	}

	// Only four places per call, further away each time: route queries are expensive.
	struct Candidate { Vec P; double Rank; };
	std::vector<Candidate> Candidates;
	static constexpr double Rings[] = {250, 500, 900, 1500, 2500};
	for (int I = 0; I < 4; ++I)
	{
		const double Angle = (bCareful ? 22.5 : 0) + 45 * (Round % 2) + 90 * I;
		Vec Nav;
		if (Around.NearestNav(Who.Feet + Turned(Who.Heading, Angle) * Rings[Round / 2 % 5], 120, Nav))
		{
			Candidates.push_back({Nav, (Nav - Who.Feet).Length() + (Who.Goal - Nav).Length()});
		}
	}
	std::stable_sort(Candidates.begin(), Candidates.end(), [](const Candidate& A, const Candidate& B) { return A.Rank < B.Rank; });
	for (const Candidate& C : Candidates)
	{
		if (C.Rank >= BestCost)
		{
			break; // The straight lines are shorter than any route, so the rest cannot be better.
		}
		Try(C.P);
	}
	return BestCost < 1e18;
}

bool Planner::IsSeen(const Vec& Feet)
{
	const double Radius = Who.Size.Radius, Height = Who.Size.Height;
	Vec Eyes[64];
	const int Num = Around.FindEyes(Eyes, 64);
	if (Num >= 64)
	{
		return true; // There may be more that it cannot check.
	}
	const Vec Middle = Feet.Up(0.5 * Height);
	const auto Shows = [&](const Vec& Eye, const Vec& P)
	{
		++Sweeps;
		return Around.SightClear(Eye, P);
	};
	for (int I = 0; I < Num; ++I)
	{
		if ((Middle - Eyes[I]).Length() < Config.RelocatePlayerDistance)
		{
			return true;
		}
	}
	for (int I = 0; I < Num; ++I)
	{
		// Where a player looks changes faster than the server learns of it, so all directions count.
		// Neither does it know the exact place, so a step to each side counts as well.
		const Vec Side = (Middle - Eyes[I]).Unit2().Side();
		for (const double Step : {0.0, 150.0, -150.0})
		{
			const Vec Eye = Eyes[I] + Side * Step;
			if (Step != 0 && !Shows(Eyes[I], Eye))
			{
				continue;
			}
			for (int K = 0; K < 15; ++K)
			{
				if (Shows(Eye, Feet.Up(5 + (Height - 10) * (K / 3) / 4) + Side * (0.9 * Radius * (K % 3 - 1))))
				{
					return true;
				}
			}
		}
	}
	return false;
}

bool Planner::IsOpenBetween(const std::vector<Vec>& Route)
{
	const double Low = std::max({Config.MaxHopHeight, Config.MaxAssistedStep, Who.Size.StepHeight}) + 5;
	const double Thin = 0.25 * Who.Size.Radius, Tall = std::max(Who.Size.Height - Low, 2 * Thin);
	for (std::size_t I = 1; I < Route.size(); ++I)
	{
		++Sweeps;
		if (Around.Sweep(Route[I - 1].Up(Low), Route[I].Up(Low), Thin, Tall, false).bHit)
		{
			return false;
		}
	}
	return Route.size() > 1;
}

bool Planner::MakeRelocation(int& Next, Plan& Result)
{
	Result.What = Action::Relocate;
	bCharacters = false;
	Sweeps = 0;
	const double Radius = Who.Size.Radius;
	Vec Nav, P;
	if (!Config.bMayRelocate || !Around.HasNav())
	{
		return false;
	}
	// It may only appear where it could have walked, if it were slim and could climb: not behind a
	// closed door, and not on another part of the navmesh.
	const bool bOnNav = Around.NearestNav(Who.Feet, 1.5 * Radius, Nav);
	if ((!bOnNav && !Who.bHasAnchor) || (bOnNav && !Who.bHasGoal) || IsSeen(Who.Feet))
	{
		return false; // Nobody knows where it belongs, or where it wants to go.
	}
	const Vec From = bOnNav ? Nav : Who.Anchor;

	std::vector<Vec> Candidates, Route;
	PathPoints(900, 1.5 * Radius, Candidates);
	Candidates.erase(Candidates.begin(), Candidates.begin() + (Candidates.size() > 2 ? 2 : 0));
	for (const double Distance : {200.0, 400.0, 700.0})
	{
		for (int I = 0; I < 8; ++I)
		{
			Candidates.push_back(Who.Feet + Turned(Who.Heading, 45 * I) * Distance);
		}
	}
	if (!bOnNav)
	{
		Candidates.push_back(Who.Anchor);
	}
	const int Num = static_cast<int>(Candidates.size());
	for (int I = std::min(Next, Num - 1); I < Num; ++I)
	{
		if (Sweeps > MaxDetourSweeps)
		{
			Next = I; // Later.
			return false;
		}
		Sweeps += 4;
		Neighbour Other;
		if (!Around.NearestNav(Candidates[static_cast<std::size_t>(I)], 2 * Radius, Nav) || (Nav - Who.Feet).Length2() < 2 * Radius
			|| !Around.FindFloor(Nav, Who.Size.StepHeight, Who.Size.StepHeight, P) || Move(P, P, FloorSkin).bHit
			|| Around.FindNeighbours(P, 0.5 * Radius, &Other, 1) > 0 || IsSeen(P))
		{
			continue;
		}
		Sweeps += 2 * budget::Route;
		if (!Around.FindRoute(From, P, Route) || !IsOpenBetween(Route)
			|| (Who.bHasGoal && (!Around.FindRoute(P, Who.Goal, Route) || Places.Crosses(Who.Where, Route))))
		{
			continue;
		}
		Next = 0;
		Result.Way = {P};
		return true;
	}
	Next = 0;
	return false;
}
}
