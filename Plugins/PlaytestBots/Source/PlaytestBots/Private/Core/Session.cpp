#include "Core/Session.h"

#include <algorithm>
#include <cstdio>

namespace reuse::playtestbots
{
namespace
{
constexpr double RecordedSeconds = 30; // Length of the recording attached to a finding.
constexpr double PressureRadius = 1500;
constexpr double WarningRadius = 1000; // An enemy hunting a player from this near is a fair warning.
constexpr double ElbowRoom = 130;

template <class... Values>
std::string Text(const char* Format, Values... Args)
{
	char Buffer[500];
	std::snprintf(Buffer, sizeof Buffer, Format, Args...);
	return Buffer;
}
}

Session::Session(const SessionConfig& InConfig) : Config(InConfig), Known(InConfig.Map)
{
	const auto Positive = [](double Value, double Default) { return std::isfinite(Value) && Value > 0 ? Value : Default; };
	const SessionConfig Defaults;
	Config.StepSeconds = std::clamp(Positive(Config.StepSeconds, Defaults.StepSeconds), 0.02, 0.5);
	Config.FrameBudgetMs = Positive(Config.FrameBudgetMs, Defaults.FrameBudgetMs);
	Config.SafeSpotSeconds = Positive(Config.SafeSpotSeconds, Defaults.SafeSpotSeconds);
	Config.EnemyStuckSeconds = Positive(Config.EnemyStuckSeconds, Defaults.EnemyStuckSeconds);
	Config.SoftLockSeconds = Positive(Config.SoftLockSeconds, Defaults.SoftLockSeconds);
	Config.SafeSpotEnemies = std::max(Config.SafeSpotEnemies, 1);
}

int Session::AddBot(const PlayerModel& Model)
{
	Bots.push_back(std::make_unique<PerBot>(Model, Mix(Config.Seed, Bots.size() + 1)));
	return int(Bots.size()) - 1;
}

void Session::AddGoal(const Vec3& Where, std::string Name)
{
	if (IsSane(Where))
	{
		Known.AddGoal(Where);
		GoalNames.push_back(std::move(Name));
	}
}

void Session::Report(Problem Kind, const Vec3& Where, std::string Detail, std::vector<Reproduction> Starts, const Vec3& Target)
{
	for (Finding& Old : Found)
	{
		if (SameProblem(Old.Kind, Old.Location, Kind, Where))
		{
			++Old.Count;
			return;
		}
	}
	Finding& New = Found.emplace_back();
	New.Kind = Kind;
	New.Location = Where;
	New.Time = Time();
	New.Detail = std::move(Detail);
	New.Repro.Start = Where;
	if (Starts.empty())
	{
		return;
	}
	// A replay that starts at the problem would explain nothing, unless there is no other.
	const bool bFar = std::any_of(Starts.begin(), Starts.end(), [&](const Reproduction& Each) { return Distance(Each.Start, Target) > 150; });
	std::erase_if(Starts, [&](const Reproduction& Each) { return bFar && Distance(Each.Start, Target) <= 150; });
	New.Repro = Starts.front();
	Jobs.emplace_back(Found.size() - 1, Target, Reducer(std::move(Starts)));
}

Command Session::Rescue(PerBot& Bot)
{
	Command Result;
	Result.bRelocate = true;
	Result.RelocateTo = Bot.Spawn;
	Bot.bMoved = true;
	Bot.AskedAt = Time();
	Bot.Applied = {};
	return Result;
}

/** Starts a new stretch of play, after appearing, dying or being moved. */
void Session::Enter(PerBot& Bot)
{
	Bot.Brain.Interrupt();
	Bot.Stuck.Reset();
	Bot.Fall.Reset();
	Bot.Safe = {};
	Bot.Played.Cut();
	Bot.Applied = {};
	Bot.Cell = Bot.Home = -1;
	Bot.bAway = false;
	Bot.Entry.clear();
}

void Session::BeginStep(double InProgress, int Stage)
{
	ProgressNow = InProgress;
	bProgress |= InProgress >= 0;
	StageNow = Stage;
	bAnyPlaying = false;
}

void Session::UpdatePlace(PerBot& Bot, const Observation& Seen)
{
	if (!Seen.bGrounded)
	{
		return;
	}
	const int Here = Known.Find(Seen.Position);
	const bool bEntered = Here < 0 || Here != Bot.Cell;
	if (bEntered)
	{
		Bot.Cell = Known.Arrive(Seen.Position, Bot.Cell, Time() - Bot.CellSince, Time());
		Bot.CellSince = Time();
		if (Bot.Home < 0)
		{
			Bot.Home = Bot.Cell;
			if (!Bot.bHasSpawn)
			{
				Bot.Spawn = Seen.Position;
				Bot.bHasSpawn = true;
			}
		}
	}
	if (bEntered || ++Bot.SinceLook >= 10)
	{
		Bot.SinceLook = 0;
		Known.Look(Bot.Cell, Seen.Position, Seen.Probes);
	}
	const bool bAway = !Known.Connected(Bot.Cell, Bot.Home);
	if (bAway && !Bot.bAway)
	{
		// No known way back from here. Remember how the bot came, in case there really is none.
		Bot.Entry = Bot.Played.Tail(std::uint64_t(RecordedSeconds / Config.StepSeconds));
		Bot.EntryPosition = Seen.Position;
	}
	Bot.bAway = bAway;
}

Command Session::Step(int Index, const Observation& Seen)
{
	if (Index < 0 || Index >= BotCount())
	{
		return {};
	}
	PerBot& Bot = *Bots[std::size_t(Index)];
	if (bFinished)
	{
		return Replay(Bot, Seen);
	}
	const bool bAlive = Seen.bAlive && IsSane(Seen.Position);
	const auto Window = std::uint64_t(RecordedSeconds / Config.StepSeconds);

	const bool bThrown = bAlive && Bot.bAlive && Distance(Seen.Position, Bot.Position) > 500 + 5000 * Config.StepSeconds;
	const bool bPutBack = Bot.bMoved && Distance(Seen.Position, Bot.Spawn) <= 300;
	Refused += bAlive && Bot.bMoved && !bPutBack;
	Bot.bMoved &= !bAlive;
	if (bAlive && (!Bot.bAlive || bPutBack || bThrown))
	{
		Fight.Forget(Index);
		Enter(Bot);
		Bot.Spawn = Bot.bHasSpawn ? Bot.Spawn : Seen.Position; // Until it has stood on something.
	}
	if (Bot.Fall.Update(Seen, Config.StepSeconds))
	{
		Fight.Forget(Index);
		Report(Problem::FellOutOfWorld, Bot.Fall.LastGround(), Text("Left the ground at (%.0f, %.0f, %.0f) and fell with nothing below.", Bot.Fall.LastGround().X, Bot.Fall.LastGround().Y, Bot.Fall.LastGround().Z),
			Bot.Played.Tail(Window), Bot.Fall.LastGround());
		Known.AddKnownEdge(Bot.Fall.LastGround());
		Bot.Brain.Blame(Known);
		Bot.bAlive = bAlive;
		return bAlive ? Rescue(Bot) : Command{};
	}
	if (Bot.Fall.IsLost())
	{
		// Not every game lets the bot be put back. Until it stands again nothing it goes through means anything.
		Fight.Forget(Index);
		Bot.bAlive = bAlive;
		Bot.Position = bAlive ? Seen.Position : Bot.Position;
		return bAlive && Time() - Bot.AskedAt >= 1 ? Rescue(Bot) : Command{};
	}

	const int Deaths = Fight.Deaths();
	int Pressing = 0;
	bool bWarned = false;
	bool bCrowded = std::any_of(Seen.Allies.begin(), Seen.Allies.end(), [&](const Ally& Other) { return Distance(Other.Position, Seen.Position) < ElbowRoom; });
	for (const Threat& Enemy : Seen.Threats)
	{
		if (bAlive)
		{
			Threats.See(Enemy, Seen.Position, Time());
		}
		const double Gap = Distance(Enemy.Position, Seen.Position);
		bCrowded |= Gap < ElbowRoom;
		Pressing += Enemy.bHunting && Gap < PressureRadius;
		bWarned |= Enemy.bHunting && Gap < WarningRadius;
	}
	if (Fight.Update(Index, Seen, StageNow, Pressing > 0, bWarned, Config.StepSeconds))
	{
		Report(Problem::UnfairDamage, bAlive ? Seen.Position : Bot.Position, "Lost at least 70% of full health within half a second, without an enemy close by a second earlier.");
	}
	if (Fight.Deaths() > Deaths)
	{
		Attention.Killed(Index);
	}
	Bot.bAlive = bAlive;
	if (!bAlive)
	{
		return {};
	}
	Attention.Update(Index, Seen, Config.StepSeconds);
	Bot.Position = Seen.Position;
	bAnyPlaying |= Seen.bCanMove;
	PlayedSeconds += Seen.bCanMove ? Config.StepSeconds : 0;
	UpdatePlace(Bot, Seen);

	if (Bot.Stuck.Update(Seen, Bot.Applied, Config.StepSeconds, bCrowded))
	{
		const Vec3 Where = Bot.Stuck.Location();
		Report(Problem::Stuck, Where, "Walked and jumped in all eight directions and crouched in four without moving 75 cm.", Bot.Played.Tail(Window), Where);
		Known.Close(Bot.Cell);
		Bot.Brain.Blame(Known);
		return Rescue(Bot);
	}

	const bool bWasPromising = Bot.Safe.IsPromising();
	if (Bot.Safe.Update(Seen, Threats, Time(), Config.StepSeconds, Config.SafeSpotSeconds, Config.SafeSpotEnemies))
	{
		const Vec3 Where = Bot.Safe.Location();
		Report(Problem::SafeSpot, Where, Text("At least %d enemies at a time stood by and never came within reach, for %.0f s each.", Config.SafeSpotEnemies, Config.SafeSpotSeconds), std::move(Bot.Entry), Where);
		Bot.Entry.clear();
		Known.SkipCamps(Where, Info(Problem::SafeSpot).MergeRadius);
	}
	if (!bWasPromising && Bot.Safe.IsPromising())
	{
		Bot.Entry = Bot.Played.Tail(Window);
	}

	Command Result;
	if (Bot.Stuck.IsSuspicious())
	{
		Result.Input = Bot.Stuck.Test();
	}
	else
	{
		Claims.clear();
		Tests.clear();
		for (const auto& Other : Bots)
		{
			if (Other.get() != &Bot && Other->bAlive)
			{
				Claims.push_back(Other->Brain.Claim());
				if (Other->Brain.IsCamping() || Other->Safe.IsPromising())
				{
					Tests.push_back(Other->Position);
				}
			}
		}
		Result.Input = Bot.Brain.Think(Seen, {Known, Bot.Cell, Bot.Home, Time(), Config.StepSeconds, Claims, Tests, Bot.Safe.IsPromising()});
		const TaskResult& Outlook = Bot.Brain.Outlook();
		if (Outlook.bCutOff && Outlook.ReachableCells <= Config.TrapMaxCells)
		{
			Report(Problem::Trapped, Bot.EntryPosition, Text("Every way out of this area of %d square metres was tried, by walking and by jumping at each wall.", Outlook.ReachableCells),
				std::move(Bot.Entry), Bot.EntryPosition);
			Known.CloseArea();
			return Rescue(Bot);
		}
		if (Outlook.bExplored && !Outlook.bCutOff)
		{
			CoveredAt = std::max(CoveredAt, Bot.Brain.OutlookTime());
		}
	}
	Bot.Applied = Result.Input;
	Bot.Played.Record(Result.Input, Seen.Position, Seen.bGrounded);
	return Result;
}

void Session::EndStep()
{
	++Steps;
	if (bFinished)
	{
		return;
	}
	++PlayedSteps;
	Threats.EndStep(Time(), Config.StepSeconds, Attention);
	for (const ThreatTracker::Halt& Each : Threats.TakeHalted(Time(), Config.EnemyStuckSeconds))
	{
		Report(Problem::EnemyStuck, Each.Position, Text("An enemy that was hunting a player elsewhere has not moved for %.0f s.", Each.Seconds));
	}
	if (Progress.Update(ProgressNow, bAnyPlaying, Config.StepSeconds, Config.SoftLockSeconds))
	{
		Vec3 Where;
		const bool bStraggler = Threats.Straggler(3, Where);
		if (!bStraggler && !Bots.empty())
		{
			Where = Bots.front()->Position;
		}
		Report(Problem::SoftLock, Where, Text("No progress for %.0f s in stage %d. %s", Progress.Waiting(), StageNow,
			bStraggler ? "Few enemies are left; the location is that of one of them." : "The location is that of the first bot."));
	}
}

void Session::Finish()
{
	if (bFinished)
	{
		return;
	}
	bFinished = true;
	// Only a fully explored level proves that something has no way to it.
	if (CoveredAt > Known.LastDiscovery() && !HasSeenLittle())
	{
		for (std::size_t I = 0; I < GoalNames.size(); ++I)
		{
			if (!Known.Goals()[I].bReached)
			{
				Report(Problem::Unreachable, Known.Goals()[I].Where, GoalNames[I] + " could not be reached, although every other way was tried.");
			}
		}
	}
	for (const FightStats::Outlier& Each : Fight.DeadlyZones())
	{
		Report(Problem::DeadlyArea, Each.Where, Text("%d deaths here, where %.1f would be normal for the time spent under pressure.", Each.Deaths, Each.Expected));
	}
	for (const FightStats::Outlier& Each : Fight.DeadlyStages())
	{
		Report(Problem::DifficultySpike, {}, Text("%d deaths in stage %d, where %.1f would fit the stages before and after.", Each.Deaths, Each.Stage, Each.Expected));
	}
	const double Typical = Frames.Quantile(0.5);
	if (Frames.Frames() >= 600 && Typical > Config.FrameBudgetMs)
	{
		Report(Problem::SlowOverall, {}, Text("The typical frame takes %.1f ms; the budget is %.1f ms.", Typical, Config.FrameBudgetMs));
	}
	for (const FrameStats::Slow& Each : Frames.SlowZones(Config.FrameBudgetMs))
	{
		Report(Problem::SlowArea, Each.Where, Text("The typical frame takes %.1f ms here and %.1f ms overall, over %d visits.", Each.Milliseconds, Typical, Each.Visits));
	}
	for (const FrameStats::Slow& Each : Frames.HitchZones())
	{
		Report(Problem::Hitches, Each.Where, Text("Freezes of up to %.0f ms on %d of %d visits.", Each.Milliseconds, Each.Frozen, Each.Visits));
	}
	if (const double Leak = Memory.LeakPerHour(); Leak > 0)
	{
		Report(Problem::MemoryGrowth, {}, Text("Memory grows by about %.0f MB per hour without levelling off.", Leak));
	}
	Unfinished = int(Jobs.size());
}

// ---------------------------------------------------------------- shortening the recordings

void Session::StoreResult(const Job& Work)
{
	Finding& Target = Found[Work.FindingIndex];
	Target.Repro = Work.Search.Best();
	Target.ReplaysTried = Work.Search.Reproduced() ? Work.Search.FinalTried() : Work.Search.Replays();
	Target.ReplaysShown = Work.Search.FinalShown();
}

bool Session::Judge(Job& Work, const Observation& Seen, bool& bShown, Action& Input)
{
	switch (Found[Work.FindingIndex].Kind)
	{
	case Problem::FellOutOfWorld:
		return Work.Waited > int(4 / Config.StepSeconds); // A fall is noticed as it happens; none came.

	case Problem::Stuck:
		if (Work.Waited == 1)
		{
			Work.Ended = Seen.Position;
		}
		if (Work.Stuck.Update(Seen, Work.Applied, Config.StepSeconds, false))
		{
			bShown = Distance(Work.Stuck.Location(), Work.Where) <= Info(Problem::Stuck).MergeRadius;
			return true;
		}
		// The steps must lead right into it; what the tests walk into on their own does not count.
		if (Distance2D(Seen.Position, Work.Ended) > 75 || Work.Waited > int(20 / Config.StepSeconds))
		{
			return true;
		}
		Input = Work.Applied = Work.Stuck.Test();
		return false;

	default: // The question is whether a player gets there at all.
		if (!Seen.bGrounded && Work.Waited < int(3 / Config.StepSeconds))
		{
			return false;
		}
		bShown = Seen.bGrounded && Distance2D(Seen.Position, Work.Where) <= 120 && std::fabs(Seen.Position.Z - Work.Where.Z) <= 60;
		return true;
	}
}

Command Session::Replay(PerBot& Bot, const Observation& Seen)
{
	Command Result;
	if (Bot.Job < 0)
	{
		if (NextJob >= Jobs.size())
		{
			return Result;
		}
		Bot.Job = int(NextJob++);
	}
	Job& Work = Jobs[std::size_t(Bot.Job)];
	const Reproduction& Trial = Work.Search.Candidate();
	const bool bAlive = Seen.bAlive && IsSane(Seen.Position);
	bool bJudged = false, bShown = false;
	++Work.Waited;

	switch (Work.Now)
	{
	case Job::Phase::Place:
		if (bAlive)
		{
			Result.bRelocate = true;
			Result.RelocateTo = Trial.Start;
			Work.Now = Job::Phase::Settle;
			Work.Waited = 0;
		}
		return Result;

	case Job::Phase::Settle:
		if (bAlive && Seen.bGrounded && Work.Waited >= 3 && Distance(Seen.Position, Trial.Start) <= 100)
		{
			Work.Now = Job::Phase::Play;
			Work.Fall.Reset();
			Work.Fall.Update(Seen, Config.StepSeconds);
		}
		else if (Work.Waited > int(3 / Config.StepSeconds))
		{
			bJudged = true; // The start cannot be stood on.
			break;
		}
		else
		{
			return Result;
		}
		[[fallthrough]];

	case Job::Phase::Play:
		if (Work.Part < Trial.Segments.size())
		{
			Result.Input = Trial.Segments[Work.Part].Input;
			if (++Work.PartStep >= Trial.Segments[Work.Part].Steps)
			{
				++Work.Part;
				Work.PartStep = 0;
			}
			break;
		}
		Work.Now = Job::Phase::Judge;
		Work.Waited = 1;
		[[fallthrough]];

	case Job::Phase::Judge:
		bJudged = Judge(Work, Seen, bShown, Result.Input);
		break;
	}

	if (Work.Fall.Update(Seen, Config.StepSeconds))
	{
		bJudged = true;
		bShown = Found[Work.FindingIndex].Kind == Problem::FellOutOfWorld && Distance(Work.Fall.LastGround(), Work.Where) <= Info(Problem::FellOutOfWorld).MergeRadius;
	}
	else if (!bAlive)
	{
		bJudged = true;
		bShown = false;
	}
	if (bJudged)
	{
		Work.Search.Submit(bShown);
		StoreResult(Work);
		Work.Now = Job::Phase::Place;
		Work.Waited = 0;
		Work.Part = 0;
		Work.PartStep = 0;
		Work.Stuck.Reset();
		Work.Applied = {};
		Result.Input = {};
		if (Work.Search.Done())
		{
			Bot.Job = -1;
			--Unfinished;
		}
	}
	return Result;
}

// ---------------------------------------------------------------- results

void Session::AddBlindSpot(std::string Id, std::string Detail)
{
	if (std::none_of(Blind.begin(), Blind.end(), [&](const BlindSpot& Each) { return Each.Id == Id; }))
	{
		Blind.push_back({std::move(Id), std::move(Detail)});
	}
}

/** A run in which nothing could go wrong must not look like one in which nothing did. */
std::vector<BlindSpot> Session::FindBlindSpots() const
{
	std::vector<BlindSpot> Result = Blind;
	const double Whole = double(PlayedSteps) * Config.StepSeconds;
	const double Share = Whole > 0 && !Bots.empty() ? PlayedSeconds / (Whole * BotCount()) : 0;
	if (Share < 0.5 || Whole < 60)
	{
		Result.push_back({"hardly-played", Text("%d bots were alive and free to move for %.0f%% of %.0f s. ", BotCount(), Share * 100, Whole)
			+ (Whole < 60 ? "That is too short to tell anything." : "If a match has to be started, or the dead have to be brought back, let the game do that by itself when bots play, or do it in a game adapter.")});
	}
	if (HasSeenLittle())
	{
		Result.push_back({"barely-explored", Text("The bots saw only %d square metres of the level. Something keeps them where they start: a door, a wall around the start, or input that does not reach their pawns.", Known.VisitedCells())});
	}
	if (!Attention.SawEnemies())
	{
		Result.push_back({"no-enemies", "No enemy was seen, so nothing is known about fights, safe spots and stuck enemies. If the level has enemies, set EnemyClasses. If it has none, accept no-enemies."});
	}
	else if (Attention.AreAllIgnored())
	{
		Result.push_back({"enemies-ignore-bots", (Attention.SecondsInReach() >= 1 ? Text("Enemies never hurt a bot, although bots were within their reach for %.0f s. ", Attention.SecondsInReach()) : std::string("Enemies never hurt a bot and did not come nearer to one. "))
			+ "Difficulty, safe spots, unfair damage and deadly areas were not tested. "
			+ "Either enemies do not go for the bots, or damage does not reach them, or their health is not the value that is read. Enemies should look for the nearest pawn in the game state's PlayerArray; those that ask for player 0 or for local players only miss everybody else, in a co-op game real players too."});
	}
	else if (const std::vector<int> Ignored = Attention.Ignored(); !Ignored.empty())
	{
		std::string Who;
		for (const int Each : Ignored) { Who += (Who.empty() ? "" : ", ") + std::to_string(Each); }
		Result.push_back({"enemies-ignore-some-bots", "Enemies attacked some bots and never these, although they stood in reach: bot " + Who + ". Enemies probably ask for player 0. In a co-op game they would ignore every player but the host. Let them look for the nearest pawn in the game state's PlayerArray."});
	}
	if (Attention.IsHealthFrozen())
	{
		Result.push_back({"health-never-changes", "Bots died, but the health read from them never went down, so unfair damage and safe spots were not judged. Set HealthNames to the property that really changes."});
	}
	if (!bProgress)
	{
		Result.push_back({"no-progress", "The game tells neither a round nor a score, so a match that stops advancing goes unnoticed. Set StageNames to the property that counts rounds."});
	}
	if (Frames.Frames() < 600)
	{
		Result.push_back({"no-frame-times", "Hardly any frame times were measured, so performance was not judged."});
	}
	if (Refused > 0)
	{
		Result.push_back({"cannot-put-back", Text("%d times a bot that fell or was stuck could not be put back, so it was out of play until the game helped it. On a client only the server can move players: run the bots on the server or standalone.", Refused)});
	}
	return Result;
}

RunRecord Session::Record() const
{
	RunRecord Run;
	const double Seconds = double(PlayedSteps) * Config.StepSeconds;
	Run.Seed = Config.Seed;
	Run.Bots = BotCount();
	Run.Seconds = Seconds;
	Run.bCovered = CoveredAt > Known.LastDiscovery();
	Run.Findings = Found;
	Run.BlindSpots = FindBlindSpots();
	int Reached = 0;
	for (const ExplorationMap::Goal& Each : Known.Goals())
	{
		Reached += Each.bReached;
	}
	Run.Metrics["area_covered_m2"] = Known.VisitedCells();
	Run.Metrics["frontiers_left"] = Known.OpenFrontiers();
	Run.Metrics["deaths"] = Fight.Deaths();
	Run.Metrics["minutes_in_reach_of_enemies"] = Attention.SecondsInReach() / 60;
	if (!GoalNames.empty())
	{
		Run.Metrics["goals"] = double(GoalNames.size());
		Run.Metrics["goals_reached"] = Reached;
	}
	if (Fight.Pressure() > 60)
	{
		Run.Metrics["deaths_per_hour_under_pressure"] = Fight.Deaths() * 3600 / Fight.Pressure();
	}
	if (Frames.Frames() > 0)
	{
		Run.Metrics["frame_ms_median"] = Frames.Quantile(0.5);
		Run.Metrics["frame_ms_p95"] = Frames.Quantile(0.95);
		Run.Metrics["frame_ms_p99"] = Frames.Quantile(0.99);
	}
	for (const FrameStats::ZoneTime& Each : Frames.ZoneTimes())
	{
		Run.ZoneMs[Each.Zone] = Each.Milliseconds;
	}
	return Run;
}

RunRecord Session::RecordForCrash() const
{
	RunRecord Run = Record();
	Finding Crash;
	Crash.Kind = Problem::Crash;
	Crash.Time = Run.Seconds;
	Crash.Detail = "The game ended without finishing the run. When last heard of,";
	for (std::size_t I = 0; I < Bots.size(); ++I)
	{
		const PerBot& Bot = *Bots[I];
		Crash.Detail += Text(" bot %d was %s at (%.0f, %.0f, %.0f)%s", int(I), Bot.bAlive ? "alive" : "dead", Bot.Position.X, Bot.Position.Y, Bot.Position.Z, I + 1 < Bots.size() ? "," : ".");
	}
	if (!Bots.empty())
	{
		Crash.Location = Bots.front()->Position;
		Crash.Repro.Start = Crash.Location;
		if (std::vector<Reproduction> Last = Bots.front()->Played.Tail(std::uint64_t(10 / Config.StepSeconds)); !Last.empty())
		{
			Crash.Repro = std::move(Last.front());
		}
	}
	Run.Findings.push_back(std::move(Crash));
	return Run;
}
}
