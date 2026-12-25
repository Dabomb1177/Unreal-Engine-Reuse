#include "LivingWorldTestTools.h"

#include "Core/LivingWorldInternal.h"

#include <map>
#include <set>
#include <tuple>

using namespace reuse::livingworld;

// What factions may know, what binds them, and rules that must hold on every day of every world.

namespace
{
std::pair<u64, u64> SidesOf(const Event& E)
{
	const u64 One = u64(E.By.Kind) << 32 | E.By.Ref, Other = u64(E.To.Kind) << 32 | E.To.Ref;
	return {std::min(One, Other), std::max(One, Other)};
}

bool BetweenFactions(const Event& E) { return E.By.Kind == ActorKind::Faction && E.To.Kind == ActorKind::Faction; }

/** The faction whose council is the next thing to happen, or kNone. */
i32 NextCouncil(const World& Of)
{
	const State& S = Of.Get();
	const bool bNews = S.Phase == i32(Work::Couriers) && S.Index > 0, bCouncils = S.Phase == i32(Work::Councils);
	for (i32 F = bCouncils ? S.Index : 0; (bNews || bCouncils) && F < i32(S.Factions.size()); ++F)
	{
		if (S.Factions[size_t(F)].Alive && (S.Day() + F) % S.Tuning.CouncilDays == 0)
		{
			return F;
		}
	}
	return kNone;
}

/** Everything a council can decide. */
std::string Decisions(const World& Of, i32 Who)
{
	const State& S = Of.Get();
	std::string Out = std::to_string(S.NextId) + " " + std::to_string(S.Random);
	const auto Add = [&Out](std::initializer_list<i64> Numbers)
	{
		for (const i64 Number : Numbers)
		{
			Out += " " + std::to_string(Number);
		}
	};
	for (const Party& P : S.Parties)
	{
		if (P.Owner == Who)
		{
			Add({-1, i64(P.Kind), P.Goal, P.Soldiers, P.People, P.Cargo[0]});
		}
	}
	for (const Region& R : S.Regions)
	{
		if (R.Owner == Who)
		{
			Add({-2, R.Walls, R.Works, R.Stores, R.Soldiers, R.People, R.Goods[0], R.Goods[2]});
		}
	}
	for (const Pact& P : S.Factions[size_t(Who)].Pacts)
	{
		Add({i64(P.Kind)});
	}
	return Out;
}
}

TEST(ACouncilActsOnlyOnWhatItWasTold)
{
	i32 Councils = 0, Acted = 0, Different = 0;
	for (u64 Seed = 1; Seed <= u64(Scaled(24, 3)); ++Seed)
	{
		World Of = MakeWorld(Seed + 7000, 120);
		Of.AddHours(24 * kHoursPerDay);
		do
		{
			const i32 Who = NextCouncil(Of);
			if (Who == kNone)
			{
				continue;
			}
			// In a second world everything changes that no messenger has reported yet.
			World Changed = Of;
			State& Hidden = const_cast<State&>(Changed.Get());
			i32 Other = kNone, Taken = 0;
			for (i32 F = 0; F < i32(Hidden.Factions.size()); ++F)
			{
				Other = F != Who && Hidden.Factions[size_t(F)].Alive ? F : Other;
			}
			for (i32 R = 0; R < i32(Hidden.Regions.size()); ++R)
			{
				Region& Place = Hidden.Regions[size_t(R)];
				if (Place.Owner == Who || Of.Believes(Who, R).Owner == Who)
				{
					continue; // its own, or lost only just now, which it does know
				}
				Place.People = Place.People * 2 + 77;
				Place.Soldiers = Place.Soldiers * 3 + 40;
				Place.Goods[0] /= 3;
				Place.Walls = kMaxLevel - Place.Walls;
				Place.Hunger = 1000 - Place.Hunger;
				Place.Unrest = 1000 - Place.Unrest;
				Place.Danger = 1000 - Place.Danger;
				if (Place.Owner != kNone && Other != kNone && Hidden.Factions[size_t(Place.Owner)].Capital != R && ++Taken % 3 == 0)
				{
					Place.Owner = Other;
				}
			}
			World Same = Of;
			const Id Before = Same.Get().NextId;
			Same.StepOne();
			Changed.StepOne();
			++Councils;
			Acted += Same.Get().NextId != Before;
			Different += Decisions(Same, Who) != Decisions(Changed, Who);
		} while (Of.StepOne());
	}
	std::printf("  %d of %d councils did something; %d decided otherwise because of what nobody had told them\n", Acted, Councils, Different);
	EXPECT(kSanitized || Acted > 100);
	EXPECT_EQ(Different, 0);
}

