// Whole runs in the small simulated game: planted defects must be found, placed, merged and reduced; a flawless level
// must give no findings.
#include "coretest.h"

#include "SimWorld.h"

#include "Core/Statistics.h"

#include <chrono>
#include <set>

using namespace sim;

namespace
{
SessionConfig ConfigFor(std::uint64_t Seed)
{
	SessionConfig Config;
	Config.Seed = Seed;
	Config.Map.StepHeight = StepUp;
	Config.Map.JumpHeight = 110;
	return Config;
}

struct Outcome
{
	RunRecord Run;
	std::vector<Finding> Findings;
};

Outcome PlayLevel(const Level& Map, const Rules& Rule, int Bots, std::uint64_t Seed, double Seconds, const std::vector<Vec3>& Goals = {})
{
	Session Run(ConfigFor(Seed));
	for (int I = 0; I < Bots; ++I) { Run.AddBot(PlayerModel::FromSkill(0.5 + 0.4 * I / Bots, Mix(Seed, std::uint64_t(I)))); }
	for (const Vec3& Each : Goals) { Run.AddGoal(Each, "Goal"); }
	Game World(Map, Rule, Bots, Seed);
	Play(World, Run, {Seconds, true, 10});
	EXPECT(!Run.IsReducing());
	return {Run.Record(), Run.Findings()};
}

std::string BlindSpots(const RunRecord& Run)
{
	std::string Result;
	for (const BlindSpot& Each : Run.BlindSpots) { Result += Each.Id + " "; }
	return Result;
}

const Finding* Only(const std::vector<Finding>& Findings, Problem Kind)
{
	const Finding* Result = nullptr;
	for (const Finding& Each : Findings)
	{
		if (Each.Kind == Kind) { Result = Result ? Result : &Each; }
	}
	return Result;
}

void PrintFindings(const char* Title, std::uint64_t Seed, const std::vector<Finding>& Findings)
{
	for (const Finding& Each : Findings)
	{
		std::printf("NOTE %s, seed %d: %s x%d at (%.0f, %.0f, %.0f) %s\n", Title, int(Seed), Info(Each.Kind).Name, Each.Count, Each.Location.X, Each.Location.Y, Each.Location.Z, Each.Detail.c_str());
	}
}

/** Plays a reproduction in a fresh game without any help from the session. */
Body Follow(const Level& Map, const Rules& Rule, const Reproduction& Way, double MoreSeconds = 0)
{
	Game World(Map, Rule, 1, 1);
	World.bPeaceful = true;
	World.bRespawn = false;
	World.Spawn(0, Way.Start);
	std::vector<Action> Input(1);
	const auto Hold = [&](const Action& What, std::uint32_t Steps)
	{
		Input[0] = What;
		for (std::uint32_t I = 0; I < 2 * Steps; ++I) { World.Step(Input); }
	};
	Hold({}, 5);
	for (const Segment& Part : Way.Segments) { Hold(Part.Input, Part.Steps); }
	Hold({}, std::uint32_t(MoreSeconds * 10));
	return World.Players[0].Who;
}

/** After following the steps, a second of walking and one of jumping in every direction get the player nowhere. */
bool IsHeldAfter(const Level& Map, const Rules& Rule, Reproduction Way, const Vec3& Where)
{
	const Vec3 End = Follow(Map, Rule, Way, 1).At;
	if (Distance(End, Where) > 100) { return false; }
	for (int I = 0; I < 2 * Sectors; ++I)
	{
		Action Input;
		Input.MoveToward(I * 45);
		Input.Buttons = I < Sectors ? 0 : ButtonJump;
		Way.Segments.push_back({Input, 10});
		if (Distance2D(Follow(Map, Rule, Way).At, End) > 80) { return false; }
	}
	return true;
}

/** The finding can be followed by hand, is short, and nothing in it is superfluous. */
void ExpectGoodReproduction(const Finding& Each, const std::function<bool(const Reproduction&)>& Shows)
{
	EXPECT_EQ(Each.ReplaysTried, 3);
	EXPECT_EQ(Each.ReplaysShown, 3);
	EXPECT(Each.Repro.Segments.size() >= 1 && Each.Repro.Segments.size() <= 8);
	EXPECT(Each.Repro.Steps() <= 80);
	EXPECT(Shows(Each.Repro));
	// How near is near enough to be stuck is a matter of degree, so only the other kinds are held to this.
	for (std::size_t I = 0; I < Each.Repro.Segments.size() && Each.Kind != Problem::Stuck; ++I)
	{
		Reproduction Without = Each.Repro;
		Without.Segments.erase(Without.Segments.begin() + std::ptrdiff_t(I));
		EXPECT(!Shows(Without));
	}
}

/** Square metres a player can stand on, going by the blocks: what full coverage means. */
int ReachableCells(const Level& Map, const Vec3& From)
{
	std::set<std::array<int, 3>> Seen;
	std::set<std::array<int, 3>> Metres;
	std::vector<std::array<int, 3>> Open{{Level::Cell(From.X), Level::Cell(From.Y), Level::Cell(From.Z + 1)}};
	const auto Stands = [&](int I, int J, int K) { return Map.IsSolid(I, J, K - 1) && !Map.Overlaps({(I + 0.5) * Block, (J + 0.5) * Block, K * Block}, Tall); };
	Seen.insert(Open[0]);
	while (!Open.empty())
	{
		const auto [I, J, K] = Open.back();
		Open.pop_back();
		Metres.insert({I / 2, J / 2, K / 3});
		for (const auto& [DI, DJ] : {std::pair{1, 0}, {-1, 0}, {0, 1}, {0, -1}})
		{
			for (int Up = 2; Up >= -K; --Up) // Jumps two blocks up, drops any distance.
			{
				const std::array<int, 3> Next{I + DI, J + DJ, K + Up};
				if (Stands(Next[0], Next[1], Next[2]))
				{
					if (Seen.insert(Next).second) { Open.push_back(Next); }
					break;
				}
			}
		}
	}
	return int(Metres.size());
}
}

