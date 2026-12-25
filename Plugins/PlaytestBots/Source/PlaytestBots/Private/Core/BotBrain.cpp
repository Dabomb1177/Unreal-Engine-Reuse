#include "Core/BotBrain.h"

#include <algorithm>

namespace reuse::playtestbots
{
namespace
{
constexpr double UseRadius = 150;
constexpr double EnemySpeed = 300;     // Assumed until the enemy has been seen moving.
constexpr double CampSeconds = 30;
constexpr double PokeSeconds = 1.0;
constexpr double GiveUpSeconds = 25;   // On something that cannot be used, or not be reached at half of walking speed.

double Mixed(double From, double To, double Share) { return From + (To - From) * Share; }
double Limited(double Value, double Low, double High, double Default) { return std::isfinite(Value) ? std::clamp(Value, Low, High) : Default; }
bool Within(double Time, double Cycle, double Held) { return std::fmod(std::max(Time, 0.0), Cycle) < Held; }

/** Things react to a press or want the button held, and there is no telling which: three presses, then a long hold. */
bool PressesUse(InterestKind Kind, double Elapsed)
{
	const double Taps = Kind == InterestKind::Revive ? 0 : 1.8;
	const double Now = std::fmod(std::max(Elapsed, 0.0), Taps + 6.5);
	return Now < Taps ? Within(Now, 0.6, 0.3) : Now < Taps + 6;
}
double SecondsToContact(const Threat& Enemy, const Vec3& Player)
{
	return std::max(Distance(Enemy.Position, Player) - Limited(Enemy.Reach, 0, 1e5, 100), 0.0) / EnemySpeed;
}
}

PlayerModel PlayerModel::FromSkill(double Skill, std::uint64_t Seed)
{
	Skill = Limited(Skill, 0, 1, 0.5);
	Rng Random(Seed);
	PlayerModel Model;
	Model.ReactionSeconds = Mixed(1.1, 0.2, Skill);
	Model.AimErrorDegrees = Mixed(16, 1.5, Skill);
	Model.Clumsiness = Mixed(0.8, 0, Skill);
	Model.Caution = std::clamp(Mixed(0.15, 0.6, Skill) + Random.Range(-0.15, 0.25), 0.0, 1.0);
	Model.Greed = Random.Range(0.2, 0.9);
	Model.Teamwork = Random.Range(0.1, 0.9);
	Model.Oddness = Random.Range(0.05, 0.3);
	return Model;
}

PlayerModel PlayerModel::Sanitized() const
{
	return {Limited(ReactionSeconds, 0, 10, 0.4), Limited(AimErrorDegrees, 0, 90, 5), Limited(Clumsiness, 0, 1, 0.2),
		Limited(Caution, 0, 1, 0.5), Limited(Greed, 0, 1, 0.5), Limited(Teamwork, 0, 1, 0.5), Limited(Oddness, 0, 1, 0.15)};
}

BotBrain::BotBrain(const PlayerModel& InModel, std::uint64_t InSeed) : Character(InModel.Sanitized()), Random(InSeed), Seed(InSeed)
{
}

void BotBrain::DropPlan()
{
	Doing = {};
	Path.clear();
	PathAt = 0;
	TaskSince = -1;
	Blocked = 0;
}

void BotBrain::Interrupt()
{
	DropPlan();
	Feeling = Mood::Explore;
	bHasInterest = false;
	LastPlan = {};
	bAiming = false;
	Threats.clear();
}

void BotBrain::Blame(ExplorationMap& Map) const
{
	if (PathAt > 0 && PathAt < Path.size())
	{
		Map.MoveFailed(Path[PathAt - 1], Path[PathAt], true);
	}
	Map.TaskDone(Doing);
}

bool BotBrain::HasNoticed(std::uint32_t Id, double Time) const
{
	const auto Found = std::find_if(Threats.begin(), Threats.end(), [&](const Known& Each) { return Each.Id == Id; });
	return Found != Threats.end() && Time >= Found->Noticed;
}

double BotBrain::Danger(const Observation& Seen, double Time)
{
	std::erase_if(Threats, [&](const Known& Each) { return Time - Each.LastSeen > 3; });
	double Fear = 0;
	for (const Threat& Enemy : Seen.Threats)
	{
		if (!IsSane(Enemy.Position) || !Enemy.bHunting)
		{
			continue;
		}
		const auto Found = std::find_if(Threats.begin(), Threats.end(), [&](const Known& Each) { return Each.Id == Enemy.Id; });
		if (Found == Threats.end())
		{
			// An enemy out of sight takes longer to notice, by its sound or by the damage it does.
			if (Threats.size() < 256)
			{
				Threats.push_back({Enemy.Id, Time + Character.ReactionSeconds * (Enemy.bVisible ? 1 : 2.5) * Random.Range(0.7, 1.3), Time, Enemy.Position, EnemySpeed});
			}
			continue;
		}
		if (Time > Found->LastSeen)
		{
			const double Pace = Distance(Enemy.Position, Found->Position) / (Time - Found->LastSeen);
			Found->Speed = std::clamp(std::max(Pace, Found->Speed * 0.98), 100.0, 1500.0);
		}
		Found->Position = Enemy.Position;
		Found->LastSeen = Time;
		if (Time >= Found->Noticed)
		{
			Fear += std::exp(-SecondsToContact(Enemy, Seen.Position) / 1.2);
		}
	}
	return Fear * (1.6 - Limited(Seen.Health, 0, 1, 1));
}

const Interest* BotBrain::BestInterest(const Observation& Seen, const Context& Now, double Fear, double& Desire) const
{
	const Interest* Best = nullptr;
	Desire = 0;
	for (const Interest& Each : Seen.Interests)
	{
		if (!Each.bUsable || !IsSane(Each.Position) || std::any_of(Ignored.begin(), Ignored.end(), [&](const Avoided& Bad) { return Bad.Id == Each.Id && Now.Time < Bad.Until; }))
		{
			continue;
		}
		double Need = 0.5;
		switch (Each.Kind)
		{
		case InterestKind::Heal: Need = 1.3 * (1 - Limited(Seen.Health, 0, 1, 1)); break;
		case InterestKind::Ammo: Need = 1.2 * std::pow(1 - Limited(Seen.Ammo, 0, 1, 1), 1.5); break;
		case InterestKind::Upgrade: Need = 0.4 + 0.6 * Character.Greed; break;
		case InterestKind::Revive: Need = 0.3 + 1.2 * Character.Teamwork; break;
		case InterestKind::Objective: Need = 0.7; break;
		}
		const double Seconds = Distance(Each.Position, Seen.Position) / 400;
		const double Nerve = 1 - 0.7 * std::min(1.0, Fear) * (1 - 0.6 * Character.Greed);
		const double Value = Limited(Each.Worth, 0, 1, 0) * Need * Nerve / (1 + Seconds / 8);
		if (Value > Desire)
		{
			Desire = Value;
			Best = &Each;
		}
	}
	return Best;
}

void BotBrain::Ignore(std::uint32_t Id, double Time, double Seconds)
{
	std::erase_if(Ignored, [&](const Avoided& Old) { return Old.Until <= Time || Old.Id == Id; });
	Ignored.push_back({Id, Time + Seconds});
	bHasInterest = false;
}

/** Runs along known ways that enemies cannot cut off; without one, or in a panic, simply away from them. */
void BotBrain::Flee(const Observation& Seen, const Context& Now, const Interest* Wanted, double Desire, Action& Result)
{
	const bool bWanted = Wanted && Desire > 0.3;
	const bool bPanic = UnitOf(Mix(Seed, std::uint64_t(Now.Time / 2))) < Character.Clumsiness;
	Result.Buttons |= ButtonSprint;
	if (bWanted && Distance(Wanted->Position, Seen.Position) <= UseRadius && Within(Now.Time, 0.6, 0.3))
	{
		Result.Buttons |= ButtonInteract; // In passing.
	}
	if (Now.Time >= EscapeAt || PathAt >= Path.size())
	{
		EscapeAt = Now.Time + 0.5;
		ExplorationMap::EscapeRequest Request;
		Request.From = Now.Cell;
		Request.Wanted = bWanted ? &Wanted->Position : nullptr;
		Request.Desire = Desire;
		Request.EnemySpeed = 0;
		Request.RunSpeed = RunSpeed;
		Hunters.clear();
		for (const Known& Each : Threats)
		{
			if (Now.Time >= Each.Noticed && Now.Time - Each.LastSeen < 1)
			{
				Hunters.push_back(Each.Position);
				Request.EnemySpeed = std::max(Request.EnemySpeed, Each.Speed);
			}
		}
		Request.Enemies = Hunters;
		DropPlan();
		if (!bPanic && Seen.bGrounded && Now.Map.Escape(Request, Path))
		{
			PathAt = 1;
			MoveSince = Now.Time;
			Target = Now.Map.Anchor(Path.back());
		}
	}
	if (PathAt < Path.size())
	{
		FollowPath(Seen, Now, Result);
		return;
	}
	const double Yaw = FleeYaw(Seen, Now, bWanted ? YawOf(Wanted->Position - Seen.Position) : 0, bWanted);
	Result.MoveToward(Yaw);
	const Probe& Ahead = Seen.Probes[std::size_t(std::lround(Yaw / 45)) % Sectors];
	if (Ahead.bBlocked && !Ahead.bBlockedAbove)
	{
		Result.Buttons |= ButtonJump;
	}
}

/** Picks the direction that will leave the most room between the bot and every enemy, avoiding walls, drops and dead ends. */
double BotBrain::FleeYaw(const Observation& Seen, const Context& Now, double WantedYaw, bool bWanted)
{
	double Best = -1e18, BestYaw = LastFleeYaw;
	for (int I = 0; I < 16; ++I)
	{
		const double Yaw = I * 22.5;
		const Vec3 Direction{std::cos(Yaw / DegreesPerRadian), std::sin(Yaw / DegreesPerRadian), 0};
		double Score = 0;
		// Between two probed directions both must be free.
		for (const int D : {I / 2, (I + 1) / 2})
		{
			const Probe& Ahead = Seen.Probes[std::size_t(D % Sectors)];
			Score -= Ahead.bBlocked ? 3 : !Ahead.bFloor ? 10 : Ahead.FloorZ < Seen.Position.Z - 200 ? 0.6 : 0;
		}
		for (const double Ahead : {150.0, 400.0})
		{
			const Vec3 Then = Seen.Position + Direction * Ahead;
			Score += 0.8 * Now.Map.Openness(Then);
			for (const Threat& Enemy : Seen.Threats)
			{
				if (!Enemy.bHunting || !IsSane(Enemy.Position) || !HasNoticed(Enemy.Id, Now.Time))
				{
					continue;
				}
				const Vec3 Toward = Seen.Position - Enemy.Position;
				const double Gap = std::max(Distance(Seen.Position, Enemy.Position), 1.0);
				const Vec3 Moved = Enemy.Position + Toward * (std::min(Ahead * 0.6, Gap) / Gap);
				const double Room = std::max(Distance(Then, Moved) - Limited(Enemy.Reach, 0, 1e5, 100), 20.0);
				Score -= std::pow(200 / Room, 1.5);
			}
		}
		Score += 0.4 * std::cos((Yaw - LastFleeYaw) / DegreesPerRadian);
		Score += bWanted ? 0.7 * std::cos((Yaw - WantedYaw) / DegreesPerRadian) : 0;
		Score += 6 * Character.Clumsiness * UnitOf(Mix(Seed, Mix(std::uint64_t(Now.Time / 0.7), std::uint64_t(I))));
		if (Score > Best)
		{
			Best = Score;
			BestYaw = Yaw;
		}
	}
	return LastFleeYaw = BestYaw;
}

void BotBrain::PlanExploring(const Observation& Seen, const Context& Now)
{
	DropPlan();
	TaskRequest Request;
	Request.From = Now.Cell;
	Request.Home = Now.Home;
	Request.Oddness = Character.Oddness;
	Request.Seed = Seed;
	Request.Claims = Now.Claims;
	Request.bHunted = std::count_if(Seen.Threats.begin(), Seen.Threats.end(), [](const Threat& Enemy) { return Enemy.bHunting; }) >= 2;
	LastPlan = Now.Map.Choose(Request, Path);
	PlannedTime = Now.Time;
	Doing = LastPlan.Goal;
	PathAt = Path.size() > 1 ? 1 : 0;
	MoveSince = Now.Time;
	Target = Doing.Kind == TaskKind::None ? Seen.Position : Now.Map.Anchor(Doing.Cell);
	PlanAt = Now.Time + (Doing.Kind == TaskKind::None ? 1 : 0);
}

void BotBrain::Advance(const Observation& Seen, const Context& Now)
{
	for (std::size_t I = Path.size(); I-- > PathAt;)
	{
		if (Path[I] == Now.Cell && Seen.bGrounded)
		{
			PathAt = I + 1;
			MoveSince = Now.Time;
			Blocked = 0;
			break;
		}
	}
	if (PathAt >= Path.size() && (Doing.Kind == TaskKind::Reach || Doing.Kind == TaskKind::Revisit))
	{
		DropPlan();
	}
}

void BotBrain::FollowPath(const Observation& Seen, const Context& Now, Action& Result)
{
	const int Before = PathAt > 0 ? Path[PathAt - 1] : Now.Cell;
	const Vec3 To = Now.Map.Waypoint(Path[PathAt]);
	const double Run = Distance2D(Now.Map.Anchor(Before), To);
	if (Now.Time - MoveSince > 2.0 + 3 * Run / 400)
	{
		const auto InTheWay = [&](const auto& Other) { return Distance(Other.Position, Seen.Position) < 150; };
		if (std::none_of(Seen.Threats.begin(), Seen.Threats.end(), InTheWay) && std::none_of(Seen.Allies.begin(), Seen.Allies.end(), InTheWay))
		{
			Now.Map.MoveFailed(Before, Path[PathAt]);
		}
		DropPlan();
		return;
	}
	// When stopped by something, first go back to where the way is known to be clear, then try to jump over it.
	const bool bRealign = Blocked > 0.4 && Blocked < 1 && Distance2D(Now.Map.Anchor(Before), Seen.Position) > 20;
	const Vec3 Aim = bRealign ? Now.Map.Anchor(Before) : To;
	Result.MoveToward(YawOf(Aim - Seen.Position));
	if (Now.Map.NeedsJump(Before, Path[PathAt]) || Blocked >= 1)
	{
		Result.Buttons |= ButtonJump;
	}
}

void BotBrain::DoTask(const Observation& Seen, const Context& Now, Action& Result)
{
	if (TaskSince < 0)
	{
		TaskSince = Now.Time;
	}
	const double Elapsed = Now.Time - TaskSince;
	const auto Finish = [&]
	{
		Now.Map.TaskDone(Doing);
		DropPlan();
	};
	const Vec3 Anchor = Now.Map.Anchor(Doing.Cell);
	const double Yaw = Doing.Direction * 45.0;
	switch (Doing.Kind)
	{
	case TaskKind::JumpAtWall:
	case TaskKind::CrouchAtWall:
		// Walk into it first, then jump while pushing, or slide along it crouched.
		Result.MoveToward(Yaw);
		if (Elapsed > PokeSeconds + 0.4)
		{
			Finish();
		}
		else if (Elapsed > 0.4)
		{
			const bool bJump = Doing.Kind == TaskKind::JumpAtWall;
			Result.Buttons |= bJump ? ButtonJump : ButtonCrouch;
			Result.MoveToward(bJump ? Yaw : Yaw + (Elapsed > 0.4 + PokeSeconds / 2 ? 45 : -45));
		}
		break;
	case TaskKind::StepOff:
	case TaskKind::Leap:
		Result.MoveToward(Yaw);
		if (Doing.Kind == TaskKind::Leap)
		{
			Result.Buttons |= ButtonSprint | (Elapsed > 0.05 && Elapsed < 0.6 ? ButtonJump : 0);
		}
		if (Elapsed > (Doing.Kind == TaskKind::Leap ? 1 : 1.5) && Seen.bGrounded)
		{
			Finish();
		}
		break;
	case TaskKind::Camp:
		if (Elapsed > CampSeconds || Seen.Health < 0.5)
		{
			Finish();
		}
		else if (Distance2D(Seen.Position, Anchor) > 40)
		{
			Result.MoveToward(YawOf(Anchor - Seen.Position));
		}
		break;
	default:
		DropPlan();
		break;
	}
}

void BotBrain::Aim(const Observation& Seen, const Context& Now, Action& Result)
{
	const Threat* Best = nullptr;
	double BestScore = 2500;
	for (const Threat& Enemy : Seen.Threats)
	{
		const bool bSpared = std::any_of(Now.Tests.begin(), Now.Tests.end(), [&](const Vec3& Where) { return Distance(Where, Enemy.Position) < 1000 && Distance(Enemy.Position, Seen.Position) > 300; });
		if (Enemy.bVisible && !bSpared && IsSane(Enemy.Position) && HasNoticed(Enemy.Id, Now.Time))
		{
			const double Score = Distance(Enemy.Position, Seen.Position) * (bAiming && Enemy.Id == AimTarget ? 0.7 : 1);
			if (Score < BestScore)
			{
				BestScore = Score;
				Best = &Enemy;
			}
		}
	}
	if (!Best)
	{
		bAiming = false;
		Result.Look(Result.Move ? Result.MoveYaw() : LastFleeYaw, 0);
		return;
	}
	if (!bAiming || AimTarget != Best->Id)
	{
		// A new target: the first swing misses by more, and settles.
		AimTarget = Best->Id;
		bAiming = true;
		AimError = 3 * Character.AimErrorDegrees * Random.Normal();
		AimErrorPitch = Character.AimErrorDegrees * Random.Normal();
	}
	const double Keep = std::exp(-Now.Step / 0.3);
	const double Fresh = Character.AimErrorDegrees * std::sqrt(1 - Keep * Keep);
	AimError = AimError * Keep + Fresh * Random.Normal();
	AimErrorPitch = AimErrorPitch * Keep + 0.5 * Fresh * Random.Normal();
	const Vec3 Toward = Best->Position - Seen.Position;
	const double Pitch = std::atan2(Toward.Z, std::max(Distance2D(Best->Position, Seen.Position), 1.0)) * DegreesPerRadian;
	Result.Look(YawOf(Toward) + AimError, Pitch + AimErrorPitch);
	if (!Now.bHoldStill && Doing.Kind != TaskKind::Camp && Seen.Ammo > 0)
	{
		// Let go now and then: many weapons fire once per pull.
		Result.Buttons |= Within(Now.Time, 0.6, 0.5) ? ButtonFire : 0;
	}
	if (!(Seen.Ammo > 0))
	{
		Result.Buttons |= ButtonReload;
	}
}

Action BotBrain::Think(const Observation& Seen, const Context& Now)
{
	Action Result;
	if (!Seen.bAlive || !IsSane(Seen.Position))
	{
		return Result;
	}
	const double Moved = Distance2D(Seen.Position, LastPosition);
	LastPosition = Seen.Position;
	if (Seen.bGrounded && Moved < 1500 * Now.Step)
	{
		RunSpeed = std::max(RunSpeed, Moved / Now.Step);
	}
	const double Fear = Danger(Seen, Now.Time);
	if (Now.bHoldStill)
	{
		Aim(Seen, Now, Result);
		return Result;
	}

	// What to do: the option worth most now, with a bonus for carrying on so the bot does not dither.
	double Desire = 0;
	const Interest* Wanted = BestInterest(Seen, Now, Fear, Desire);
	double Lonely = 0;
	Vec3 Friend;
	if (!Seen.Allies.empty())
	{
		const auto Closest = std::min_element(Seen.Allies.begin(), Seen.Allies.end(), [&](const Ally& A, const Ally& B) { return Distance(A.Position, Seen.Position) < Distance(B.Position, Seen.Position); });
		Friend = Closest->Position;
		Lonely = Character.Teamwork * std::min(Fear, 1.0) * std::clamp((Distance(Friend, Seen.Position) - 1000) / 3000, 0.0, 0.6);
	}
	const std::pair<Mood, double> Options[] = {
		{Mood::Explore, IsCamping() ? 5 : 0.35},
		{Mood::Flee, std::min(1.5, Fear * (0.45 + Character.Caution)) + (Now.Time < FleeUntil ? 0.15 : 0)},
		{Mood::Collect, Desire},
		{Mood::Regroup, IsSane(Friend) ? Lonely : 0}};
	Mood Next = Feeling;
	double Best = -1;
	for (const auto& [Kind, Value] : Options)
	{
		const double Total = Value + (Kind == Feeling ? 0.08 : 0);
		if (Total > Best)
		{
			Best = Total;
			Next = Kind;
		}
	}
	if (Next != Feeling)
	{
		DropPlan();
		Feeling = Next;
	}
	if (Feeling == Mood::Flee)
	{
		FleeUntil = Now.Time + 1;
	}

	if (Feeling == Mood::Collect && (!bHasInterest || InterestId != Wanted->Id || Now.Time > InterestUntil))
	{
		// Give up for a while on what could not be reached or used in time.
		if (bHasInterest && InterestId == Wanted->Id)
		{
			Ignore(InterestId, Now.Time, 60);
			DropPlan();
			Feeling = Mood::Explore;
		}
		else
		{
			InterestId = Wanted->Id;
			InterestUntil = Now.Time + GiveUpSeconds + Distance(Wanted->Position, Seen.Position) / 200;
			bHasInterest = true;
			DropPlan();
		}
	}
	if (Feeling == Mood::Collect && Distance(Wanted->Position, Seen.Position) <= UseRadius)
	{
		if (UseSince < 0)
		{
			UseSince = Now.Time;
		}
		Result.Look(YawOf(Wanted->Position - Seen.Position), 0);
		Result.Buttons |= PressesUse(Wanted->Kind, Now.Time - UseSince) ? ButtonInteract : 0;
		return Result;
	}

	UseSince = -1;
	Advance(Seen, Now);
	const bool bCanPlan = Now.Cell >= 0 && Seen.bGrounded && Now.Time >= PlanAt;
	if (bCanPlan && Feeling == Mood::Explore && Doing.Kind == TaskKind::None)
	{
		PlanExploring(Seen, Now);
	}
	else if (bCanPlan && (Feeling == Mood::Collect || Feeling == Mood::Regroup) && PathAt >= Path.size())
	{
		Target = Feeling == Mood::Collect ? Wanted->Position : Friend;
		if (!Now.Map.PathTo(Now.Cell, Target, UseRadius, Path) || Path.size() < 2)
		{
			// The way is not known yet: explore, and ask again later.
			if (Feeling == Mood::Collect)
			{
				Ignore(InterestId, Now.Time, 20);
			}
			DropPlan();
			Feeling = Mood::Explore;
			PlanExploring(Seen, Now);
		}
		PathAt = std::min<std::size_t>(1, Path.size());
		MoveSince = Now.Time;
	}

	if (Feeling == Mood::Flee)
	{
		Flee(Seen, Now, Wanted, Desire, Result);
	}
	else if (PathAt < Path.size())
	{
		FollowPath(Seen, Now, Result);
	}
	if (Feeling == Mood::Explore && Doing.Kind != TaskKind::None && PathAt >= Path.size())
	{
		DoTask(Seen, Now, Result);
	}
	Blocked = Result.Move != 0 && Moved < 100 * Now.Step ? Blocked + Now.Step : 0;
	Aim(Seen, Now, Result);
	return Result;
}
}
