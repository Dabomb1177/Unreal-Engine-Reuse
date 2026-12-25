#include "Core/CrowdManager.h"
#include "Sim.h"
#include "coretest.h"

#include <chrono>

using namespace reuse::crowdbudget;

namespace
{
double Percentile(std::vector<double>& Values, double Share)
{
	std::sort(Values.begin(), Values.end());
	return Values.empty() ? 0 : Values[static_cast<std::size_t>(Share * static_cast<double>(Values.size() - 1))];
}

double Seconds()
{
	return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

/**
 * Counts level changes, and how often a level went down and up again. A required level may follow
 * at once after a level went down, but it then holds, so three returns within the hold time are a mistake.
 */
struct FlickerWatch
{
	struct Last { CharacterId Id; int Level = 0; bool bWentDown = false; double ReturnedAt[2] = {-1e9, -1e9}; };
	std::vector<Last> Before;
	int Changes = 0;
	int Returns = 0;
	int TooMany = 0;

	void Look(const Sim& Game, int Channel, double Hold)
	{
		Before.resize(Game.Crowd.size());
		for (std::size_t I = 0; I < Before.size(); ++I)
		{
			const int Level = Game.Manager.LevelOf(Game.Crowd[I].Id, Channel);
			Last& Each = Before[I];
			if (!(Each.Id == Game.Crowd[I].Id))
			{
				Each = {Game.Crowd[I].Id, Level};
			}
			Changes += Level != Each.Level;
			if (Level < Each.Level && Each.bWentDown)
			{
				++Returns;
				TooMany += Game.Time - Each.ReturnedAt[0] < Hold;
				Each.ReturnedAt[0] = Each.ReturnedAt[1];
				Each.ReturnedAt[1] = Game.Time;
			}
			Each.bWentDown = Level == Each.Level ? Each.bWentDown : Level > Each.Level;
			Each.Level = Level;
		}
	}
};
}

TEST(ServerBudgetsHoldUnderChangingLoad)
{
	const char* const Names[] = {"AI", "movement"};
	const CrowdConfig Config = Sim::ServerConfig();
	Sim Game(1, Config, 4);
	Game.Frame = 1 / 30.0;
	Game.RealCost[0] = 2.5; // what the configuration says about costs is wrong
	Game.RealCost[1] = 0.6;
	std::vector<double> Used[2];
	double Everything[2] = {};
	int Frames = 0;
	for (int Phase = 0; Phase < 20; ++Phase)
	{
		Game.SetCount(Phase == 0 ? 350 : 50 + Game.R.Int(300));
		for (int F = 0; F < 150; ++F, ++Frames)
		{
			Game.Step();
			for (int C = 0; C < 2; ++C)
			{
				const double Budget = Config.Channels[C].BudgetMs;
				const ChannelReport Report = Game.Manager.Report(C);
				Used[C].push_back(Report.MeasuredMs / Budget);
				Everything[C] += Config.Channels[C].UpdateMs * Game.RealCost[C] * static_cast<double>(Game.Crowd.size());
				// Once the budget is spent, only updates that were promised to a character may follow.
				EXPECT(Report.Overcommitted || Report.MeasuredMs - Game.MustMs[C] < Budget + 0.5);
			}
		}
	}
	for (int C = 0; C < 2; ++C)
	{
		const double Middle = Percentile(Used[C], 0.5), High = Percentile(Used[C], 0.99), Most = Percentile(Used[C], 1);
		std::printf("  %-8s budget %.1f ms, everyone at full rate %.1f ms; used of the budget: median %.0f %%, 99th percentile %.0f %%, worst frame %.0f %%\n",
			Names[C], Config.Channels[C].BudgetMs, Everything[C] / Frames, 100 * Middle, 100 * High, 100 * Most);
		EXPECT(High < 1.1);
		EXPECT(Most < 1.6);
		EXPECT(Middle > 0.75); // a budget that is not used would be easy to keep
	}
}

TEST(WorkThatTheEngineRunsStaysNearItsBudget)
{
	const CrowdConfig Config = Sim::EngineServerConfig();
	Sim Game(17, Config, 4);
	Game.Frame = 1 / 30.0;
	Game.BaseMs = 5;
	std::vector<double> Used[2];
	for (int Phase = 0; Phase < 12; ++Phase)
	{
		Game.SetCount(Phase == 0 ? 350 : 100 + Game.R.Int(300));
		for (int F = 0; F < 150; ++F)
		{
			Game.Step();
			for (int C = 0; C < 2; ++C)
			{
				EXPECT(Game.Manager.Runs(C).empty()); // never run twice
				Used[C].push_back(Game.PacedMs[C] / Config.Channels[C].BudgetMs);
			}
		}
	}
	for (int C = 0; C < 2; ++C)
	{
		const double Middle = Percentile(Used[C], 0.5), High = Percentile(Used[C], 0.99);
		std::printf("  %s: used of the budget: median %.0f %%, 99th percentile %.0f %%\n", C == 0 ? "AI      " : "movement", 100 * Middle, 100 * High);
		EXPECT(Middle > 0.75 && Middle < 1);
		EXPECT(High < 1.4);
	}
}

TEST(WorkThatTheEngineRunsShrinksWhenItIsMoreExpensiveThanExpected)
{
	for (const double Real : {0.3, 1.0, 3.0})
	{
		CrowdConfig Config = Sim::EngineServerConfig();
		Config.TargetMs = 15;
		Sim Game(18, Config, 4);
		Game.Frame = 1 / 30.0;
		Game.BaseMs = 5;
		Game.RealCost[0] = Game.RealCost[1] = Real;
		Game.SetCount(Real > 1 ? 150 : 300); // more would not even fit at the lowest levels
		Game.Play(5);
		std::vector<double> Total, Shares;
		for (int F = 0; F < 1500; ++F)
		{
			Game.Step();
			Total.push_back(Game.TotalMs / Config.TargetMs);
			Shares.push_back(Game.Manager.BudgetShare());
		}
		const double Middle = Percentile(Total, 0.5), High = Percentile(Total, 0.99);
		const double Least = Percentile(Shares, 0.05), Most = Percentile(Shares, 0.95);
		std::printf("  real costs %.1f times the guess: frame %.0f %% of the target, 99th percentile %.0f %%, budgets between %.0f %% and %.0f %%\n",
			Real, 100 * Middle, 100 * High, 100 * Least, 100 * Most);
		EXPECT(High < 1.1);
		EXPECT(Most - Least < 0.2); // no waves
		EXPECT(Real > 1 ? Middle > 0.8 && Most < 0.7 : Least > 0.95);
	}
}

TEST(WrongFirstGuessesAreCorrected)
{
	for (const double Real : {0.1, 10.0})
	{
		const CrowdConfig Config = Sim::ServerConfig();
		Sim Game(2, Config, 2);
		Game.RealCost[0] = Game.RealCost[1] = Real;
		Game.SetCount(Real > 1 ? 25 : 1500);
		int Over = 0;
		double Late = 0;
		for (int F = 0; F < 600; ++F)
		{
			Game.Step();
			for (int C = 0; C < 2; ++C)
			{
				const double Ms = Game.Manager.Report(C).MeasuredMs;
				Over += Ms > 1.3 * Config.Channels[C].BudgetMs;
				Late += F >= 300 ? Ms / Config.Channels[C].BudgetMs / 600 : 0;
			}
		}
		std::printf("  real costs %4.1f times the guess: %d of 1200 channel frames more than 30 %% over, %.0f %% of the budget used after 5 s\n",
			Real, Over, 100 * Late);
		EXPECT(Over <= 6);
		EXPECT(Late > 0.7 && Late < 1.05);
	}
}

TEST(CostJumpsAreFollowed)
{
	const CrowdConfig Config = Sim::ServerConfig();
	Sim Game(14, Config, 2);
	Game.SetCount(300);
	Game.Play(5);
	Game.RealCost[0] = 6; // a new kind of enemy, or another program that takes the processor
	double Over = 0;
	int Frames = 0;
	for (int F = 0; F < 600; ++F)
	{
		Game.Step();
		const double Ms = Game.Manager.Report(0).MeasuredMs / Config.Channels[0].BudgetMs;
		Over += std::max(0.0, Ms - 1);
		Frames += Ms > 1.2;
	}
	Game.RealCost[0] = 1;
	int Back = -1;
	for (int F = 0; F < 1200 && Back < 0; ++F)
	{
		Game.Step();
		Back = std::fabs(Game.Manager.Report(0).CostRatio - 1) < 0.25f ? F : -1;
	}
	std::printf("  costs jump to 6 times: %d frames over the budget by more than 20 %%, %.1f budgets too much in total; cheaper again: noticed after %.1f s\n",
		Frames, Over, Back / 60.0);
	EXPECT(Over < 6);
	EXPECT(Back >= 0 && Back < 120);
}

TEST(TooSmallABudgetCausesNoWaves)
{
	CrowdConfig Config = Sim::ServerConfig();
	Config.Channels[0].BudgetMs = 0.1f;
	Sim Game(15, Config, 4);
	Game.SetCount(300);
	Game.Play(5);
	double Sum = 0, Most = 0;
	for (int F = 0; F < 1200; ++F)
	{
		Game.Step();
		const double Ms = Game.Manager.Report(0).MeasuredMs;
		Sum += Ms / 1200;
		Most = std::max(Most, Ms);
	}
	std::printf("  the least possible costs %.2f ms per frame, the busiest frame %.2f ms\n", Sum, Most);
	EXPECT(Most < 2 * Sum);
}

TEST(RequestsDoNotBreakTheBudget)
{
	const CrowdConfig Config = Sim::ServerConfig();
	Sim Game(16, Config, 2);
	Game.SetCount(300);
	Game.Play(5);
	int Over = 0;
	for (int F = 0; F < 600; ++F)
	{
		for (const Sim::Body& Each : Game.Crowd)
		{
			Game.Manager.RequestUpdate(Each.Id, 0); // everybody, all the time
		}
		Game.Step();
		Over += Game.Manager.Report(0).MeasuredMs > 1.3 * Config.Channels[0].BudgetMs;
		EXPECT(Game.Manager.Report(0).LongestWait < 0.75);
	}
	EXPECT(Over <= 6);
}

TEST(AnimationIsPaidFromTheFrameTime)
{
	CrowdConfig Config = Sim::ClientConfig();
	Config.TargetMs = 10;
	Sim Game(3, Config, 1);
	Game.BaseMs = 4;
	Game.RealCost[0] = 2.5;
	Game.SetCount(300);
	Game.Play(20);
	std::vector<double> Used;
	for (int F = 0; F < 1200; ++F)
	{
		Game.Step();
		Used.push_back(Game.SharedMs / Config.Channels[0].BudgetMs);
	}
	const double Middle = Percentile(Used, 0.5), High = Percentile(Used, 0.99);
	std::printf("  budget 3 ms, everyone at full rate %.1f ms; used: median %.0f %%, 99th percentile %.0f %%; cost learned as %.2f times the guess, really 2.50\n",
		300 * 0.035 * 2.5, 100 * Middle, 100 * High, Game.Manager.Report(0).CostRatio);
	EXPECT(Middle > 0.7 && Middle < 1.1);
	EXPECT(High < 1.35);
}

TEST(SpikesAreAnsweredAtOnceAndWithoutOscillation)
{
	CrowdConfig Config = Sim::ClientConfig();
	Config.TargetMs = 10;
	Sim Game(4, Config, 1);
	Game.SetCount(300);
	Game.BaseMs = 6;
	Game.Play(10);
	EXPECT(Game.Manager.BudgetShare() > 0.95f);

	Game.BaseMs = 8.3; // something else needs more, and keeps needing it
	int Over = 0;
	double Least = 1, Most = 0;
	for (int F = 0; F < 1200; ++F)
	{
		Game.Step();
		Over += Game.TotalMs > Config.TargetMs * 1.05;
		if (F > 600)
		{
			Least = std::min<double>(Least, Game.Manager.BudgetShare());
			Most = std::max<double>(Most, Game.Manager.BudgetShare());
		}
	}
	std::printf("  2.3 ms more elsewhere: %d of 1200 frames over the target, then the budgets stay between %.0f %% and %.0f %%\n",
		Over, 100 * Least, 100 * Most);
	EXPECT(Over <= 12);
	EXPECT(Most - Least < 0.2);

	Game.BaseMs = 6;
	float Before = Game.Manager.BudgetShare();
	int Recovery = -1, Drops = 0;
	for (int F = 0; F < 900; ++F)
	{
		Game.Step();
		const float Now = Game.Manager.BudgetShare();
		Drops += Now < Before - 0.05f;
		Before = Now;
		Recovery = Recovery < 0 && Now > 0.95f ? F : Recovery;
	}
	EXPECT_EQ(Drops, 0);
	EXPECT(Recovery > 60);

	Game.BaseMs = 60; // one hitch, such as a level loading
	Game.Step();
	Game.BaseMs = 6;
	Game.Step();
	EXPECT(Game.Manager.BudgetShare() < 0.3f);
	int Hitch = -1;
	for (int F = 0; F < 600 && Hitch < 0; ++F)
	{
		Game.Step();
		Hitch = Game.Manager.BudgetShare() > 0.9f ? F : -1;
	}
	std::printf("  budgets back after %.1f s when the load ends, %.1f s after a single hitch\n", Recovery / 60.0, Hitch / 60.0);
	EXPECT(Hitch >= 0 && Hitch < 180);
}

TEST(NobodyStarves)
{
	CrowdConfig Config = Sim::ServerConfig();
	Config.Channels[0].BudgetMs = 0.3f; // far too little for this crowd
	Sim Game(5, Config, 4);
	Game.Frame = 1 / 30.0;
	Game.SetCount(300);
	double Longest[2] = {};
	for (int F = 0; F < 30 * 180; ++F)
	{
		Game.Frame = Game.R.Chance(0.02) ? Game.R.Range(0.02, 0.06) : Game.Frame;
		Game.Step();
		for (int C = 0; C < 2; ++C)
		{
			Longest[C] = std::max(Longest[C], Game.Manager.Report(C).LongestWait);
		}
	}
	std::printf("  300 characters for 3 minutes: longest wait %.2f s in AI (slowest level 0.5 s), %.2f s in movement (0.1 s)\n",
		Longest[0], Longest[1]);
	EXPECT(Longest[0] < 1.25 * 0.5 + 0.12);
	EXPECT(Longest[1] < 1.25 * 0.1 + 0.12);
}

TEST(LevelsDoNotFlicker)
{
	// Nothing moves, only the measured times are noisy.
	Sim Still(6, Sim::ServerConfig(), 4);
	Still.SetCount(300);
	for (Sim::Body& Each : Still.Crowd)
	{
		Each.Speed = 0;
	}
	Still.Frame = 1e-9; // players do not move either
	Still.Step();
	const std::vector<Viewer> Where = Still.Players;
	FlickerWatch Quiet;
	for (int F = 0; F < 30 * 70; ++F)
	{
		Still.Manager.SetViewers(Where);
		Still.Manager.Tick(1 / 30.0);
		for (int C = 0; C < 2; ++C)
		{
			for (const Run& Each : Still.Manager.Runs(C))
			{
				if (Still.Manager.MayRun(C, Each))
				{
					Still.Manager.Ran(C, Each, Still.Cost(C, Each.Level));
				}
			}
		}
		Still.Time = F / 30.0;
		if (F > 300)
		{
			Quiet.Look(Still, 0, 0.9);
		}
	}

	// Everything jumps about, as an attacker of the algorithm would do it.
	CrowdConfig Config = Sim::ServerConfig();
	Config.Channels[2].BudgetMs = 0.3f;
	Sim Wild(7, Config, 4);
	Wild.Frame = 1 / 30.0;
	Wild.Noise = 1;
	Wild.SetCount(150);
	FlickerWatch Rough[3];
	for (int F = 0; F < 30 * 60; ++F)
	{
		for (Sim::Body& Each : Wild.Crowd)
		{
			if (Wild.R.Chance(0.3))
			{
				Each.Input.Position = {Wild.R.Range(-6000, 6000), Wild.R.Range(-6000, 6000), 90};
			}
			Each.Input.Critical = Wild.R.Chance(0.02);
			Each.Input.Importance = static_cast<float>(Wild.R.Scale(0.1, 10));
		}
		Wild.RealCost[0] = Wild.R.Scale(0.2, 5);
		Wild.Step();
		for (int C = 0; C < 3; ++C)
		{
			Rough[C].Look(Wild, C, 0.9 * std::min(Config.Channels[C].DwellSeconds, Config.RequiredHoldSeconds));
		}
	}
	std::printf("  per character and minute: %.2f level changes when nothing moves; in chaos %.0f changes, %.0f times down and up again\n",
		Quiet.Changes / 300.0, Rough[0].Changes / 150.0, Rough[0].Returns / 150.0);
	EXPECT(Quiet.Changes / 300.0 < 0.5);
	for (const FlickerWatch& Each : Rough)
	{
		EXPECT(Each.Returns > 1000);
		EXPECT_EQ(Each.TooMany, 0);
	}
}

TEST(RequiredLevelsHoldWhateverTheBudget)
{
	for (const Standard Any : {Standard::Animation, Standard::Ai, Standard::Movement, Standard::Network, Standard::Cosmetic})
	{
		EXPECT_EQ(DefaultChannel(Any).CombatLevel, 0); // fighting characters are as good as without a budget
	}
	CrowdConfig Config = Sim::ServerConfig();
	for (int C = 0; C < Config.ChannelCount; ++C)
	{
		Config.Channels[C].BudgetMs = 0;
	}
	Sim Game(8, Config, 4);
	Game.Frame = 1 / 30.0;
	Game.SetCount(200);
	int InReach = 0, Broken = 0;
	for (int F = 0; F < 1200; ++F)
	{
		for (Sim::Body& Each : Game.Crowd)
		{
			Each.Input.Critical = Game.R.Chance(0.01);
			Each.Input.BestLevelChannels = Game.R.Chance(0.01) ? 2 : 0;
			Game.Manager.SetOverride(Each.Id, 0, Game.R.Chance(0.5) ? 3 : -1); // not even an override may break it
		}
		Game.Step();
		for (const Sim::Body& Each : Game.Crowd)
		{
			bool bMelee = false;
			for (const Viewer& P : Game.Players)
			{
				bMelee |= std::hypot(P.Body.X - Each.Input.Position.X, P.Body.Y - Each.Input.Position.Y) < 0.99 * Config.Significance.MeleeRange;
			}
			if (bMelee || Each.Input.Critical)
			{
				++InReach;
				Broken += Game.Manager.LevelOf(Each.Id, 0) > Config.Channels[0].CombatLevel || Game.Manager.LevelOf(Each.Id, 1) > 0 || Game.Manager.LevelOf(Each.Id, 2) > 0;
			}
			Broken += Each.Input.BestLevelChannels != 0 && Game.Manager.LevelOf(Each.Id, 1) != 0;
		}
	}
	EXPECT(InReach > 1000);
	EXPECT_EQ(Broken, 0);
}

TEST(AServerServesEveryPlayer)
{
	CrowdManager Manager(Sim::ServerConfig());
	std::vector<Viewer> Players(12);
	std::vector<CharacterId> Close, Away;
	for (std::size_t P = 0; P < Players.size(); ++P)
	{
		Players[P].Id = static_cast<std::uint32_t>(P);
		Players[P].Local = false;
		Players[P].Eye = Players[P].Body = {0, static_cast<double>(P) * 20000, 90};
		CharacterInput Each;
		Each.Position = {700, Players[P].Body.Y, 90};
		Close.push_back(Manager.Add(Each));
		for (int I = 0; I < 20; ++I)
		{
			Each.Position = {-4000, Players[P].Body.Y, 90};
			Away.push_back(Manager.Add(Each));
		}
	}
	for (int F = 0; F < 60; ++F)
	{
		std::rotate(Players.begin(), Players.begin() + 1, Players.end()); // the order says nothing
		Manager.SetViewers(Players);
		Manager.Tick(1 / 30.0);
	}
	int Worse = 0;
	for (const CharacterId Each : Away)
	{
		Worse += Manager.LevelOf(Each, 1) > 0;
	}
	for (const CharacterId Each : Close)
	{
		EXPECT_EQ(Manager.LevelOf(Each, 1), 0);
		EXPECT(Manager.SignificanceOf(Each).LocalVisual == 0);
	}
	EXPECT(Worse > 200);
}

TEST(EqualInputsGiveEqualResults)
{
	const auto Play = [] {
		Sim Game(9, Sim::ServerConfig(), 3);
		Game.SetCount(120);
		std::uint64_t Hash = 1;
		for (int F = 0; F < 600; ++F)
		{
			Game.Step();
			for (int C = 0; C < 3; ++C)
			{
				for (const Run& Each : Game.Manager.Runs(C))
				{
					Hash = Hash * 1099511628211ull + Each.Who.Slot * 8u + Each.Level;
				}
			}
		}
		return Hash;
	};
	EXPECT_EQ(Play(), Play());
}

TEST(BetterThanTheSameRateForEveryone)
{
	CrowdConfig Config = Sim::ClientConfig();
	Sim Game(10, Config, 1);
	Game.SetCount(300);
	Game.Play(5);
	const ChannelConfig& C = Config.Channels[0];
	double Managed = 0, Same = 0, Most = 0;
	for (int F = 0; F < 600; ++F)
	{
		Game.Step();
		for (const Sim::Body& Each : Game.Crowd)
		{
			const double Value = Game.Manager.SignificanceOf(Each.Id).LocalVisual;
			Managed += Value * C.Levels[Game.Manager.LevelOf(Each.Id, 0)].Quality;
			Same += Value * C.Levels[3].Quality; // the best level that all 300 can have within the budget
			Most += Value;
		}
	}
	std::printf("  quality where players look: %.0f %% of full, %.0f %% with one rate for everyone\n", 100 * Managed / Most, 100 * Same / Most);
	EXPECT(Managed > 1.4 * Same);
}

TEST(SurvivesBadInput)
{
	CrowdConfig Broken = Sim::ServerConfig();
	Random R(11);
	const auto Odd = [&R](double Usual) {
		const double Values[] = {std::nan(""), HUGE_VAL, -HUGE_VAL, -1, 0, 1e30, -1e30, 1e-30, Usual};
		return Values[R.Int(9)];
	};
	const auto Oddly = [&Odd](double Usual) { return static_cast<float>(Odd(Usual)); };
	for (int Round = 0; Round < 60; ++Round)
	{
		Broken.ChannelCount = R.Int(12) - 1;
		for (ChannelConfig& C : Broken.Channels)
		{
			C.LevelCount = R.Int(10) - 1;
			C.Kind = static_cast<Work>(R.Int(3));
			C.BudgetMs = Oddly(1);
			C.UpdateMs = Oddly(0.01);
			C.VisualShare = Oddly(0.5);
			C.CombatLevel = R.Int(10) - 2;
			C.DwellSeconds = Oddly(1);
			C.ChangesPerFrame = R.Int(5) - 1;
			for (Level& L : C.Levels)
			{
				L = {Oddly(0.1), Oddly(0.5), Oddly(1), Oddly(0)};
			}
		}
		Broken.Significance = {Oddly(300), Oddly(1500), Oddly(0.1), Oddly(0.1), Oddly(1), Oddly(0.25)};
		Broken.TargetMs = Oddly(10);
		Broken.MinBudgetShare = Oddly(0.2);
		Broken.RequiredHoldSeconds = Oddly(1);
		Broken.HitchSeconds = Oddly(0.1);
		Broken.Seed = static_cast<std::uint32_t>(R.Next());
		CrowdManager Manager(Broken);
		std::vector<CharacterId> Handles{{}, {5, 1}};
		for (int F = 0; F < 120; ++F)
		{
			CharacterInput Input;
			Input.Position = {R.Chance(0.1) ? Odd(100) : R.Range(-500, 500), 0, 0};
			Input.Velocity = {Odd(100), 0, Odd(0)};
			Input.Radius = Oddly(90);
			Input.Importance = Oddly(1);
			Input.CostWeight = Oddly(1);
			Input.Channels = static_cast<std::uint8_t>(R.Next());
			Input.BestLevelChannels = static_cast<std::uint8_t>(R.Next() & R.Next() & R.Next());
			Handles.push_back(Manager.Add(Input));
			const CharacterId Any = Handles[static_cast<std::size_t>(R.Int(static_cast<int>(Handles.size())))]; // often stale
			Manager.Update(Any, Input);
			Manager.SetOverride(Any, R.Int(12) - 2, R.Int(300) - 100);
			Manager.RequestUpdate(Any, R.Int(12) - 2);
			std::vector<Viewer> Viewers(static_cast<std::size_t>(R.Int(20)));
			for (Viewer& Each : Viewers)
			{
				Each.Id = static_cast<std::uint32_t>(R.Int(15)); // with duplicates
				Each.Eye.X = Odd(0);
				Each.Forward = {Odd(1), Odd(0), 0};
				Each.TanHalfFov = Odd(1);
				Each.Body.Y = Odd(100);
				Each.Velocity.Z = Odd(0);
			}
			Manager.SetViewers(Viewers);
			Manager.Tick(R.Chance(0.5) ? Odd(0.02) : 0.02);
			for (int C = -1; C <= MaxChannels; ++C)
			{
				for (const Run& Each : Manager.Runs(C))
				{
					if (Manager.MayRun(C, Each))
					{
						// Updates may remove and add characters, also the one that runs.
						if (R.Chance(0.05))
						{
							Manager.Remove(R.Chance(0.5) ? Each.Who : Any);
							Manager.Add({});
						}
						EXPECT(Manager.Decide(Each.Who, C).Seconds >= 0);
						Manager.Ran(C, Each, Odd(0.01));
					}
				}
				const ChannelReport Report = Manager.Report(C);
				EXPECT(std::isfinite(Report.PlannedMs) && std::isfinite(Report.AllowedMs) && std::isfinite(Report.CostRatio));
			}
			SightTest Tests[7];
			for (int T = Manager.PickSightTests(Tests) - 1; T >= 0; --T)
			{
				Manager.SetOccluded(Tests[T], R.Chance(0.5));
			}
			Manager.EndFrame(Odd(5));
			for (const CharacterId Each : Handles)
			{
				const Significance S = Manager.SignificanceOf(Each);
				EXPECT(S.Visual >= 0 && S.Visual <= 1 && S.Gameplay >= 0 && S.Gameplay <= 1);
			}
			EXPECT(Manager.BudgetShare() >= 0 && Manager.BudgetShare() <= 1);
		}
	}
}

TEST(OldHandlesStayInvalid)
{
	CrowdManager Manager(Sim::ServerConfig());
	const CharacterId First = Manager.Add({});
	EXPECT(Manager.Remove(First));
	EXPECT(!Manager.Remove(First));
	const CharacterId Second = Manager.Add({});
	EXPECT_EQ(Second.Slot, First.Slot);
	EXPECT(!Manager.IsValid(First) && Manager.IsValid(Second));
	EXPECT(!Manager.SetOverride(First, 0, 1) && !Manager.RequestUpdate(First, 0) && !Manager.Update(First, {}));
	EXPECT_EQ(Manager.Num(), 1);
}

TEST(OverridesAndRequestsAreFollowed)
{
	Sim Game(12, Sim::ServerConfig(), 1);
	Game.Players[0].Body = Game.Players[0].Eye = {50000, 50000, 90}; // nobody is close
	Game.SetCount(20);
	for (Sim::Body& Each : Game.Crowd)
	{
		Each.Speed = 0;
	}
	const CharacterId Who = Game.Crowd[3].Id;
	EXPECT(Game.Manager.SetOverride(Who, 0, 3));
	EXPECT(!Game.Manager.SetOverride(Who, 0, 4));
	EXPECT(!Game.Manager.SetOverride(Who, 3, 0));
	Game.Play(1);
	EXPECT_EQ(Game.Manager.LevelOf(Who, 0), 3);
	int Updates = 0;
	for (int F = 0; F < 20; ++F)
	{
		EXPECT(Game.Manager.RequestUpdate(Who, 0));
		Game.Step();
		Updates += Game.Manager.Decide(Who, 0).Update;
	}
	EXPECT_EQ(Updates, 20);
	EXPECT(Game.Manager.SetOverride(Who, 0, -1));
	Game.Play(2);
	EXPECT_EQ(Game.Manager.LevelOf(Who, 0), 0); // 20 characters fit at full rate
}

TEST(ManagingAThousandCharactersIsCheap)
{
	CrowdConfig Config = Sim::ServerConfig();
	Config.ChannelCount = StandardChannels; // more than any real machine needs at the same time
	for (int C = 0; C < StandardChannels; ++C)
	{
		Config.Channels[C] = DefaultChannel(static_cast<Standard>(C));
	}
	double Ms[2] = {};
	const int Counts[] = {250, 1000};
	for (int I = 0; I < 2; ++I)
	{
		Sim Game(13, Config, 4);
		Game.SetCount(Counts[I]);
		Game.Play(1);
		std::vector<double> Times;
		for (int F = 0; F < 200; ++F)
		{
			Game.Move();
			for (Sim::Body& Each : Game.Crowd)
			{
				Game.Manager.Update(Each.Id, Each.Input);
			}
			Game.Manager.SetViewers(Game.Players);
			const double Start = Seconds();
			Game.Manager.Tick(Game.Frame);
			Times.push_back(1000 * (Seconds() - Start));
			for (int C = 0; C < StandardChannels; ++C)
			{
				for (const Run& Each : Game.Manager.Runs(C))
				{
					Game.Manager.Ran(C, Each, Game.Cost(C, Each.Level));
				}
			}
		}
		Ms[I] = Percentile(Times, 0.2); // other programs only make it slower
	}
	std::printf("  one Tick with 4 players and 5 channels: %.3f ms for 250 characters, %.3f ms for 1000\n", Ms[0], Ms[1]);
	EXPECT(Ms[1] < 8 * Ms[0]); // grows about in step with the number of characters
}