// ---------------------------------------------------------------- nothing wrong

TEST(AFlawlessLevelGivesNoFindings)
{
	int Deaths = 0;
	for (std::uint64_t Seed = 101; Seed <= 106; ++Seed)
	{
		const Outcome Result = PlayLevel(CleanLevel(), CleanRules(Seed % 2 ? 6 : 0), Seed % 3 ? 4 : 2, Seed, 600, {At(40, 40, 6), At(4, 4)});
		PrintFindings("flawless level", Seed, Result.Findings);
		EXPECT_EQ(BlindSpots(Result.Run), Seed % 2 ? "" : "no-enemies no-progress ");
		EXPECT(Result.Findings.empty());
		Deaths += int(Result.Run.Metrics.at("deaths"));
	}
	EXPECT(Deaths > 20); // The enemies were real.
}

// ---------------------------------------------------------------- what a run could not see

TEST(ARunThatSawNothingSaysSo)
{
	// Each way of not playing for real must be named, and only that one.
	const auto Played = [](const Rules& Rule, double Seconds = 200) { return BlindSpots(PlayLevel(CleanLevel(), Rule, 3, 1, Seconds).Run); };
	EXPECT_EQ(Played(CleanRules(6)), "");
	EXPECT_EQ(Played(CleanRules(6), 25), "hardly-played ");
	Rules Rule = CleanRules(6);
	Rule.Hunted = 0; // As when enemies look for player controllers and the bots have none.
	EXPECT_EQ(Played(Rule), "enemies-ignore-bots ");
	Rule.bWander = true;
	EXPECT_EQ(Played(Rule), "enemies-ignore-bots ");
	Rule.Hunted = 1; // As when they always go for player 0.
	EXPECT_EQ(Played(Rule, 500), "enemies-ignore-some-bots ");
	Rule = CleanRules(6);
	Rule.EnemyDamage = 0;
	EXPECT_EQ(Played(Rule), "enemies-ignore-bots ");
	EXPECT_EQ(Played(CleanRules(0)), "no-enemies no-progress ");
}

