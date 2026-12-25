#include "LivingWorldTestTools.h"

#include <random>

using namespace reuse::livingworld;

// What is known, what is said, and what players change.

namespace
{
/** Hours from the nearest land of a faction to a region. */
i32 DistanceFrom(const World& Of, i32 Who, i32 To)
{
	i32 Closest = 1 << 20;
	for (i32 Home = 0; Home < i32(Of.Get().Regions.size()); ++Home)
	{
		Closest = Of.Get().Regions[size_t(Home)].Owner == Who ? std::min(Closest, Of.TravelHours(Home, To)) : Closest;
	}
	return Closest;
}

/** The furthest owned region from a faction's own land, and how far that is. */
std::pair<i32, i32> FurthestLand(const World& Of, i32 Who)
{
	const State& S = Of.Get();
	std::pair<i32, i32> Best{kNone, 0};
	for (i32 R = 0; R < i32(S.Regions.size()); ++R)
	{
		const i32 Closest = DistanceFrom(Of, Who, R);
		if (S.Regions[size_t(R)].Owner != kNone && Closest > Best.second)
		{
			Best = {R, Closest};
		}
	}
	return Best;
}

bool LeadsBackTo(const World& Of, Id Effect, Id Cause)
{
	const std::vector<Id> All = Of.CausesOf(Effect);
	return std::find(All.begin(), All.end(), Cause) != All.end();
}
}

TEST(NewsFromFarAwayIsOldAndInexact)
{
	i32 Outdated = 0, Correct = 0, Reports = 0;
	double FarError = 0, NearAge = 0, FarAge = 0;
	i32 Samples = 0;
	for (u64 Seed = 1; Seed <= u64(Scaled(30, 4)); ++Seed)
	{
		World Of = MakeWorld(Seed + 400, 0, 48, 6);
		Of.Run(100 * kHoursPerDay);
		std::vector<std::vector<i32>> Owners;
		for (i32 Day = 0; Day < 60; ++Day)
		{
			Of.Run(kHoursPerDay);
			const State& S = Of.Get();
			std::vector<i32>& Today = Owners.emplace_back();
			std::transform(S.Regions.begin(), S.Regions.end(), std::back_inserter(Today), [](const Region& R) { return R.Owner; });
			const auto [Far, Hours] = FurthestLand(Of, 0);
			if (!S.Factions[0].Alive || Far == kNone || Hours < 48)
			{
				continue;
			}
			const Belief Report = Of.Believes(0, Far);
			const Region& Truth = S.Regions[size_t(Far)];
			EXPECT(Report.AgeDays * kHoursPerDay >= Hours); // nothing travels faster than people do
			EXPECT(Report.Soldiers >= 0);
			FarAge += double(Report.AgeDays);
			FarError += std::abs(double(Report.Soldiers - Truth.Soldiers)) / double(Truth.Soldiers + 1);
			++Samples;
			const Belief Again = Of.Believes(0, Far);
			EXPECT(Again.Soldiers == Report.Soldiers && Again.Owner == Report.Owner);
			for (i32 R = 0; R < i32(S.Regions.size()); ++R)
			{
				if (S.Regions[size_t(R)].Owner == 0)
				{
					const Belief Own = Of.Believes(0, R);
					EXPECT(Own.Owner == 0 && Own.AgeDays == 0 && Own.Soldiers == S.Regions[size_t(R)].Soldiers);
				}
				else
				{
					// The report says who held the place then, even if somebody else has taken it since.
					const Belief Told = Of.Believes(0, R);
					NearAge += double(Told.AgeDays) / double(S.Regions.size());
					if (Told.AgeDays <= Day)
					{
						const i32 Then = Owners[size_t(Day - Told.AgeDays)][size_t(R)];
						++Reports;
						Correct += Told.Owner == Then;
						Outdated += Told.Owner == Then && Then != S.Regions[size_t(R)].Owner;
					}
				}
			}
		}
	}
	REQUIRE(Samples > 0);
	std::printf("  the furthest reports are %.1f days old and %.0f%% wrong; %d of %d reports name an owner who has lost the place since\n", FarAge / Samples, 100 * FarError / Samples,
		Outdated, Reports);
	EXPECT(FarAge > NearAge);
	EXPECT(FarError / Samples > 0.05);
	EXPECT(kSanitized || Outdated > 50);
	EXPECT(Correct * 100 >= Reports * 99); // a realm can split later on the day a place was seen
}