TEST(TreatiesAndWarsFollowEachOther)
{
	i32 Wars = 0, Again = 0, SameReason = 0, Raids = 0, Alliances = 0;
	for (u64 Seed = 1; Seed <= u64(Scaled(30, 6)); ++Seed)
	{
		World Of = MakeWorld(Seed + 1);
		Of.Run(400 * kHoursPerDay);
		std::map<std::pair<u64, u64>, EventKind> Now;
		std::map<std::pair<u64, u64>, i64> Peace; // hour
		std::map<std::tuple<u64, u64, bool>, std::set<Id>> Reasons;
		std::set<i32> Fallen;
		for (const Event& E : Of.Get().Events)
		{
			if (E.Kind == EventKind::Restored)
			{
				Fallen.erase(i32(E.By.Ref));
			}
			if (E.Kind == EventKind::Destroyed)
			{
				Fallen.insert(i32(E.To.Ref));
			}
			if (!BetweenFactions(E))
			{
				continue;
			}
			if (const Event* Threat = E.Kind == EventKind::Alliance && !E.Mistaken ? Of.FindEvent(E.Causes[0]) : nullptr; Threat && MetaOf(Threat->Kind).Feeling < 0)
			{
				++Alliances;
				EXPECT(!Fallen.contains(Threat->Sides[0])); // nobody needs help against those who are no more
			}
			const auto Pair = SidesOf(E);
			const auto Last = Now.find(Pair);
			const bool bWar = Last != Now.end() && Last->second == EventKind::WarDeclared;
			switch (E.Kind)
			{
			case EventKind::TradePact:
			case EventKind::Alliance:
				EXPECT(!bWar); // a war ends with a peace and nothing else
				Now[Pair] = E.Kind;
				break;
			case EventKind::WarDeclared:
			{
				++Wars;
				EXPECT(!bWar); // and does not begin twice
				Now[Pair] = E.Kind;
				std::set<Id>& Used = Reasons[{Pair.first, Pair.second, E.By.Ref < E.To.Ref}];
				Again += !Used.empty();
				if (E.Causes[0] && !Used.insert(E.Causes[0]).second)
				{
					++SameReason;
					std::printf("  seed %d, day %d: %s\n", int(Seed), int(E.Hour / kHoursPerDay), Of.Explain(E.Self).c_str());
				}
				break;
			}
			case EventKind::PeaceMade:
				Now[Pair] = E.Kind;
				Peace[Pair] = E.Hour;
				break;
			case EventKind::Destroyed: // whatever comes after is a new beginning
			{
				const u64 Gone = u64(E.To.Kind) << 32 | E.To.Ref;
				std::erase_if(Now, [Gone](const auto& Item) { return Item.first.first == Gone || Item.first.second == Gone; });
				break;
			}
			case EventKind::Raid:
			case EventKind::RaidRepelled:
				++Raids;
				// Not by an ally, nor by raiders who left before the peace. Later somebody may choose to break it.
				EXPECT(Last == Now.end() || Last->second != EventKind::Alliance);
				EXPECT(Last == Now.end() || Last->second != EventKind::PeaceMade || E.Hour - Peace[Pair] > 24 * kHoursPerDay);
				break;
			case EventKind::TreatyBroken:
			case EventKind::AllyAbandoned: Now.erase(Pair); break;
			default: break;
			}
		}
	}
	std::printf("  %d wars, %d of them not the first, %d about something that had been settled; %d raids, %d alliances against somebody\n", Wars, Again, SameReason, Raids, Alliances);
	EXPECT(kSanitized || (Again > 20 && Raids > 100 && Alliances > 50));
	EXPECT_EQ(SameReason, 0);
}

TEST(ATreatyBetweenTwoEnemiesPleasesNobody)
{
	i32 Heard = 0, Pleased = 0;
	for (u64 Seed = 1; Seed <= u64(Scaled(20, 4)); ++Seed)
	{
		World Of = MakeWorld(Seed + 3300, 60);
		for (i32 Day = 0; Day < 200; ++Day)
		{
			const World Before = Of;
			Of.Run(kHoursPerDay);
			for (const Event& E : Of.Get().Events)
			{
				const Event* Earlier = Before.FindEvent(E.Self);
				if ((E.Kind != EventKind::TradePact && E.Kind != EventKind::Alliance) || !BetweenFactions(E) || !Earlier)
				{
					continue;
				}
				const u64 New = E.HeardBy & ~Earlier->HeardBy;
				const i32 One = i32(E.By.Ref), Other = i32(E.To.Ref);
				for (i32 F = 0; F < i32(Of.Get().Factions.size()); ++F)
				{
					const auto Dislikes = [&](const World& Then, i32 Whom) { return Then.Attitude(F, Whom) < -80; };
					if ((New >> F & 1) && F != One && F != Other && Dislikes(Before, One) && Dislikes(Before, Other) && Dislikes(Of, One) && Dislikes(Of, Other))
					{
						++Heard;
						const Faction& Listener = Of.Get().Factions[size_t(F)];
						Pleased += Listener.Views[size_t(One)].Favour == E.Self || Listener.Views[size_t(Other)].Favour == E.Self;
					}
				}
			}
		}
	}
	std::printf("  %d times somebody heard of a treaty between two they dislike, and was grateful for it %d times\n", Heard, Pleased);
	EXPECT(kSanitized || Heard > 10);
	EXPECT_EQ(Pleased, 0);
}