TEST(BotsThatNeverGetToPlayAreNoCleanResult)
{
	// Forty minutes in front of a match that never starts, in a cell, or without a word about their health.
	const auto Wait = [](auto Change)
	{
		Session Run(ConfigFor(1));
		Run.AddBot(PlayerModel{});
		Observation Seen;
		for (Probe& Each : Seen.Probes) { Each.bBlocked = Each.bBlockedAbove = true; }
		for (int Step = 0; Step < 24000; ++Step)
		{
			Change(Seen, Step);
			Run.BeginStep(Step, 1);
			Run.Step(0, Seen);
			Run.EndStep();
			for (int I = 0; I < 6 && Seen.bAlive; ++I) { Run.AddFrame(Seen.Position, 10); }
		}
		Run.Finish();
		EXPECT(Run.Findings().empty());
		return BlindSpots(Run.Record());
	};
	EXPECT_EQ(Wait([](Observation&, int) {}), "hardly-played barely-explored no-enemies no-frame-times ");
	EXPECT_EQ(Wait([](Observation& Seen, int) { Seen.bAlive = true; Seen.bCanMove = false; }), "hardly-played barely-explored no-enemies ");
	Session Nobody(ConfigFor(1));
	for (int Step = 0; Step < 6000; ++Step)
	{
		Nobody.BeginStep(Step, 1);
		Nobody.EndStep();
	}
	Nobody.Finish();
	EXPECT_EQ(BlindSpots(Nobody.Record()), "hardly-played barely-explored no-enemies no-frame-times ");
}

TEST(GoalsAreNotCalledUnreachableFromACell)
{
	// Locked in at the start until something opens, a bot has soon tried everything.
	Level Map = CleanLevel();
	Map.Fill(18, 18, Ground, 24, 24, Ground + 6);
	Map.Fill(19, 19, Ground, 23, 23, Ground + 6, false);
	Rules Rule = CleanRules(0);
	Rule.PlayerSpawns = {At(20, 20), At(21, 21)};
	const Outcome Result = PlayLevel(Map, Rule, 2, 1, 300, {At(40, 40, 6)});
	EXPECT(Result.Findings.empty());
	EXPECT(BlindSpots(Result.Run).find("barely-explored") != std::string::npos);
}

// ---------------------------------------------------------------- planted defects

TEST(GeometryDefectsAreFoundPlacedAndReduced)
{
	Level Map = CleanLevel();
	Map.Fill(12, 1, 0, 14, 3, Ground, false);   // A hole in the world.
	Map.Fill(3, 20, 2, 9, 26, Ground, false);   // A pit two metres deep: in, but not out.
	Map.Fill(40, 20, 1, 42, 22, Ground, false); // A shaft one player wide.
	Rules Rule = CleanRules(0);
	Rule.Sticky.push_back({At(45.5, 2), 45});   // Collision that holds a player fast.
	double Longest = 0;
	for (std::uint64_t Seed = 1; Seed <= 4; ++Seed)
	{
		const Outcome Result = PlayLevel(Map, Rule, 2, Seed, 600);
		const Finding* Fall = Only(Result.Findings, Problem::FellOutOfWorld);
		const Finding* Trap = Only(Result.Findings, Problem::Trapped);
		if (Result.Findings.size() != 4) { PrintFindings("geometry", Seed, Result.Findings); }
		EXPECT_EQ(Result.Findings.size(), std::size_t(4)); // Each exactly once, however often it was met.
		REQUIRE(Fall && Trap);
		const auto Between = [](const Vec3& Where, double X0, double Y0, double X1, double Y1, double Margin) { return Where.X > X0 - Margin && Where.X < X1 + Margin && Where.Y > Y0 - Margin && Where.Y < Y1 + Margin; };
		EXPECT(Between(Fall->Location, 600, 50, 700, 150, 60));
		EXPECT(Between(Trap->Location, 150, 1000, 450, 1300, 0));
		EXPECT_NEAR(Trap->Location.Z, 100, 1);
		ExpectGoodReproduction(*Fall, [&](const Reproduction& Way) { return Follow(Map, Rule, Way, 2).At.Z < 0; });
		ExpectGoodReproduction(*Trap, [&](const Reproduction& Way) { return std::fabs(Follow(Map, Rule, Way, 2).At.Z - 100) < 1; });
		Longest = std::max({Longest, double(Fall->Repro.Steps()), double(Trap->Repro.Steps())});
		int Shafts = 0, Held = 0;
		for (const Finding& Each : Result.Findings)
		{
			if (Each.Kind != Problem::Stuck) { continue; }
			const bool bShaft = Between(Each.Location, 2000, 1000, 2100, 1100, 0) && Each.Location.Z < 60;
			const bool bHeld = Distance(Each.Location, At(45.5, 2)) < 60;
			Shafts += bShaft;
			Held += bHeld;
			ExpectGoodReproduction(Each, [&](const Reproduction& Way) { return IsHeldAfter(Map, Rule, Way, Each.Location); });
		}
		EXPECT_EQ(Shafts, 1);
		EXPECT_EQ(Held, 1);
	}
	std::printf("NOTE geometry: longest of 16 reduced reproductions takes %.1f s of input, recorded over up to 30 s\n", Longest / 10);
}

