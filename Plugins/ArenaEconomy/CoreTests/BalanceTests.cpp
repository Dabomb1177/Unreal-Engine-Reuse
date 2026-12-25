#include "Core/Balance.h"
#include "Arena.h"

#include <algorithm>
#include <cmath>

using namespace arena;

namespace
{
BalanceReport Report(const Definition& D, const BalanceSettings& Settings = {})
{
	BalanceReport Result;
	std::vector<std::string> Problems;
	EXPECT(Simulate(D, Settings, Result, Problems));
	EXPECT(Problems.empty());
	return Result;
}

bool Finds(const BalanceReport& R, std::string_view Text)
{
	return std::any_of(R.Findings.begin(), R.Findings.end(), [Text](const std::string& F) { return F.find(Text) != std::string::npos; });
}

const BalanceReport::OfferLine& Line(const BalanceReport& R, std::string_view Id)
{
	return *std::find_if(R.Offers.begin(), R.Offers.end(), [Id](const BalanceReport::OfferLine& L) { return L.Id == Id; });
}
}

TEST(TheReportMatchesWhatCanBeCalculated)
{
	// One player, ten enemies a round, 100 points for each: everything is known in advance.
	Definition D;
	D.Settings.StartingPoints = 0;
	Item(D, "sword").Power = 10;
	Offer(D, "sword", "2500", {Give("sword")});
	Door(D, "gate", "start", "end", "1500");
	Item(D, "axe").Power = 20;
	Offer(D, "axe", "1000 * round", {Give("axe")}, {"end"});
	Offer(D, "dream", "5000 * round", {Give("dream")});
	Earning(D, "kill", "100", Trigger::Kill);
	BalanceSettings Settings;
	Settings.Rounds = 10;
	Settings.Runs = 2;
	Settings.EnemiesPerRound = "10";
	const BalanceReport R = Report(D, Settings);
	EXPECT(std::all_of(R.Income.begin(), R.Income.end(), [](double Value) { return Value == 1000; }));
	EXPECT_EQ(Line(R, "sword").AffordableRound, 3);
	EXPECT_EQ(Line(R, "gate").AffordableRound, 2);
	EXPECT_EQ(Line(R, "axe").AffordableRound, 0); // it always costs 1500 more than was earned
	EXPECT_EQ(Line(R, "axe").RouteCost, 2500);
	EXPECT_EQ(Line(R, "axe").Power, 20);
	EXPECT(Finds(R, "'axe' is not affordable within 10 rounds"));
	EXPECT(Finds(R, "'dream' is not affordable"));
	EXPECT_NEAR(R.PriceLevel.back(), (2500 + 1500 + 10'000 + 50'000) / (2500 + 1500 + 1000 + 5000.0), 1e-9);
}

TEST(PlantedBalanceMistakesAreFound)
{
	Definition D = Classic();
	Item(D, "stick", "weapon").Power = 2;
	Offer(D, "wall_stick", "900", {Give("stick")}, {"yard"});
	Door(D, "door_nowhere", "island", "beach", "100");
	const BalanceReport Weak = Report(D);
	EXPECT_EQ(Line(Weak, "wall_stick").WorseThan, "wall_carbine");
	EXPECT(Finds(Weak, "'wall_stick' is never the better buy"));
	EXPECT(Finds(Weak, "'door_nowhere' cannot be reached"));

	// Something so good that saving for it beats everything else.
	Definition Strong;
	Strong.Settings.StartingPoints = 1000;
	Item(Strong, "super").Power = 1000;
	Offer(Strong, "super", "1000", {Give("super")});
	for (int N = 0; N < 20; ++N)
	{
		Item(Strong, "toy" + std::to_string(N)).Power = 0.1;
		Offer(Strong, "toy" + std::to_string(N), "500", {Give("toy" + std::to_string(N))});
	}
	Earning(Strong, "kill", "10", Trigger::Kill);
	BalanceSettings Two;
	Two.Strategies = {{"cheapest first", Habit::Cheapest, {}}, {"strongest first", Habit::Strongest, {}}};
	const BalanceReport One = Report(Strong, Two);
	EXPECT_EQ(One.Dominant, 1);
	EXPECT(Finds(One, "'strongest first' is the best way to spend in every round"));

	// Twice the enemies every round, and prices that never change.
	BalanceSettings Many;
	Many.Rounds = 12;
	Many.EnemiesPerRound = "min(2000, 4 * pow(2, round - 1))";
	const BalanceReport Rich = Report(Classic(), Many);
	EXPECT(Finds(Rich, "so prices stop mattering"));
	EXPECT(Finds(Rich, "nothing to spend it on"));
}