TEST(RumoursSpreadAlongRoadsGrowAndAreForgotten)
{
	i32 Reached = 0, Grown = 0, WrongName = 0, Events = 0;
	double Growth = 0;
	for (u64 Seed = 1; Seed <= u64(Scaled(20, 3)); ++Seed)
	{
		// Without calamities and wars there is little else to talk about.
		World Of = MakeWorld(Seed + 640, 0, 24, 6, {.Aggression = 0, .Calamities = 0, .RumourError = 2});
		const i32 Player = Of.FindOrAddPlayer("p", "Robin");
		const i32 Capital = Of.Get().Factions[0].Capital;
		const i64 Amount = Of.Get().Regions[size_t(Capital)].Goods[0] * 9 / 10;
		const DeedOutcome Theft = Of.Report({.Kind = DeedKind::TakeGoods, .Player = Player, .Region = Capital, .Amount = Amount});
		REQUIRE(Theft.Result == DeedResult::Done);
		++Events;
		const i64 Told = Of.FindEvent(Theft.Event)->Amount;
		std::vector<i64> FirstDay(Of.Get().Regions.size(), -1);
		for (i32 Day = 1; Day <= 160; ++Day)
		{
			Of.Run(kHoursPerDay);
			for (size_t R = 0; R < Of.Get().Regions.size(); ++R)
			{
				for (const Rumour& Story : Of.Get().Regions[R].Rumours)
				{
					if (Story.Event != Theft.Event || FirstDay[R] >= 0)
					{
						continue;
					}
					FirstDay[R] = Day;
					// A story cannot come before someone could have walked the way, one road in a day.
					EXPECT(Story.Hops <= Day);
					Reached += Story.Hops > 0;
					if (Story.Hops > 0)
					{
						Growth += double(Story.Amount) / double(Told);
						Grown += Story.Amount > Told;
						WrongName += Story.Blamed != Actor::OfPlayer(Player);
						EXPECT(!Of.Describe(Story).empty());
					}
				}
			}
		}
		for (const Region& R : Of.Get().Regions)
		{
			EXPECT(std::none_of(R.Rumours.begin(), R.Rumours.end(), [&](const Rumour& T) { return T.Event == Theft.Event; }));
		}
	}
	std::printf("  a theft was told in %.1f other regions, x%.2f as large; %d of %d first accounts blamed someone else\n", double(Reached) / Events, Growth / Reached, WrongName,
		Reached);
	EXPECT(Reached > 3 * Events);
	EXPECT(Grown * 2 > Reached);
	EXPECT(kSanitized || (WrongName > 0 && WrongName * 2 < Reached));
}