TEST(PlacesOutOfReachOfEnemiesAreFound)
{
	Level Map = CleanLevel();
	Map.Fill(38, 20, Ground, 42, 24, Ground + 2); // A crate players can jump onto and enemies cannot.
	Rules Rule = CleanRules(6);
	Rule.EnemyReach = 95;
	const auto OnCrate = [](const Vec3& Where) { return Where.X > 1875 && Where.X < 2125 && Where.Y > 975 && Where.Y < 1225 && std::fabs(Where.Z - 400) < 1; };
	for (std::uint64_t Seed = 1; Seed <= 4; ++Seed)
	{
		const Outcome Result = PlayLevel(Map, Rule, 2, Seed, 600);
		if (Result.Findings.size() != 1) { PrintFindings("safe crate", Seed, Result.Findings); }
		EXPECT_EQ(Result.Findings.size(), std::size_t(1));
		const Finding* Spot = Only(Result.Findings, Problem::SafeSpot);
		REQUIRE(Spot);
		EXPECT(OnCrate(Spot->Location));
		ExpectGoodReproduction(*Spot, [&](const Reproduction& Way)
		{
			const Vec3 End = Follow(Map, Rule, Way, 2).At;
			return OnCrate(End) && Distance2D(End, Spot->Location) <= 120;
		});
	}
}

TEST(UnreachablePlacesAreReportedOnlyOnceEverythingWasTried)
{
	Level Map = CleanLevel();
	Map.Fill(8, 42, Ground + 4, 12, 46, Ground + 5); // A platform with no way up.
	const std::vector<Vec3> Goals{At(10, 44, 5), At(40, 40, 6)};
	const Outcome Whole = PlayLevel(Map, CleanRules(0), 2, 3, 600, Goals);
	EXPECT(Whole.Run.bCovered);
	EXPECT_EQ(Whole.Findings.size(), std::size_t(1));
	const Finding* Missing = Only(Whole.Findings, Problem::Unreachable);
	REQUIRE(Missing);
	EXPECT(Missing->Location == Goals[0]);
	EXPECT_EQ(Whole.Run.Metrics.at("goals_reached"), 1.0);
	const Outcome Brief = PlayLevel(Map, CleanRules(0), 2, 3, 40, Goals);
	EXPECT(!Brief.Run.bCovered && Brief.Findings.empty()); // Too early to tell.
}