TEST(TheExampleArenaHasASensibleReport)
{
	const auto Began = std::chrono::steady_clock::now();
	BalanceSettings Settings;
	Settings.Rounds = Heavy == 10 ? 30 : 12;
	Settings.Runs = Heavy == 10 ? 5 : 2;
	Settings.Players = {PlayerModel{}, {"strong", 1.5, 4, 0.5, 0.4, 5}, {"weak", 0.5, 8, 0.05, 0.2, 15}, PlayerModel{}};
	Settings.Strategies.push_back({"perks first", Habit::InOrder, {"perk_health", "wall_smg", "perk_reload"}});
	const BalanceReport R = Report(Classic(), Settings);
	const double Time = Milliseconds(Began);
	for (const BalanceReport::OfferLine& L : R.Offers)
	{
		EXPECT(L.Reachable == Verdict::Yes && L.AffordableRound > 0);
	}
	EXPECT(Line(R, "door_lobby").AffordableRound <= Line(R, "door_lab").AffordableRound);
	EXPECT_EQ(Line(R, "perk_health").RouteCost, 750 + 1000 + 1250 + 2500);
	EXPECT_EQ(Line(R, "wall_shotgun").WorseThan, "wall_smg"); // cheaper with its door, and stronger
	EXPECT_EQ(Line(R, "perk_revive").WorseThan, "");
	for (const BalanceReport::Played& P : R.Strategies)
	{
		EXPECT(P.Power.back() > P.Power.front());
		EXPECT(std::all_of(P.Unspent.begin(), P.Unspent.end(), [](double Value) { return Value >= 0; }));
	}
	EXPECT(R.Strategies[4].BoughtShare[std::size_t(std::find_if(R.Offers.begin(), R.Offers.end(), [](const auto& L) { return L.Id == "perk_health"; }) - R.Offers.begin())] == 1);
	const BalanceReport Again = Report(Classic(), Settings);
	EXPECT(ToText(R) == ToText(Again));
	std::printf("%d matches of %d rounds with 4 players: %.0f ms\n%s", int(Settings.Strategies.size() + 1) * Settings.Runs, Settings.Rounds, Time, ToText(R).c_str());
}

/** A search that gave up, or that only covers the simulated rounds, proves nothing. */
TEST(TheReportDoesNotCallTheUnknownImpossible)
{
	Definition D;
	Offer(D, "late", "10", {Give("late")}).Condition = "round >= 40";
	Offer(D, "never", "10", {Give("never")}).Condition = "owned(never)";
	// Any of 14 switches can be used up, and only one combination of them opens this.
	std::string Condition = "1";
	for (int N = 0; N < 14; ++N)
	{
		const std::string Id = "s" + std::to_string(N);
		D.Variables.push_back(Variable(Id));
		Offer(D, Id, "10", {Add(Id, 1)});
		Condition += " && " + Id + " == 7";
	}
	Offer(D, "puzzle", "10", {Give("puzzle")}).Condition = Condition;
	const BalanceReport R = Report(D);
	EXPECT(Finds(R, "'late' cannot be bought in 30 rounds"));
	EXPECT(Finds(R, "'never' cannot be reached"));
	EXPECT(Finds(R, "it is not known whether 'puzzle' can be reached"));
	EXPECT(!Finds(R, "'puzzle' cannot") && !Finds(R, "'late' cannot be reached"));
	EXPECT(ToText(R).find("puzzle	?") != std::string::npos);
}

TEST(BadBalanceSettingsAreRefused)
{
	const auto Refused = [](const BalanceSettings& Settings)
	{
		BalanceReport Ignored;
		std::vector<std::string> Problems;
		return !Simulate(Classic(), Settings, Ignored, Problems) && !Problems.empty();
	};
	BalanceSettings Settings;
	Settings.EnemiesPerRound = "6 +";
	EXPECT(Refused(Settings));
	Settings = {};
	Settings.Rounds = 0;
	EXPECT(Refused(Settings));
	Settings = {};
	Settings.Players.clear();
	EXPECT(Refused(Settings));
	Settings = {};
	Settings.SecondsPerRound = std::nan("");
	EXPECT(Refused(Settings));
	Settings = {};
	Settings.Strategies = {{"typo", Habit::InOrder, {"perk_helth"}}};
	EXPECT(Refused(Settings));
}