TEST(DeedsChangeOpinionsAndTheirConsequencesNameThem)
{
	i32 Outlawed = 0, Bounties = 0, Traced = 0, Lasted = 0;
	const i32 Worlds = Scaled(20, 3);
	for (i32 W = 0; W < Worlds; ++W)
	{
		World Of = MakeWorld(u64(W) + 88, 120);
		const i32 Bad = Of.FindOrAddPlayer("bad", "Ash"), Good = Of.FindOrAddPlayer("good", "Robin");
		const i32 F = i32(std::find_if(Of.Get().Factions.begin(), Of.Get().Factions.end(), [](const Faction& P) { return P.Alive; }) - Of.Get().Factions.begin());
		const i32 Capital = Of.Get().Factions[size_t(F)].Capital;
		EXPECT_EQ(Of.AttitudeToPlayer(F, Bad), 0);
		const Id Victim = Of.Get().Factions[size_t(F)].Leader;
		const DeedOutcome Murder = Of.Report({.Kind = DeedKind::KillPerson, .Player = Bad, .Person = Victim});
		REQUIRE(Murder.Result == DeedResult::Done);
		EXPECT(Of.FindPerson(Victim)->Dead && Of.FindPerson(Victim)->Death == Murder.Event);
		EXPECT(Of.Get().Factions[size_t(F)].Leader != Victim);
		EXPECT(Of.Report({.Kind = DeedKind::KillPerson, .Player = Bad, .Person = Victim}).Result == DeedResult::NoSuchTarget);
		for (i32 Visit = 0; Visit < 4; ++Visit)
		{
			Of.Report({.Kind = DeedKind::KillSoldiers, .Player = Bad, .Region = Capital, .Amount = 30});
			Of.Report({.Kind = DeedKind::GiveGoods, .Player = Good, .Region = Capital, .What = Good::Medicine, .Amount = 300});
			Of.Run(4 * kHoursPerDay);
		}
		if (!Of.Get().Factions[size_t(F)].Alive)
		{
			continue;
		}
		++Lasted;
		EXPECT(Of.AttitudeToPlayer(F, Bad) < -150);
		EXPECT(Of.AttitudeToPlayer(F, Good) > 100);
		Of.Run(120 * kHoursPerDay);
		bool bTraced = false;
		for (const Event& E : Of.Get().Events)
		{
			if (E.To == Actor::OfPlayer(Bad) && (E.Kind == EventKind::Outlawed || E.Kind == EventKind::BountyPlaced))
			{
				Outlawed += E.Kind == EventKind::Outlawed;
				Bounties += E.Kind == EventKind::BountyPlaced;
				const std::vector<Id> Causes = Of.CausesOf(E.Self);
				EXPECT(std::any_of(Causes.begin(), Causes.end(), [&](Id C) { return Of.FindEvent(C)->By == Actor::OfPlayer(Bad); }));
				EXPECT(Of.Explain(E.Self).find("Ash") != std::string::npos);
			}
			bTraced |= E.Self > Murder.Event && E.By.Kind != ActorKind::Player && LeadsBackTo(Of, E.Self, Murder.Event);
		}
		Traced += bTraced;
		EXPECT(Of.Validate());
	}
	std::printf("  %d worlds: %d outlawings, %d bounties; the murder caused later events in %d\n", Worlds, Outlawed, Bounties, Traced);
	EXPECT(Lasted * 2 > Worlds && Outlawed >= Lasted / 2);
	EXPECT(kSanitized || Bounties > 0);
	EXPECT_EQ(Traced, Lasted);
}

TEST(HelpSavesLives)
{
	// The same world twice; in one of them players feed the hungriest place whenever it starves.
	i64 Died[2] = {}, Given = 0;
	for (u64 Seed = 1; Seed <= u64(Scaled(12, 2)); ++Seed)
	{
		for (const bool bHelp : {false, true})
		{
			World Of = MakeWorld(Seed + 5200, 0, 24, 6, {.Calamities = 4});
			const i32 Player = Of.FindOrAddPlayer("p", "Robin");
			const i64 Before = Of.Get().Book.Died;
			for (i32 Day = 0; Day < 300; ++Day)
			{
				Of.Run(kHoursPerDay);
				for (i32 R = 0; bHelp && R < 24; ++R)
				{
					const Region& Place = Of.Get().Regions[size_t(R)];
					if (Place.Goods[0] < Place.People * 2)
					{
						Given += Of.Report({.Kind = DeedKind::GiveGoods, .Player = Player, .Region = R, .Amount = Place.People * 5}).Amount;
					}
				}
			}
			Died[bHelp] += Of.Get().Book.Died - Before;
			EXPECT(IsConserved(Of));
		}
	}
	std::printf("  %lld died without help and %lld with %lld measures of food\n", static_cast<long long>(Died[0]), static_cast<long long>(Died[1]), static_cast<long long>(Given));
	EXPECT(Given > 0);
	EXPECT(Died[1] < Died[0]);
}