TEST(EnemyAndFightDefectsAreFound)
{
	struct Case { const char* Name; Problem Kind; Vec3 Where; double Within; std::function<void(Level&, Rules&)> Plant; double Seconds; };
	const Case Cases[] = {
		{"doorway that holds enemies", Problem::EnemyStuck, At(30, 24), 350, [](Level& Map, Rules& Rule) {
			Rule.EnemySpawns = {At(42, 6)};
			Map.Fill(32, 10, Ground, 33, 14, Ground + 6);
			Map.Fill(32, 20, Ground, 33, 30, Ground + 6);
			Map.Fill(32, 24, Ground, 33, 26, Ground + 6, false);
			Rule.EnemySnag = {{At(32.5, 24.5), 60}}; }, 600},
		{"last enemy walled in", Problem::SoftLock, At(3, 1), 60, [](Level& Map, Rules& Rule) {
			Map.Fill(2, 1, Ground, 6, 3, Ground + 6);
			Map.Fill(3, 1, Ground, 4, 2, Ground + 4, false);
			Rule.LostInRound = 2;
			Rule.SealedRoom = At(3, 1); }, 400},
		{"trap without a warning", Problem::UnfairDamage, At(40, 8), 260, [](Level&, Rules& Rule) { Rule.Enemies = 2; Rule.Turret = {At(40, 8), 200}; }, 600},
		{"place that renders slowly", Problem::SlowArea, {500, 500, 250}, 10, [](Level&, Rules& Rule) { Rule.Enemies = 0; Rule.Slow.push_back({{500, 500, 300}, 600}); }, 600},
		{"memory that is never freed", Problem::MemoryGrowth, {}, 0, [](Level&, Rules& Rule) { Rule.Enemies = 0; Rule.LeakPerMinute = 30; }, 900}};
	for (const Case& Each : Cases)
	{
		int Seen = 0;
		for (std::uint64_t Seed = 1; Seed <= 3; ++Seed)
		{
			Level Map = CleanLevel();
			Rules Rule = CleanRules(6);
			Each.Plant(Map, Rule);
			const Outcome Result = PlayLevel(Map, Rule, 2, Seed, Each.Seconds);
			const Finding* Match = Only(Result.Findings, Each.Kind);
			Seen += Match && Distance(Match->Location, Each.Where) <= Each.Within;
			// Enemies that never arrive can also keep a round from ending, or stand near a player without attacking. Nothing
			// else may be reported.
			const bool bClean = std::all_of(Result.Findings.begin(), Result.Findings.end(), [&](const Finding& Any)
				{ return Any.Kind == Each.Kind || (Each.Kind == Problem::EnemyStuck && (Any.Kind == Problem::SoftLock || Any.Kind == Problem::SafeSpot)); });
			if (!bClean || !Match || Distance(Match->Location, Each.Where) > Each.Within) { PrintFindings(Each.Name, Seed, Result.Findings); }
			EXPECT(bClean);
		}
		if (Seen != 3) { std::printf("NOTE %s: %d of 3\n", Each.Name, Seen); }
		EXPECT_EQ(Seen, 3);
	}
}

TEST(ACrashLeavesARecord)
{
	Session Run(ConfigFor(5));
	Run.AddBot(PlayerModel{});
	Run.AddBot(PlayerModel{});
	Game World(CleanLevel(), CleanRules(4), 2, 5);
	Play(World, Run, {30, false, 10});
	const RunRecord Left = Run.RecordForCrash();
	REQUIRE(!Left.Findings.empty());
	const Finding& Crash = Left.Findings.back();
	EXPECT(Crash.Kind == Problem::Crash);
	EXPECT(Crash.Detail.find("bot 1 was") != std::string::npos);
	EXPECT(Crash.Repro.Steps() > 0);
	RunRecord Back;
	EXPECT(ReadRun(WriteRun(Left), Back) && !Back.bFinished && Back.Findings.size() == Left.Findings.size());
}

// ---------------------------------------------------------------- exploring and playing

