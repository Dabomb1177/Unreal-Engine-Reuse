#include "LivingWorldTestTools.h"

#include <array>
#include <map>
#include <set>

using namespace reuse::livingworld;

// Many worlds left alone. The rates here are the ones the README states.

TEST(HundredsOfWorldsStayConservedAliveAndDifferent)
{
	const i32 Worlds = Scaled(200, 8), Days = 400;
	std::set<std::string> Maps;
	i32 Runaway = 0, Dead = 0, Stagnant = 0, Caused = 0, Total = 0, Wars = 0, Betrayals = 0, Fallen = 0;
	double Growth = 0;
	const Stopwatch Clock;
	for (i32 W = 0; W < Worlds; ++W)
	{
		World Of = MakeWorld(u64(W) + 1);
		const i32 Regions = i32(Of.Get().Regions.size());
		const double Start = double(PeopleIn(Of));
		i32 DaysOnTop = 0, WorstTop = 0;
		i64 LastBig = 0, LongestQuiet = 0;
		Id Seen = 0;
		bool bConserved = true;
		for (i32 Day = 1; Day <= Days; ++Day)
		{
			Of.Run(kHoursPerDay);
			bConserved &= IsConserved(Of);
			DaysOnTop = LargestPower(Of) * 10 > Regions * 7 ? DaysOnTop + 1 : 0;
			WorstTop = std::max(WorstTop, DaysOnTop);
			for (auto E = Of.Get().Events.rbegin(); E != Of.Get().Events.rend() && E->Self > Seen; ++E)
			{
				LastBig = E->Weight >= 250 ? Day : LastBig;
				Caused += E->Causes[0] != 0;
				Wars += E->Kind == EventKind::WarDeclared;
				Betrayals += E->Kind == EventKind::TreatyBroken || E->Kind == EventKind::AllyAbandoned;
				Fallen += E->Kind == EventKind::Destroyed;
				++Total;
			}
			Seen = Of.Get().Events.back().Self;
			LongestQuiet = std::max<i64>(LongestQuiet, Day - LastBig);
		}
		EXPECT(bConserved);
		std::string Why = "valid";
		EXPECT(Of.Validate(&Why));
		EXPECT_EQ(Why, std::string("valid"));
		const double Change = double(PeopleIn(Of)) / Start;
		Growth += Change / Worlds;
		Runaway += WorstTop > 60;
		Dead += Change < 0.4 || AliveFactions(Of) < 2;
		Stagnant += LongestQuiet > 150;
		std::string Map;
		for (const Region& R : Of.Get().Regions)
		{
			Map += char('A' + R.Owner + 1);
		}
		Maps.insert(Map);
	}
	std::printf("  %d worlds of %d days: %.0f ms, %.3f ms per world-day; runaway %d, dead %d, stagnant %d, different maps %zu\n", Worlds, Days, Clock.Ms(),
		Clock.Ms() / Worlds / Days, Runaway, Dead, Stagnant, Maps.size());
	std::printf("  each: %.1f wars, %.1f betrayals, %.1f fallen factions; people x%.2f; %.0f%% of events have a cause\n", double(Wars) / Worlds, double(Betrayals) / Worlds,
		double(Fallen) / Worlds, Growth, 100.0 * Caused / Total);
	EXPECT(Runaway * 100 <= Worlds);
	EXPECT(Dead * 100 <= Worlds);
	EXPECT(kSanitized || Stagnant * 100 <= Worlds * 17); // a long peace somewhere; the next test proves that it ends
	EXPECT(i32(Maps.size()) * 100 >= Worlds * 99);
	EXPECT(Wars >= 2 * Worlds);
	EXPECT(Betrayals > 0);
	EXPECT(Growth > 0.8 && Growth < 1.4);
	EXPECT(Caused * 4 >= Total);
}