TEST(NobodyInheritsWhatIsGone)
{
	i32 Falls = 0, Heirs = 0;
	for (u64 Seed = 1; Seed <= u64(Scaled(25, 6)); ++Seed)
	{
		World Of = MakeWorld(Seed + 1);
		Of.Run(500 * kHoursPerDay);
		std::map<Id, i64> Crowned;                  // the hour, by person
		std::map<std::uint32_t, i64> LastSucceeded; // the hour, by faction
		for (const Event& E : Of.Get().Events)
		{
			if (E.Kind == EventKind::Succession)
			{
				++Heirs;
				LastSucceeded[E.By.Ref] = E.Hour;
				Crowned[E.Person] = E.Hour;
			}
			if (E.Kind == EventKind::FellInBattle && Crowned.contains(E.To.Ref))
			{
				EXPECT(Crowned[E.To.Ref] < E.Hour); // not killed in the battle that made them leader
			}
			if (E.Kind == EventKind::Destroyed)
			{
				++Falls;
				EXPECT(!LastSucceeded.contains(E.To.Ref) || LastSucceeded[E.To.Ref] < E.Hour);
			}
		}
	}
	std::printf("  %d successions and %d fallen factions\n", Heirs, Falls);
	EXPECT(kSanitized || (Falls > 20 && Heirs > 20));
}

TEST(EverybodyOnTheSpotBlamesTheSame)
{
	i32 Murders = 0, Wrong = 0, Compared = 0;
	for (u64 Seed = 1; Seed <= u64(Scaled(80, 10)); ++Seed)
	{
		World Of = MakeWorld(Seed + 9100, 80);
		const State& S = Of.Get();
		if (!S.Factions[0].Alive)
		{
			continue;
		}
		const i32 Player = Of.FindOrAddPlayer("p", "Robin"), At = S.Factions[0].Capital;
		const Id Victim = S.Factions[0].Leader;
		const DeedOutcome Murder = Of.Report({.Kind = DeedKind::KillPerson, .Player = Player, .Person = Victim, .Witnessed = false});
		REQUIRE(Murder.Result == DeedResult::Done);
		const std::vector<Rumour>& Said = S.Regions[size_t(At)].Rumours;
		const auto Story = std::find_if(Said.begin(), Said.end(), [&](const Rumour& R) { return R.Event == Murder.Event; });
		if (Story == Said.end())
		{
			continue;
		}
		const Actor Blamed = Story->Blamed;
		++Murders;
		Wrong += Blamed != Actor::OfPlayer(Player);
		for (const Person& P : S.People)
		{
			for (const Memory& M : P.Memories)
			{
				Compared += !P.Dead && M.Event == Murder.Event;
				EXPECT(P.Dead || M.Event != Murder.Event || M.About == Blamed);
			}
		}
		Of.Run(2 * kHoursPerDay); // the messenger arrives
		for (const Misbelief& M : S.Misbeliefs)
		{
			EXPECT(M.Event != Murder.Event || M.Faction != 0 || M.Blamed == Blamed);
		}
	}
	std::printf("  %d unseen murders, %d blamed on somebody else, %d relatives and friends asked\n", Murders, Wrong, Compared);
	EXPECT(kSanitized || (Wrong > 20 && Wrong < Murders && Compared > 20));
}

TEST(EvenWildRumoursStayWithinReason)
{
	i32 Stories = 0, Grown = 0;
	double Worst = 0;
	for (u64 Seed = 1; Seed <= u64(Scaled(16, 3)); ++Seed)
	{
		World Of = MakeWorld(Seed + 60, 0, 48, 8, {.RumourSpeed = 4, .RumourError = 4});
		for (i32 Day = 0; Day < 200; Day += 5)
		{
			Of.Run(5 * kHoursPerDay);
			for (const Region& R : Of.Get().Regions)
			{
				for (const Rumour& Story : R.Rumours)
				{
					const Event* Truth = Of.FindEvent(Story.Event);
					if (!Truth || Truth->Amount < 10)
					{
						continue;
					}
					++Stories;
					Grown += Story.Amount > Truth->Amount;
					Worst = std::max(Worst, double(Story.Amount) / double(Truth->Amount));
					EXPECT(Truth->Kind != EventKind::DiedOfAge || Story.Amount == Truth->Amount);
				}
			}
		}
	}
	std::printf("  %d of %d stories were exaggerated, the worst x%.1f\n", Grown, Stories, Worst);
	EXPECT(Grown * 3 > Stories);
	EXPECT(Worst > 2 && Worst <= 5);
}

