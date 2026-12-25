// One bot in a hand-made situation: what it presses, and what it keeps in memory.
#include "coretest.h"

#include "Core/Session.h"

#include <algorithm>
#include <ctime>

using namespace reuse::playtestbots;

namespace
{
constexpr double StepSeconds = 0.1;

Observation Standing(const Vec3& Where)
{
	Observation Seen;
	Seen.Position = Where;
	Seen.bAlive = true;
	return Seen;
}

/** The buttons one bot holds, step by step, while nothing around it changes. */
std::vector<std::uint8_t> Pressed(Observation Seen, double Seconds)
{
	Session Run({});
	Run.AddBot(PlayerModel{});
	std::vector<std::uint8_t> Result;
	for (int Step = 0; Step * StepSeconds < Seconds; ++Step)
	{
		Run.BeginStep();
		Result.push_back(Run.Step(0, Seen).Input.Buttons);
		Run.EndStep();
	}
	return Result;
}

struct Presses { int Count = 0; double Longest = 0, Share = 0; };
Presses CountPresses(const std::vector<std::uint8_t>& Buttons, Button Which, std::size_t From = 0)
{
	Presses Result;
	double Held = 0;
	for (std::size_t I = From; I < Buttons.size(); ++I)
	{
		const bool bNow = Buttons[I] & Which;
		Result.Count += bNow && (I == From || !(Buttons[I - 1] & Which));
		Held = bNow ? Held + StepSeconds : 0;
		Result.Longest = std::max(Result.Longest, Held);
		Result.Share += bNow ? 1.0 / double(Buttons.size() - From) : 0;
	}
	return Result;
}
}

TEST(ThingsThatWantTheButtonHeldGetIt)
{
	// Some doors open on a press, others and every revive want the button held for some seconds.
	for (const InterestKind Kind : {InterestKind::Upgrade, InterestKind::Revive})
	{
		Observation Seen = Standing({50, 50, 0});
		const Interest Thing{7, Kind, {130, 50, 0}, 1, true};
		Seen.Interests = {&Thing, 1};
		const Presses Use = CountPresses(Pressed(Seen, 24), ButtonInteract);
		EXPECT(Use.Longest >= 5);
		EXPECT(Use.Count >= 3);
	}
}

TEST(TheTriggerIsPulledAgainAndAgain)
{
	// A weapon that fires once per pull would otherwise fire once per fight.
	Observation Seen = Standing({50, 50, 0});
	const Threat Enemy{3, {1200, 50, 0}, 100, true, true};
	Seen.Threats = {&Enemy, 1};
	ExplorationMap Map{MapConfig{}};
	BotBrain Brain(PlayerModel{}, 1);
	const int Cell = Map.Arrive(Seen.Position, -1, 0, 0);
	std::vector<std::uint8_t> Buttons;
	for (int Step = 0; Step < 120; ++Step) { Buttons.push_back(Brain.Think(Seen, {Map, Cell, Cell, Step * StepSeconds, StepSeconds, {}, {}, false}).Buttons); }
	const Presses Fire = CountPresses(Buttons, ButtonFire, 20);
	EXPECT(Fire.Count >= 10);
	EXPECT(Fire.Share > 0.7); // Automatic weapons lose little.
}

TEST(PlacesWithoutAWayAreForgottenAgain)
{
	// Forty things on the far side of a gorge. After hours, a decision must cost what it cost at first.
	std::vector<Interest> Far;
	for (std::uint32_t I = 0; I < 40; ++I) { Far.push_back({I, InterestKind::Upgrade, {1200.0 + 10 * I, 900, 0}, 1, true}); }
	Observation Seen = Standing({50, 50, 0});
	Seen.Interests = Far;
	ExplorationMap Map{MapConfig{}};
	BotBrain Brain(PlayerModel{}, 1);
	const int Cell = Map.Arrive(Seen.Position, -1, 0, 0);
	int Step = 0;
	const auto Cost = [&](double Seconds)
	{
		const std::clock_t Begin = std::clock();
		for (const int End = Step + int(Seconds / StepSeconds); Step < End; ++Step)
		{
			Brain.Think(Seen, {Map, Cell, Cell, Step * StepSeconds, StepSeconds, {}, {}, false});
		}
		return double(std::clock() - Begin);
	};
	const double First = Cost(300);
	Cost(3 * 3600);
	EXPECT(Cost(300) < 4 * First + 0.02 * CLOCKS_PER_SEC);
}

TEST(AFallIsReportedOnceWhereNobodyCanHelp)
{
	// On a client the bot cannot be put back by the plugin: it goes on falling until the game does something.
	Session Run({});
	Run.AddBot(PlayerModel{});
	Observation Seen = Standing({50, 50, 0});
	int Asked = 0;
	for (int Step = 0; Step < 400; ++Step)
	{
		if (Step > 20)
		{
			Seen.bGrounded = Seen.bFloorBelow = false;
			Seen.Position.Z -= 30;
		}
		Run.BeginStep();
		Asked += Run.Step(0, Seen).bRelocate;
		Run.EndStep();
	}
	REQUIRE(Run.Findings().size() == 1);
	EXPECT(Run.Findings()[0].Kind == Problem::FellOutOfWorld);
	EXPECT_EQ(Run.Findings()[0].Count, 1);
	EXPECT(Distance(Run.Findings()[0].Location, {50, 50, 0}) < 1);
	EXPECT(Asked >= 2); // It may work the next time.
	const std::vector<BlindSpot> Blind = Run.Record().BlindSpots;
	EXPECT(std::any_of(Blind.begin(), Blind.end(), [](const BlindSpot& Each) { return Each.Id == "cannot-put-back"; }));
}