TEST(ExplorationBeatsWandering)
{
	const Level Map = CleanLevel();
	const int All = ReachableCells(Map, At(20, 21));
	const auto Explore = [&](int Bots, std::uint64_t Seed, double Seconds, bool bWander)
	{
		Session Run(ConfigFor(Seed));
		for (int I = 0; I < Bots; ++I) { Run.AddBot(PlayerModel::FromSkill(0.7, Mix(Seed, std::uint64_t(I)))); }
		Game World(Map, CleanRules(0), Bots, Seed);
		if (!bWander)
		{
			Play(World, Run, {Seconds, false, 10});
			return double(Run.Map().VisitedCells()) / All;
		}
		// Walks straight for a while, then turns, and jumps now and then.
		Rng Random(Seed);
		ExplorationMap Covered(ConfigFor(Seed).Map);
		std::vector<Action> Input(1);
		int Cell = -1;
		for (double Time = 0; Time < Seconds; Time += Tick)
		{
			if (Random.Unit() < 0.04) { Input[0].MoveToward(Random.Range(0, 360)); }
			Input[0].Buttons = Random.Unit() < 0.05 ? ButtonJump : 0;
			World.Step(Input);
			if (World.Players[0].Who.bGrounded) { Cell = Covered.Arrive(World.Players[0].Who.At, Cell, 0.2, Time); }
		}
		return double(Covered.VisitedCells()) / All;
	};
	double Bot = 0, Walk = 0, Alone = 0, Team = 0;
	constexpr int Seeds = 5;
	for (std::uint64_t Seed = 1; Seed <= Seeds; ++Seed)
	{
		Bot += Explore(1, Seed, 300, false) / Seeds;
		Walk += Explore(1, Seed, 300, true) / Seeds;
		Alone += Explore(1, Seed, 75, false) / Seeds;
		Team += Explore(4, Seed, 75, false) / Seeds;
	}
	std::printf("NOTE coverage of %d reachable square metres: after 300 s one bot %.0f%%, random walk %.0f%%; after 75 s one bot %.0f%%, four bots %.0f%%\n", All, Bot * 100, Walk * 100, Alone * 100, Team * 100);
	EXPECT(Bot > 0.9);
	EXPECT(Bot > 2 * Walk);
	EXPECT(Team > 2 * Alone);
}

TEST(BetterPlayersSurviveLonger)
{
	const Level Map = CleanLevel();
	const auto Survival = [&](double Skill)
	{
		std::vector<double> Seconds;
		for (std::uint64_t Seed = 1; Seed <= 30; ++Seed)
		{
			Game World(Map, CleanRules(8), 1, Seed);
			World.bRespawn = false;
			World.Spawn(0, At(20, 21));
			Session Fight(ConfigFor(Seed));
			Fight.AddBot(PlayerModel::FromSkill(Skill, Seed));
			std::vector<Action> Input(1);
			std::vector<Threat> Threats;
			std::vector<Interest> Interests;
			std::vector<Ally> Allies;
			while (World.Players[0].bAlive && Fight.Time() < 400)
			{
				Observation Seen;
				World.See(0, Seen, Threats, Interests, Allies);
				Fight.BeginStep(World.Kills, World.Round);
				Input[0] = Fight.Step(0, Seen).Input;
				Fight.EndStep();
				World.Step(Input);
				World.Step(Input);
			}
			Seconds.push_back(Fight.Time());
		}
		return Seconds;
	};
	const std::vector<double> Poor = Survival(0.05), Fair = Survival(0.5), Good = Survival(0.95);
	std::printf("NOTE survival, typical seconds alone against growing rounds: skill 0.05 %.0f, 0.5 %.0f, 0.95 %.0f\n", Median(Poor), Median(Fair), Median(Good));
	EXPECT(RankedHigher(Poor, Fair) < 0.02);
	EXPECT(RankedHigher(Fair, Good) < 0.02);
}

// ---------------------------------------------------------------- the machinery

TEST(EqualSeedsGiveEqualRuns)
{
	const auto Trace = [](std::uint64_t Seed)
	{
		Level Map = CleanLevel();
		Map.Fill(3, 20, 2, 9, 26, Ground, false);
		Session Run(ConfigFor(Seed));
		for (int I = 0; I < 3; ++I) { Run.AddBot(PlayerModel::FromSkill(0.4, std::uint64_t(I))); }
		Game World(Map, CleanRules(6), 3, Seed);
		Play(World, Run, {200, true, 10});
		std::vector<std::uint8_t> All;
		for (int I = 0; I < 3; ++I)
		{
			const std::vector<std::uint8_t> Bytes = Run.Recording(I).Bytes();
			All.insert(All.end(), Bytes.begin(), Bytes.end());
		}
		return std::pair{All, WriteRun(Run.Record())};
	};
	const auto First = Trace(7), Second = Trace(7), Other = Trace(8);
	EXPECT(First == Second);
	EXPECT(First.first != Other.first);
	std::printf("NOTE recording: %.1f kB per bot and hour while fighting and exploring\n", double(First.first.size()) / 3 * 18 / 1000);
	EXPECT(double(First.first.size()) / 3 / (200 * 10) < 8); // Bytes per step.
}