TEST(UnseenDeedsAreBlamedOnOthersUntilTheTruthComesOut)
{
	i32 Wrong = 0, Cleared = 0, Right = 0;
	for (u64 Seed = 1; Seed <= u64(Scaled(60, 10)); ++Seed)
	{
		World Of = MakeWorld(Seed + 30, 60);
		const i32 Player = Of.FindOrAddPlayer("p", "Robin");
		const i32 F = 0;
		if (!Of.Get().Factions[F].Alive)
		{
			continue;
		}
		const i32 Capital = Of.Get().Factions[F].Capital;
		const DeedOutcome Deed = Of.Report({.Kind = DeedKind::TakeGoods, .Player = Player, .Region = Capital, .What = Good::Materials, .Amount = 1'000'000, .Witnessed = false});
		REQUIRE(Deed.Result == DeedResult::Done);
		Of.Run(3 * kHoursPerDay);
		const auto Find = [&]
		{
			const auto& All = Of.Get().Misbeliefs;
			const auto It = std::find_if(All.begin(), All.end(), [&](const Misbelief& M) { return M.Event == Deed.Event && M.Faction == F; });
			return It == All.end() ? Misbelief{} : *It;
		};
		const Misbelief Mistake = Find();
		if (!Mistake.Event)
		{
			Right += Of.AttitudeToPlayer(F, Player) < 0;
			continue;
		}
		++Wrong;
		EXPECT(Mistake.Blamed != Actor::OfPlayer(Player));
		REQUIRE(Mistake.Blamed.Kind == ActorKind::Faction);
		EXPECT_EQ(Of.AttitudeToPlayer(F, Player), 0);
		const i32 Before = Of.Attitude(F, i32(Mistake.Blamed.Ref));
		EXPECT(Of.Report({.Kind = DeedKind::RevealTruth, .Player = Player, .Faction = F, .Event = Deed.Event}).Result == DeedResult::Done);
		EXPECT(Of.Attitude(F, i32(Mistake.Blamed.Ref)) > Before || Before == -1000); // some are hated for more than one can show
		EXPECT(Of.AttitudeToPlayer(F, Player) < 0);
		EXPECT_EQ(Find().Event, Id(0));
		EXPECT(Of.Report({.Kind = DeedKind::RevealTruth, .Player = Player, .Faction = F, .Event = Deed.Event}).Result == DeedResult::NoSuchTarget);
		EXPECT(Of.Validate());
		++Cleared;
	}
	std::printf("  %d thefts were blamed on others and %d on the thief\n", Wrong, Right);
	EXPECT(Wrong > 0 && Cleared == Wrong);
	EXPECT(kSanitized || Right > 0);
}

TEST(TheDeadAreSucceededAvengedAndRemembered)
{
	i32 Splits = 0, Avenged = 0;
	const i32 Worlds = Scaled(40, 4);
	for (i32 W = 0; W < Worlds; ++W)
	{
		World Of = MakeWorld(u64(W) + 1500, 100);
		const State& S = Of.Get();
		i32 F = 0;
		for (i32 Other = 0; Other < i32(S.Factions.size()); ++Other)
		{
			F = S.Factions[size_t(Other)].Regions > S.Factions[size_t(F)].Regions ? Other : F;
		}
		const Id Old = S.Factions[size_t(F)].Leader;
		const size_t Factions = S.Factions.size();
		const i32 Player = Of.FindOrAddPlayer("p", "Robin");
		const DeedOutcome Murder = Of.Report({.Kind = DeedKind::KillPerson, .Player = Player, .Person = Old});
		const Person* Heir = Of.FindPerson(S.Factions[size_t(F)].Leader);
		REQUIRE(Heir && !Heir->Dead);
		EXPECT(Heir->Job == Role::Leader && Heir->Faction == F && Heir->Self != Old);
		const Event* Crowned = nullptr;
		for (const Event& E : S.Events)
		{
			Crowned = E.Kind == EventKind::Succession && E.Self > Murder.Event ? &E : Crowned;
			if (E.Kind == EventKind::Splintered && E.Self > Murder.Event)
			{
				++Splits;
				EXPECT(LeadsBackTo(Of, E.Self, Murder.Event));
				EXPECT(S.Factions.size() == Factions + 1 || S.Factions.size() == Factions);
			}
		}
		REQUIRE(Crowned);
		EXPECT_EQ(Crowned->Causes[0], Murder.Event);
		// Whoever loved the dead remembers who did it.
		for (const Person& P : S.People)
		{
			const bool bLoved = std::any_of(P.Bonds.begin(), P.Bonds.end(), [Old](const Bond& B) { return B.Person == Old && B.Kind != BondKind::Rival; });
			if (bLoved && !P.Dead)
			{
				EXPECT(std::any_of(P.Memories.begin(), P.Memories.end(), [&](const Memory& M) { return M.About == Actor::OfPlayer(Player) && M.Feeling < -300; }));
			}
		}
		Of.Run(300 * kHoursPerDay);
		for (const Event& E : S.Events)
		{
			if (E.Kind == EventKind::Murdered || E.Kind == EventKind::AttemptFailed || E.Kind == EventKind::BountyPlaced)
			{
				++Avenged;
				EXPECT(E.Causes[0] != 0 || i32(S.Events.size()) >= S.Tuning.MaxEvents * 3 / 4);
			}
		}
		EXPECT(Of.Validate());
	}
	std::printf("  %d deaths of leaders split %d realms; %d acts of revenge followed in 300 days\n", Worlds, Splits, Avenged);
	EXPECT(kSanitized || Splits > 0);
	EXPECT(kSanitized || Avenged > Worlds / 2);
}