TEST(LongHistoriesStayBoundedAndCoverEveryKindOfEvent)
{
	const i32 Worlds = Scaled(10, 1), Days = Scaled(3000, 1000);
	std::array<i32, size_t(EventKind::Count)> Kinds{};
	i32 Dead = 0, Runaway = 0;
	i64 LongestQuiet = 0;
	size_t LargestSave = 0, MostPeople = 0, MostFactions = 0;
	i32 MostFalls = 0;
	const Stopwatch Clock;
	for (i32 W = 0; W < Worlds; ++W)
	{
		World Of = MakeWorld(u64(W) + 5000);
		const double Start = double(PeopleIn(Of));
		Id Seen = 0;
		i64 LastBig = 0;
		std::map<std::uint32_t, i32> Falls;
		for (i32 Day = 0; Day < Days; Day += 25)
		{
			Of.Run(25 * kHoursPerDay);
			for (auto E = Of.Get().Events.rbegin(); E != Of.Get().Events.rend() && E->Self > Seen; ++E)
			{
				++Kinds[size_t(E->Kind)];
				MostFalls = E->Kind == EventKind::Destroyed ? std::max(MostFalls, ++Falls[E->To.Ref]) : MostFalls;
				LastBig = E->Weight >= 250 ? std::max(LastBig, E->Hour / kHoursPerDay) : LastBig;
			}
			LongestQuiet = std::max(LongestQuiet, Of.Get().Day() - LastBig);
			Seen = Of.Get().Events.back().Self;
			EXPECT(i32(Of.Get().Events.size()) <= Of.Get().Tuning.MaxEvents);
			EXPECT(Of.Validate()); // also: every cause exists and is older than its effect
		}
		LargestSave = std::max(LargestSave, Of.Save().size());
		MostPeople = std::max(MostPeople, Of.Get().People.size());
		MostFactions = std::max(MostFactions, Of.Get().Factions.size());
		Dead += double(PeopleIn(Of)) / Start < 0.4 || AliveFactions(Of) < 2;
		Runaway += LargestPower(Of) * 10 > i32(Of.Get().Regions.size()) * 7;
	}
	std::printf("  %d worlds of %d days: %.0f ms; dead %d, runaway %d, longest peace %lld days, largest save %zu bytes, most notables %zu, factions %zu, falls of one of them %d\n", Worlds, Days, Clock.Ms(), Dead, Runaway,
		static_cast<long long>(LongestQuiet), LargestSave, MostPeople, MostFactions, MostFalls);
	EXPECT(MostFalls > 0 && MostFalls <= 2); // nobody rises and falls again without end
	EXPECT(Dead <= 1);
	EXPECT(Runaway <= 1);
	EXPECT(LongestQuiet < 600);
	EXPECT(LargestSave < 200'000);
	EXPECT(MostPeople < 600);
	for (i32 K = 0; !kSanitized && K <= i32(EventKind::AttemptFailed); ++K)
	{
		if (Kinds[size_t(K)] == 0)
		{
			std::printf("  event kind %d never happened\n", K);
		}
		EXPECT(Kinds[size_t(K)] > 0);
	}
}

TEST(ResistanceIsWhatStopsOnePowerFromTakingEverything)
{
	const i32 Worlds = Scaled(8, 1);
	double Top[2] = {};
	for (i32 W = 0; W < Worlds; ++W)
	{
		for (const i32 Resisted : {0, 1})
		{
			World Of = MakeWorld(u64(W) + 300, 0, 24, 6, {.Resistance = double(Resisted)});
			Of.Run(Scaled(2000, 300) * kHoursPerDay);
			Top[Resisted] += double(LargestPower(Of)) / 24 / Worlds;
			EXPECT(Of.Validate());
		}
	}
	std::printf("  the largest power holds %.0f%% of the land without resistance, %.0f%% with it\n", 100 * Top[0], 100 * Top[1]);
	EXPECT(kSanitized || Top[0] > Top[1] + 0.1);
}

TEST(TuningChangesHistoryInTheStatedDirection)
{
	const i32 Worlds = Scaled(12, 2);
	const auto Count = [&](const Rules& Tuning, std::initializer_list<EventKind> Wanted)
	{
		i32 Found = 0;
		for (i32 W = 0; W < Worlds; ++W)
		{
			World Of = MakeWorld(u64(W) + 40, 0, 24, 6, Tuning);
			Of.Run(300 * kHoursPerDay);
			EXPECT(Of.Validate());
			for (const Event& E : Of.Get().Events)
			{
				Found += std::find(Wanted.begin(), Wanted.end(), E.Kind) != Wanted.end();
			}
		}
		return Found;
	};
	const auto Wars = [&](double Aggression) { return Count({.Aggression = Aggression}, {EventKind::WarDeclared, EventKind::Raid}); };
	const i32 Calm = Wars(0), Usual = Wars(1), Wild = Wars(3);
	EXPECT(Calm * 10 < Usual);
	EXPECT(Wild > Usual);
	EXPECT_EQ(Count({.Calamities = 0}, {EventKind::Blight, EventKind::Plague}), 0);
	EXPECT(Count({.Calamities = 3}, {EventKind::Blight, EventKind::Plague}) > 0);
}

TEST(CausesAreRealAndLeadBackInTime)
{
	i32 Longest = 0;
	for (u64 Seed = 1; Seed <= u64(Scaled(14, 1)); ++Seed)
	{
		World Of = MakeWorld(Seed + 700);
		Of.Run(1500 * kHoursPerDay); // long enough that much of the chronicle was forgotten and joined up again
		for (const Event& E : Of.Get().Events)
		{
			i32 Depth = 0;
			for (const Event* At = &E; At->Causes[0]; At = Of.FindEvent(At->Causes[0]))
			{
				const Event* Cause = Of.FindEvent(At->Causes[0]);
				REQUIRE(Cause);
				REQUIRE(Cause->Self < At->Self && Cause->Hour <= At->Hour);
				++Depth;
			}
			Longest = std::max(Longest, Depth);
			for (const Id Cause : Of.CausesOf(E.Self))
			{
				EXPECT(Of.FindEvent(Cause) != nullptr);
			}
			const std::string Text = Of.Describe(E);
			EXPECT(!Text.empty() && Text.find('{') == std::string::npos && Text.find('}') == std::string::npos);
		}
	}
	std::printf("  the longest chain of causes has %d steps\n", Longest);
	EXPECT(Longest >= 6);
}

TEST(StoriesAreMadeOfEventsThatHappened)
{
	std::map<ArcKind, i32> Found;
	double Slowest = 0;
	for (u64 Seed = 1; Seed <= u64(Scaled(25, 3)); ++Seed)
	{
		World Of = MakeWorld(Seed + 900);
		Of.Run(700 * kHoursPerDay);
		const State& S = Of.Get();
		const Stopwatch Clock;
		const std::vector<Arc> Arcs = Of.FindArcs();
		Slowest = std::max(Slowest, Clock.Ms());
		i32 LastScore = 1 << 30;
		for (const Arc& Story : Arcs)
		{
			++Found[Story.Kind];
			EXPECT(Story.Score <= LastScore);
			LastScore = Story.Score;
			REQUIRE(Story.Events.size() >= 2);
			EXPECT(std::is_sorted(Story.Events.begin(), Story.Events.end()));
			EXPECT(!Story.Title.empty());
			for (const Id E : Story.Events)
			{
				REQUIRE(Of.FindEvent(E));
			}
			if (Story.Kind == ArcKind::RiseAndFall)
			{
				REQUIRE(Story.Hero.Kind == ActorKind::Faction);
				const Faction& Power = S.Factions[Story.Hero.Ref];
				EXPECT(Power.PeakRegions >= 4 && (!Power.Alive || Power.Regions * 2 <= Power.PeakRegions));
			}
			if (Story.Kind == ArcKind::Revenge)
			{
				// The deed must lead back to the injury.
				const std::vector<Id> Causes = Of.CausesOf(Story.Events.back());
				EXPECT(std::find(Causes.begin(), Causes.end(), Story.Events.front()) != Causes.end());
			}
			if (Story.Kind == ArcKind::Betrayal)
			{
				const EventKind First = Of.FindEvent(Story.Events.front())->Kind;
				EXPECT(First == EventKind::TreatyBroken || First == EventKind::AllyAbandoned);
			}
			if (Story.Ongoing && Story.Hero.Kind == ActorKind::Faction)
			{
				EXPECT(S.Factions[Story.Hero.Ref].Alive);
			}
		}
		EXPECT(!Of.TellHistory(20).empty());
	}
	std::printf("  feuds %d, revenges %d, rises and falls %d, betrayals %d; finding them took at most %.2f ms\n", Found[ArcKind::Feud], Found[ArcKind::Revenge],
		Found[ArcKind::RiseAndFall], Found[ArcKind::Betrayal], Slowest);
	EXPECT(kSanitized || Found.size() == 4);
}

TEST(QuestsAreGroundedInTheWorld)
{
	std::map<QuestKind, i32> Found;
	i32 Kept = 0, Before = 0, Worlds = 0;
	for (u64 Seed = 1; Seed <= u64(Scaled(100, 6)); ++Seed)
	{
		World Of = MakeWorld(Seed + 1100);
		Of.Run((200 + i64(Seed % 7) * 40) * kHoursPerDay);
		const State& S = Of.Get();
		const std::vector<QuestSeed> Quests = Of.FindQuests();
		Worlds += !Quests.empty();
		std::set<u64> Keys;
		i32 LastStakes = 1000;
		for (const QuestSeed& Q : Quests)
		{
			++Found[Q.Kind];
			Keys.insert(Q.Key);
			EXPECT(Q.Stakes <= LastStakes && Q.Stakes >= 0);
			LastStakes = Q.Stakes;
			const Person* Giver = Of.FindPerson(Q.Giver);
			REQUIRE(Giver && !Giver->Dead);
			const Event* Motive = Of.FindEvent(Q.Motive);
			REQUIRE(Motive);
			EXPECT(!Q.Title.empty() && !Q.Consequence.empty());
			EXPECT(Q.Motivation.rfind(Giver->Name, 0) == 0);
			EXPECT(Q.Motivation.find("day " + std::to_string(Motive->Hour / kHoursPerDay)) != std::string::npos);
			// Told as it happened, unless somebody else is blamed for it. What is told then has a test of its own.
			const bool bWrong = Q.Kind == QuestKind::RevealTruth || (Q.Kind == QuestKind::Avenge && Q.Against != Motive->By) || Motive->Blamed != Motive->By ||
				std::any_of(S.Misbeliefs.begin(), S.Misbeliefs.end(), [&](const Misbelief& M) { return M.Event == Q.Motive && M.Faction == Giver->Faction; });
			EXPECT(bWrong || Q.Motivation.find(Of.Describe(*Motive).substr(1)) != std::string::npos);
			REQUIRE(Q.Region >= 0 && Q.Region < i32(S.Regions.size()));
			const Region& Place = S.Regions[size_t(Q.Region)];
			switch (Q.Kind)
			{
			case QuestKind::FeedTheHungry: EXPECT(Place.Owner == Q.Faction && Giver->Faction == Q.Faction && Q.Amount > 0 && Q.DeadlineHour == 0); break;
			case QuestKind::TurnTheArmy:
				REQUIRE(Of.FindParty(Q.Party));
				EXPECT(Of.FindParty(Q.Party)->Kind == PartyKind::Army && Of.FindParty(Q.Party)->Soldiers == Q.Amount && Q.DeadlineHour > S.Now);
				break;
			case QuestKind::GuardCaravan:
				REQUIRE(Of.FindParty(Q.Party));
				EXPECT(Of.FindParty(Q.Party)->Kind == PartyKind::Caravan && Motive->Kind == EventKind::CaravanLost);
				break;
			case QuestKind::Avenge:
				EXPECT(std::any_of(Giver->Memories.begin(), Giver->Memories.end(), [&](const Memory& M) { return M.Event == Q.Motive && M.About == Q.Against && M.Feeling < 0; }));
				EXPECT(Q.Against.Kind == ActorKind::Player ? Q.Target == 0 : Of.FindPerson(Q.Target) && !Of.FindPerson(Q.Target)->Dead && Q.Target != Q.Giver);
				break;
			case QuestKind::MakePeace: EXPECT(Of.PactBetween(Q.Faction, i32(Q.Against.Ref)) == PactKind::War); break;
			case QuestKind::RestoreExile: EXPECT(!S.Factions[size_t(Q.Faction)].Alive && Place.Homeland == Q.Faction && Giver->Past == Q.Faction); break;
			case QuestKind::RevealTruth:
				EXPECT(std::any_of(S.Misbeliefs.begin(), S.Misbeliefs.end(), [&](const Misbelief& M) { return M.Event == Q.Motive && M.Faction == i32(Q.Against.Ref); }));
				break;
			case QuestKind::ClearRoad: EXPECT(Place.Danger == Q.Amount); break;
			}
		}
		EXPECT_EQ(Keys.size(), Quests.size());
		Of.Run(kHoursPerDay);
		const auto Lasting = [](const QuestSeed& Q) { return Q.Kind != QuestKind::GuardCaravan && Q.Kind != QuestKind::TurnTheArmy; };
		Before += i32(std::count_if(Quests.begin(), Quests.end(), Lasting));
		for (const QuestSeed& Q : Of.FindQuests())
		{
			Kept += Lasting(Q) && Keys.contains(Q.Key);
		}
	}
	std::printf("  %d worlds with quests; food %d, army %d, caravan %d, revenge %d, peace %d, exile %d, truth %d, road %d; %d of %d lasting ones keep their key a day later\n", Worlds,
		Found[QuestKind::FeedTheHungry], Found[QuestKind::TurnTheArmy], Found[QuestKind::GuardCaravan], Found[QuestKind::Avenge], Found[QuestKind::MakePeace],
		Found[QuestKind::RestoreExile], Found[QuestKind::RevealTruth], Found[QuestKind::ClearRoad], Kept, Before);
	EXPECT(Worlds * 10 >= Scaled(100, 6) * 9);
	EXPECT(kSanitized || Found.size() == 8);
	EXPECT(Kept * 100 >= Before * 85);
}