TEST(NonsenseObservationsDoNoHarm)
{
	for (std::uint64_t Seed = 1; Seed <= 6; ++Seed)
	{
		Rng Random(Seed);
		const double Odd[] = {std::nan(""), HUGE_VAL, -HUGE_VAL, 1e300, 0, -1, 1e7, 100};
		const auto Any = [&](double Usual) { return Random.Unit() < 0.1 ? Odd[Random.Below(8)] : Usual; };
		SessionConfig Config = ConfigFor(Seed);
		if (Seed == 1)
		{
			Config.StepSeconds = std::nan("");
			Config.Map = {std::nan(""), -5, 0, -1};
			Config.SafeSpotEnemies = -3;
			Config.SoftLockSeconds = 0;
		}
		Session Run(Config);
		PlayerModel Mad;
		Mad.AimErrorDegrees = Mad.Caution = std::nan("");
		Mad.ReactionSeconds = -1e300;
		for (int I = 0; I < 3; ++I) { Run.AddBot(Mad); }
		Run.AddGoal({std::nan(""), 0, 0}, "Nowhere");
		Run.AddGoal({500, 0, 0}, std::string(2000, 'x'));
		EXPECT(!Run.Step(-1, {}).bRelocate && !Run.Step(99, {}).bRelocate);
		std::vector<Threat> Threats(8);
		std::vector<Interest> Interests(4);
		std::vector<Ally> Allies(3);
		for (int Step = 0; Step < 3000; ++Step)
		{
			if (Step == 2000) { Run.Finish(); }
			Run.BeginStep(Any(Step / 50), Random.Unit() < 0.05 ? int(Random.Next()) : Step / 100);
			for (int Bot = 0; Bot < 3; ++Bot)
			{
				Observation Seen;
				Seen.bAlive = Random.Unit() < 0.95;
				Seen.bGrounded = Random.Unit() < 0.8;
				Seen.bCanMove = Random.Unit() < 0.95;
				Seen.bFloorBelow = Random.Unit() < 0.9;
				Seen.Position = {Any(Random.Range(0, 900)), Any(Random.Range(0, 900)), Any(0)};
				Seen.Health = Any(Random.Unit());
				Seen.Ammo = Any(Random.Unit());
				for (Probe& Each : Seen.Probes) { Each = {Random.Unit() < 0.3, Random.Unit() < 0.5, Random.Unit() < 0.7, Any(0)}; }
				for (Threat& Each : Threats) { Each = {std::uint32_t(Random.Below(12)), {Any(Random.Range(0, 900)), Any(300), Any(0)}, Any(100), Random.Unit() < 0.8, Random.Unit() < 0.8}; }
				for (Interest& Each : Interests) { Each = {std::uint32_t(Random.Below(6)), InterestKind(Random.Below(5)), {Any(200), Any(300), Any(0)}, Any(1), Random.Unit() < 0.8}; }
				for (Ally& Each : Allies) { Each = {{Any(100), Any(100), Any(0)}, false}; }
				Seen.Threats = Threats;
				Seen.Interests = Interests;
				Seen.Allies = Allies;
				const Command Order = Run.Step(Bot, Seen);
				if (Order.Input.Move > 32 || (Order.bRelocate && !IsSane(Order.RelocateTo))) { EXPECT(Order.Input.Move <= 32 && IsSane(Order.RelocateTo)); }
			}
			Run.AddFrame({Any(0), Any(0), Any(0)}, Any(16));
			Run.AddMemory(Any(1000));
			Run.EndStep();
		}
		for (const Finding& Each : Run.Findings()) { EXPECT(IsSane(Each.Location)); }
		RunRecord Back;
		EXPECT(ReadRun(WriteRun(Run.RecordForCrash()), Back));
	}
}

