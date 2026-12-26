#include "coretest.h"

#include "Arena.h"

#include <atomic>
#include <chrono>
#include <thread>

using namespace arena;

namespace
{
struct Score
{
	double Share = 0.0; // of the battles won; a draw is half a win
	double Error = 0.0; // its standard error
};

/**
 * Ours against theirs on maps that look the same from both ends; every map is played from both ends. The numbers in the
 * AI were chosen on other maps than these.
 */
Score Play(Side Ours, Side Theirs, int Maps, int Size = 5)
{
	SkirmishSettings Settings;
	Settings.Sizes[0] = Settings.Sizes[1] = Size;
	std::vector<double> Results(static_cast<std::size_t>(Maps * 2));
	std::atomic<int> Next{0};
	const auto Work = [&]
	{
		for (int I = Next++; I < Maps; I = Next++)
		{
			Arena Ground = Arena::Generate(9000 + std::uint64_t(I));
			Results[std::size_t(I * 2)] = Skirmish(Ground, Ours, Theirs, 500 + std::uint64_t(I * 2), Settings).Run();
			Results[std::size_t(I * 2 + 1)] = 1.0 - Skirmish(Ground, Theirs, Ours, 501 + std::uint64_t(I * 2), Settings).Run();
		}
	};
	std::thread Second(Work);
	std::thread Third(Work);
	Work();
	Second.join();
	Third.join();
	Score Sum;
	for (const double Each : Results) { Sum.Share += Each / double(Results.size()); }
	double Spread = 0.0;
	for (const double Each : Results) { Spread += (Each - Sum.Share) * (Each - Sum.Share); }
	Sum.Error = std::max(1.0e-3, std::sqrt(Spread) / double(Results.size()));
	return Sum;
}

/** Whether a lead this large would come about by chance less than once in a hundred times. */
void ExpectLead(const char* Text, double Lead, double Error)
{
	std::printf("%s, %.1f standard errors\n", Text, Lead / Error);
	if (!Sanitized)
	{
		EXPECT(Lead > 2.33 * Error);
	}
}
}

TEST(SquadsBeatAggressiveEnemiesWithTheSameSensesAndGuns)
{
	const Score Won = Play(Side::Squad, Side::Chargers, Sanitized ? 1 : 60);
	std::printf("squad against chargers: won %.0f%%", 100.0 * Won.Share);
	ExpectLead("", Won.Share - 0.5, Won.Error);
}

TEST(SquadsBeatTheSameAgentsWithoutCoordination)
{
	// Luck decides many battles between equals, so it takes many of them; with three on each side they are quick.
	const Score Won = Play(Side::Squad, Side::Loners, Sanitized ? 2 : 160, 3);
	std::printf("squad against loners: won %.0f%%", 100.0 * Won.Share);
	ExpectLead("", Won.Share - 0.5, Won.Error);
}

TEST(CoordinationIsWhatStopsEnemiesWhoKnowWhereEverybodyIs)
{
	const Score Squads = Play(Side::Squad, Side::Rushers, Sanitized ? 1 : 40);
	const Score Loners = Play(Side::Loners, Side::Rushers, Sanitized ? 1 : 40);
	std::printf("against all-knowing rushers: squads won %.0f%%, loners %.0f%%", 100.0 * Squads.Share, 100.0 * Loners.Share);
	ExpectLead("", Squads.Share - Loners.Share, std::hypot(Squads.Error, Loners.Error));
}

TEST(TheSameBattleTwiceIsTheSameBattle)
{
	Arena Ground = Arena::Generate(3);
	Skirmish A(Ground, Side::Squad, Side::Loners, 8);
	Skirmish B(Ground, Side::Squad, Side::Loners, 8);
	for (int I = 0; I < 300; ++I) { A.Step(); B.Step(); }
	for (int T = 0; T < 2; ++T)
	{
		for (std::size_t I = 0; I < A.Teams[T].size(); ++I)
		{
			EXPECT(A.Teams[T][I].Position == B.Teams[T][I].Position);
			EXPECT_EQ(A.Teams[T][I].Health, B.Teams[T][I].Health);
			EXPECT_EQ(A.Teams[T][I].Ammo, B.Teams[T][I].Ammo);
		}
	}
	EXPECT(A.Hits[0] + A.Hits[1] > 0);
}