TEST(PlayersCanEndAWarOnlyWhenBothSidesWouldListen)
{
	i32 Ended = 0, Refused = 0;
	for (u64 Seed = 1; Seed <= u64(Scaled(40, 6)); ++Seed)
	{
		World Of = MakeWorld(Seed + 210, 150);
		const i32 Player = Of.FindOrAddPlayer("p", "Robin");
		for (i32 Day = 0; Day < 120; Day += 5)
		{
			Of.Run(5 * kHoursPerDay);
			const i32 N = i32(Of.Get().Factions.size());
			for (i32 A = 0; A < N; ++A)
			{
				for (i32 B = A + 1; B < N; ++B)
				{
					const PactKind Before = Of.PactBetween(A, B);
					const DeedOutcome Try = Of.Report({.Kind = DeedKind::MakePeace, .Player = Player, .Faction = B, .OtherFaction = A});
					if (Before != PactKind::War)
					{
						EXPECT(Try.Result == DeedResult::NoSuchTarget);
					}
					else if (Try.Result == DeedResult::Done)
					{
						++Ended;
						EXPECT(Of.PactBetween(A, B) == PactKind::Truce);
						EXPECT(Of.FindEvent(Try.Event)->Kind == EventKind::PlayerMediated);
					}
					else
					{
						++Refused;
						EXPECT(Try.Result == DeedResult::Refused && Of.PactBetween(A, B) == PactKind::War);
					}
				}
			}
		}
		EXPECT(Of.Validate());
	}
	std::printf("  %d wars ended by players, %d refusals\n", Ended, Refused);
	EXPECT(kSanitized || (Ended > 0 && Refused > 0));
}