TEST(ABotThatNeverStoodIsPutBackWhereItAppeared)
{
	Session Run(ConfigFor(1));
	Run.AddBot({});
	Observation Seen;
	Seen.bAlive = Seen.bCanMove = true;
	Seen.bGrounded = Seen.bFloorBelow = false;
	Seen.Health = 1;
	Seen.Position = {5000, -4000, 900};
	bool bRescued = false;
	for (int I = 0; I < 50 && !bRescued; ++I)
	{
		Run.BeginStep(0, 0);
		const Command Order = Run.Step(0, Seen);
		Run.EndStep();
		bRescued = Order.bRelocate;
		EXPECT(!bRescued || Distance(Order.RelocateTo, {5000, -4000, 900}) < 1);
		Seen.Position.Z -= 60;
	}
	EXPECT(bRescued);
}

TEST(LargeLevelsAndCrowdsStayCheap)
{
	// 90,000 known square metres with an unexplored rim, and a crowd of 200 seen by eight bots.
	const auto Ms = [](auto Work)
	{
		const auto Begin = std::chrono::steady_clock::now();
		Work();
		return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - Begin).count();
	};
	ExplorationMap Big;
	std::array<Probe, Sectors> Open;
	Open.fill({false, false, true, 0});
	constexpr int Side = 300;
	const double Built = Ms([&]
	{
		for (int X = 0; X < Side; ++X)
		{
			int Cell = -1;
			for (int Y = 0; Y < Side; ++Y)
			{
				const Vec3 Feet{X * 100 + 50.0, (X % 2 ? Side - 1 - Y : Y) * 100 + 50.0, 0};
				Cell = Big.Arrive(Feet, Cell, 0.25, X);
				Big.Look(Cell, Feet, Open);
			}
		}
	});
	EXPECT(Big.VisitedCells() == Side * Side);
	std::vector<int> Path;
	const int Middle = Big.Find({15050, 15050, 0});
	TaskResult Next;
	const double Far = Ms([&] { Next = Big.Choose({Middle, Middle, 0.1, 1, false, {}}, Path); });
	EXPECT(Next.Goal.Kind == TaskKind::Reach && Path.size() > 100);
	const int Corner = Big.Find({150, 150, 0});
	const double Close = Ms([&] { for (int I = 0; I < 100; ++I) { Next = Big.Choose({Corner, Corner, 0.1, 1, false, {}}, Path); } }) / 100;
	EXPECT(Path.size() < 10);

	Session Run(ConfigFor(1));
	for (int I = 0; I < 8; ++I) { Run.AddBot(PlayerModel{}); }
	std::vector<Threat> Crowd;
	Observation Seen;
	Seen.bAlive = true;
	Seen.Probes = Open;
	const double Step = Ms([&]
	{
		for (int S = 0; S < 200; ++S)
		{
			Run.BeginStep(S, 1);
			Crowd.clear();
			for (int I = 0; I < 200; ++I) { Crowd.push_back({std::uint32_t(I), {std::cos(I * 0.7) * (4000 - S * 10), std::sin(I * 0.7) * (4000 - S * 10), 0}, 100, true, true}); }
			for (int Bot = 0; Bot < 8; ++Bot)
			{
				Seen.Position = {Bot * 200.0 + S * 10, Bot * 100.0, 0};
				Seen.Threats = Crowd;
				Run.Step(Bot, Seen);
			}
			Run.EndStep();
		}
	}) / 200;
	std::printf("NOTE speed: %d cells learned in %.0f ms; choosing a goal takes %.2f ms across the whole level, %.3f ms when one is near; one decision of eight bots facing 200 enemies %.2f ms\n", Big.Cells(), Built, Far, Close, Step);
	EXPECT(Far < 1000 && Close < 20 && Step < 50); // Generous: the machine may be busy, and sanitizers cost ten times as much.
}