TEST(AStoreFilledToTheBrimNeverUnmakesGoods)
{
	// Players can fill a store between any two steps, also just before a caravan unloads there.
	World Of = MakeWorld(4, 30, 24, 6, {.Trade = 4});
	const i32 Player = Of.FindOrAddPlayer("p", "Robin");
	Stock Before = Of.Get().Book.Made;
	i64 Fullest = 0;
	Of.AddHours(8 * kHoursPerDay);
	do
	{
		for (i32 R = 0; Of.Get().Phase == i32(Work::Parties) && R < 24; ++R)
		{
			const i64& Held = Of.Get().Regions[size_t(R)].Goods[size_t(Good::Materials)];
			while (Held < kMostGoods && Of.Report({.Kind = DeedKind::GiveGoods, .Player = Player, .Region = R, .What = Good::Materials,
											.Amount = std::min(kMostGoods - Held, kMostGoods / 1000)}).Result == DeedResult::Done)
			{
			}
			Fullest = std::max(Fullest, Held);
		}
		EXPECT(Of.Get().Book.Made[size_t(Good::Materials)] >= Before[size_t(Good::Materials)]);
		Before = Of.Get().Book.Made;
	} while (Of.StepOne());
	EXPECT(Fullest > kMostGoods); // a caravan did unload there
	EXPECT(IsConserved(Of));
	EXPECT(Of.Validate());
}

TEST(ThePlayerWhoWasAwayForLongestMakesRoom)
{
	World Of = MakeWorld(6, 30);
	for (i32 P = 0; P < kMaxPlayers; ++P)
	{
		REQUIRE(Of.FindOrAddPlayer("visitor " + std::to_string(P)) == P);
	}
	Of.Run(5 * kHoursPerDay);
	// Four who play now, among them the first ones ever seen.
	for (const i32 P : {0, 1, 2, 200})
	{
		EXPECT_EQ(Of.FindOrAddPlayer("visitor " + std::to_string(P)), P);
	}
	for (i32 New = 0; New < 100; ++New)
	{
		EXPECT(Of.FindOrAddPlayer("newcomer " + std::to_string(New)) != kNone);
	}
	for (const i32 P : {0, 1, 2, 200})
	{
		EXPECT_EQ(Of.FindPlayer("visitor " + std::to_string(P)), P);
	}
	EXPECT_EQ(Of.FindPlayer("visitor 3"), kNone);
	EXPECT(Of.Validate());
}

TEST(ExtremeTuningGivesAWorldThatLives)
{
	struct Case
	{
		const char* Name;
		Rules Tuning;
	};
	const Case Cases[] = {{"no trade", {.Trade = 0}}, {"hardly any trade", {.Trade = 0.02}}, {"no resistance", {.Resistance = 0}},
		{"nothing at all", {.Aggression = 0, .Trade = 0, .Calamities = 0, .Resistance = 0, .RumourSpeed = 0, .RumourError = 0}},
		{"everything", {.Aggression = 4, .Trade = 4, .Calamities = 4, .Resistance = 4, .RumourSpeed = 4, .RumourError = 4}},
		{"no trade, all calamities", {.Trade = 0, .Calamities = 4}}, {"war without fear", {.Aggression = 4, .Resistance = 0}}};
	const i32 Worlds = Scaled(4, 1), Days = Scaled(800, 300);
	for (const Case& One : Cases)
	{
		double People = 0;
		i32 Alive = 0;
		i64 Quiet = 0;
		for (i32 W = 0; W < Worlds; ++W)
		{
			World Of = MakeWorld(u64(W) + 1, 0, 24, 6, One.Tuning);
			const double Start = double(PeopleIn(Of));
			Of.Run(Days * kHoursPerDay);
			std::string Why = "valid";
			Of.Validate(&Why);
			EXPECT_EQ(Why, std::string("valid"));
			EXPECT(IsConserved(Of));
			People += double(PeopleIn(Of)) / Start / Worlds;
			Alive += AliveFactions(Of);
			Quiet = std::max(Quiet, Of.Get().Day() - Of.Get().Events.back().Hour / kHoursPerDay);
		}
		std::printf("  %-26s people x%.2f, %.1f factions, nothing new for at most %lld days\n", One.Name, People, double(Alive) / Worlds, static_cast<long long>(Quiet));
		EXPECT(People > 0.25 && People < 2); // without trade each place can only keep as many as its own land feeds
		EXPECT(Alive >= 2 * Worlds);
		EXPECT(Quiet < 60);
	}
}