TEST(AgentsDoNotDitherAndDoNotCrowdOnePlace)
{
	double Minutes = 0.0;
	int Changes = 0;
	int Reversals = 0; // back to the previous goal within two seconds
	int Shared = 0;
	int Checked = 0;
	for (std::uint64_t Seed = 0; Seed < (Sanitized ? 2 : 12); ++Seed)
	{
		Arena Ground = Arena::Generate(700 + Seed);
		Skirmish Fight(Ground, Side::Squad, Side::Squad, Seed);
		struct Memory { int Goal = -1; int Before = -1; double Since = 0.0; };
		std::array<std::array<Memory, 5>, 2> Last;
		while (!Fight.IsOver())
		{
			Fight.Step();
			for (std::size_t T = 0; T < 2; ++T)
			{
				std::vector<Vec3> Goals;
				for (std::size_t I = 0; I < 5; ++I)
				{
					const Fighter& Each = Fight.Teams[T][I];
					if (!Each.IsAlive()) { continue; }
					const Order& Now = *Fight.Brains[T]->GetOrder(Each.Brain);
					Memory& Then = Last[T][I];
					Minutes += Fight.Settings.Tick / 60.0;
					if (Now.Goal >= 0 && Now.Goal != Then.Goal)
					{
						++Changes;
						Reversals += Now.Goal == Then.Before && Fight.Time - Then.Since < 2.0;
						Then = {Now.Goal, Then.Goal, Fight.Time};
					}
					const Archetype& Kind = *Fight.Brains[T]->KindOf(Each.Brain);
					if (Now.Action >= 0 && Now.bMove && Kind.Rules.Actions[std::size_t(Now.Action)].Where == Spot::Cover) { Goals.push_back(Now.FinalDestination); }
				}
				for (std::size_t I = 0; I < Goals.size(); ++I)
				{
					for (std::size_t J = 0; J < I; ++J, ++Checked) { Shared += Distance(Goals[I], Goals[J]) < 0.5 * Cell; }
				}
			}
		}
	}
	std::printf("%.1f goal changes per agent and minute, %.2f of them back within two seconds\n", Changes / Minutes, double(Reversals) / std::max(1, Changes));
	EXPECT(Changes / Minutes < 20.0); // one in three seconds in the middle of a fight
	EXPECT(Reversals < 0.15 * Changes);
	EXPECT(Checked > (Sanitized ? 10 : 300));
	EXPECT_EQ(Shared, 0);
}

TEST(FiftyAgentsFitIntoAFrame)
{
	Arena Ground = Arena::Generate(1, 80, 80);
	BattleSettings Options;
	Battle Side(Options);
	Side.Map() = Ground.Read();
	Random Dice(4);
	const int Kind = Side.AddArchetype(Archetype::Soldier());
	std::vector<std::pair<AgentId, AgentInput>> Agents;
	while (Agents.size() < 50)
	{
		const int X = Dice.Below(80), Y = Dice.Below(80);
		if (Ground.IsFree(X, Y))
		{
			AgentInput Input;
			Input.Position = Arena::At(X, Y);
			Agents.push_back({Side.AddAgent(Kind, int(Agents.size() / 5), Input), Input});
		}
	}
	std::vector<Vec3> Players{Arena::At(40, 40), Arena::At(42, 40), Arena::At(40, 44), Arena::At(20, 60)};
	double Total = 0.0;
	double Worst = 0.0;
	int MostTraces = 0;
	int Busy = 0;
	const int Steps = Sanitized ? 120 : 900;
	for (int Step = 0; Step < Steps; ++Step)
	{
		for (std::size_t I = 0; I < Players.size(); ++I)
		{
			const Vec3 Next = Players[I] + Vec3{Dice.Range(-15.0, 15.0), Dice.Range(-15.0, 15.0), 0.0};
			Players[I] = Ground.IsFree(int(std::lround(Next.X / Cell)), int(std::lround(Next.Y / Cell))) ? Next : Players[I];
			Side.SetEnemy(EnemyId(I), {Players[I], {}, 180.0});
			if (Step % 30 == int(I)) { Side.ReportNoise(EnemyId(I), Players[I], 4000.0); }
		}
		for (auto& [Id, Input] : Agents)
		{
			const Order& Now = *Side.GetOrder(Id);
			const Vec3 Left = Now.bMove ? Now.Destination - Input.Position : Vec3{};
			Input.Position = Input.Position + Left * std::min(1.0, 15.0 / std::max(1.0, Length(Left)));
			const Vec3 Look = FlatDirection(Now.LookAt - Input.Position);
			Input.Facing = Look == Vec3{} ? Input.Facing : Look;
			Side.SetAgent(Id, Input);
			Busy += Now.bActive;
		}
		const auto Start = std::chrono::steady_clock::now();
		Side.Step(Step / 30.0, Ground);
		const double Took = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - Start).count();
		Total += Took;
		Worst = std::max(Worst, Took);
		MostTraces = std::max(MostTraces, Side.TracesUsed());
	}
	std::printf("50 agents, 4 enemies, %d nodes: %.0f us per step, %.1f us per agent, worst step %.0f us, at most %d traces\n",
		Side.Map().All().Num(), Total / Steps, Total / Steps / 50.0, Worst, MostTraces);
	EXPECT(Busy > 25 * Steps);
	// Searches finish the place they are looking at, which takes a few traces more.
	EXPECT(MostTraces <= Options.SightTraces + Options.MapTraces + 40);
	EXPECT(Total / Steps < (Sanitized ? 60000.0 : 4000.0));
}