TEST(NonsenseFromTheGameChangesNothing)
{
	World Of = MakeWorld(4, 60);
	EXPECT_EQ(Of.FindOrAddPlayer(""), kNone);
	EXPECT_EQ(Of.FindPlayer("nobody"), kNone);
	const u64 Untouched = Of.Hash();
	for (const Deed& Bad : {Deed{}, Deed{.Player = 0, .Region = 1, .Amount = 5}, Deed{.Player = -7}, Deed{.Player = INT32_MAX}})
	{
		EXPECT(Of.Report(Bad).Result == DeedResult::NoSuchPlayer);
	}
	EXPECT_EQ(Of.Hash(), Untouched);
	// Attackers who are not there are not the garrison.
	World Quiet = MakeWorld(4, 0);
	const i32 Home = Quiet.Get().Factions[0].Capital, Someone = Quiet.FindOrAddPlayer("p");
	const i64 Garrison = Quiet.Get().Regions[size_t(Home)].Soldiers;
	EXPECT(Quiet.Report({.Kind = DeedKind::KillSoldiers, .Player = Someone, .Region = Home, .Faction = 1, .Amount = 5}).Result == DeedResult::NoSuchTarget);
	EXPECT_EQ(Quiet.Get().Regions[size_t(Home)].Soldiers, Garrison);
	EXPECT(Quiet.Report({.Kind = DeedKind::KillSoldiers, .Player = Someone, .Region = Home, .Faction = 0, .Amount = 5}).Result == DeedResult::Done);
	EXPECT_EQ(Quiet.Get().Regions[size_t(Home)].Soldiers, Garrison - 5);

	EXPECT_EQ(Of.SetDanger(-1, 5), false);
	EXPECT_EQ(Of.SetDanger(24, 5), false);
	EXPECT_EQ(Of.Price(-1, Good::Food), 0.0);
	EXPECT_EQ(Of.Price(0, static_cast<Good>(200)), 0.0);
	EXPECT_EQ(Of.Attitude(-1, 900), 0);
	EXPECT_EQ(Of.Believes(0, 999).Owner, kNone);
	EXPECT(Of.Neighbours(-4).empty());
	EXPECT(Of.CausesOf(0xffffffff).empty() && Of.Explain(0).empty());
	EXPECT(Of.TellHistory(-3).size() < 2000);

	// Random deeds with edge values, between random amounts of time.
	std::mt19937_64 Random(8);
	const i32 Player = Of.FindOrAddPlayer("p", "Robin");
	const std::array<i64, 10> Edges{0, 1, -1, 7, 400, 100'000, INT32_MAX, INT64_MAX, INT64_MIN, 1'000'000'000'000};
	i32 Done = 0;
	for (i32 K = 0; K < Scaled(6000, 1500); ++K)
	{
		const auto Pick = [&](i32 Most) { return i32(Random() % u64(Most + 4)) - 2; };
		const State& S = Of.Get();
		Deed D;
		D.Kind = static_cast<DeedKind>(Random() % 11); // 10 does not exist
		D.Player = Random() % 20 ? Player : Pick(1);
		D.Region = Pick(24);
		D.Faction = Pick(i32(S.Factions.size()));
		D.OtherFaction = Pick(i32(S.Factions.size()));
		D.Person = Random() % 3 && !S.People.empty() ? S.People[Random() % S.People.size()].Self : Id(Random());
		D.Party = Random() % 3 && !S.Parties.empty() ? S.Parties[Random() % S.Parties.size()].Self : Id(Random());
		D.Event = Random() % 3 && !S.Events.empty() ? S.Events[Random() % S.Events.size()].Self : Id(Random());
		D.What = static_cast<Good>(Random() % 7);
		D.Amount = Edges[Random() % Edges.size()];
		D.Witnessed = Random() % 2;
		if (K % 40 == 0 && D.Kind == DeedKind::KillPerson)
		{
			D.Kind = DeedKind::RevealTruth;
		}
		Done += Of.Report(D).Result == DeedResult::Done;
		if (K % 10 == 0)
		{
			Of.AddHours(i64(Random() % 40));
			for (i32 Step = 0; Step < 100 && Of.StepOne(); ++Step)
			{
			}
		}
		if (K % 50 == 0)
		{
			REQUIRE(IsConserved(Of));
			std::string Why;
			if (!Of.Validate(&Why))
			{
				std::printf("  after deed %d: %s\n", K, Why.c_str());
				REQUIRE(false);
			}
		}
	}
	std::printf("  %d of the random deeds were possible\n", Done);
	EXPECT(Done > 100);
}

TEST(ARenamedRegionKeepsItsHistory)
{
	World Of = MakeWorld(6, 60);
	const i32 At = Of.Get().Factions[0].Capital;
	const Id Founding = Of.Get().Factions[0].Origin;
	EXPECT(Of.NameRegion(At, "Union Station"));
	EXPECT(Of.Explain(Founding).find("Union Station") != std::string::npos);
	EXPECT(Of.Validate());
	World Copy;
	EXPECT(Copy.Load(Of.Save()));
	EXPECT_EQ(Copy.Get().Regions[size_t(At)].Name, std::string("Union Station"));
	EXPECT(!Of.NameRegion(At, "") && !Of.NameRegion(-1, "Nowhere") && !Of.NameRegion(1000, "Nowhere"));
}

TEST(PlacesForPlayersAreReusedOnlyWhenNobodyRemembersThem)
{
	World Of = MakeWorld(6, 30);
	const i32 Famous = Of.FindOrAddPlayer("famous", "Robin");
	EXPECT(Of.Report({.Kind = DeedKind::KillPerson, .Player = Famous, .Person = Of.Get().Factions[0].Leader}).Result == DeedResult::Done);
	for (i32 P = 1; P < kMaxPlayers + 50; ++P)
	{
		const i32 Index = Of.FindOrAddPlayer("visitor " + std::to_string(P));
		EXPECT(Index > 0 && Index < kMaxPlayers);
	}
	EXPECT_EQ(Of.FindPlayer("famous"), Famous);
	EXPECT_EQ(i32(Of.Get().Players.size()), kMaxPlayers);
	EXPECT_EQ(Of.FindOrAddPlayer("famous", "Robin the Bold"), Famous);
	const std::string Long(500, 'k');
	const i32 Wordy = Of.FindOrAddPlayer(Long);
	EXPECT(Wordy != kNone);
	EXPECT_EQ(Of.FindPlayer(Long), Wordy);
	EXPECT_EQ(Of.NameOf(Actor::OfPlayer(Famous)), std::string("Robin the Bold"));
	EXPECT(Of.Validate());
	// An account id never appears in a text.
	EXPECT(Of.TellHistory(1000).find("famous") == std::string::npos);
}
