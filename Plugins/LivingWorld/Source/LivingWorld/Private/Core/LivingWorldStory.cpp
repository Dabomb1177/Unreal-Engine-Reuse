#include "Core/LivingWorldInternal.h"

#include <map>

namespace reuse::livingworld
{
const EventMeta& MetaOf(EventKind Kind)
{
	// Alone is used when the doer or the other side is missing.
	static constexpr EventMeta kMeta[] = {
		{450, 0, false, "{by} broke free of {to} and took {at} for its own, led by {who}", "{by} made its home at {at}, led by {who}"},
		{600, 0, false, "{by} rose again at {at} against {to}, led by {who}", "{by} rose again at {at}, led by {who}"},
		{800, -500, false, "{by} destroyed {to}, which held {regions} at its height", "{to} lost its last ground at {at}"},
		{750, -450, false, "{who} refused the succession and split {by} from {to}, taking {regions}", nullptr},
		{400, -260, false, "{n} people of {at} rose against {to} in the name of {by}", nullptr},
		{260, -60, false, "{by} put down the rising of {to} at {at}; {n} rebels fell", nullptr},
		{140, 0, false, nullptr, "{by} settled {at}"},
		{260, 0, false, nullptr, "{at} was abandoned; only {n} people stayed"},
		{180, 0, false, nullptr, "blight struck the fields of {at}, to last {n} days"},
		{360, 0, false, nullptr, "plague killed {n} people in {at}"},
		{320, 0, false, nullptr, "famine came to {at}, where {n} people live"},
		{120, 80, true, "{by} and {to} agreed to trade", nullptr},
		{280, 180, true, "{by} and {to} became allies", nullptr},
		{380, 50, true, "{by} and {to} made peace", nullptr},
		{190, 220, false, "{by} sent {n} measures of food to {to} at {at}", nullptr},
		{190, 60, false, "{by} paid {to} tribute worth {n} measures of food", nullptr},
		{150, -100, false, "{by} refused to pay tribute to {to}", nullptr},
		{560, -350, false, "{by} broke its word to {to}", nullptr},
		{420, -300, false, "{by} left its ally {to} to fight alone", nullptr},
		{560, -250, false, "{by} declared war on {to}", nullptr},
		{180, -170, false, "{by} raided {at} and took goods worth {n} measures of food from {to}", "{by} raided {at} and took goods worth {n} measures of food"},
		{110, -80, false, "{to} drove off raiders sent by {by} at {at}", "{at} drove off raiders sent by {by}"},
		{60, 0, false, nullptr, "robbers took goods worth {n} measures of food on the road at {at}"},
		{460, -260, false, "{by} took {at} from {to}, which had {n} defenders", "{by} took {at}, which had {n} defenders"},
		{260, -60, false, "{by} held {at} against {to}, who lost {n} soldiers", "{at} held out against {to}, who lost {n} soldiers"},
		{320, 0, false, nullptr, "{who} became the leader of {by}"},
		{140, 0, false, nullptr, "{who} died of old age at {at}"},
		{240, -120, false, "{who} was killed at {at} by {by}", nullptr},
		{430, -380, false, "{by} murdered {to} at {at}", nullptr},
		{240, -240, false, "{by} tried and failed to kill {to} at {at}", nullptr},
		{260, 0, false, "{by} offered a reward for the head of {to}", nullptr},
		{150, 200, false, "{by} brought {at} goods worth {n} measures of food", "{by} brought {at} goods worth {n} measures of food"},
		{150, -200, false, "{by} stole goods worth {n} measures of food from {to} at {at}", "{by} stole goods worth {n} measures of food at {at}"},
		{200, -220, false, "{by} killed {n} people of {to} at {at}", "{by} killed {n} people at {at}"},
		{480, -450, false, "{by} killed {to} at {at}", nullptr},
		{240, 260, false, "{by} saved the life of {to} at {at}", nullptr},
		{190, 180, false, "{by} made {at} safer for {to}", "{by} made {at} safer"},
		{240, 60, false, "{by} told {to} the truth", nullptr},
		{420, 150, false, "{by} brokered a peace for {to}", nullptr},
		{260, 0, false, "{by} declared {to} an outlaw", nullptr},
		{260, 0, false, "{by} named {to} a friend of its people", nullptr},
	};
	static_assert(std::size(kMeta) == size_t(EventKind::Count));
	return kMeta[size_t(Kind)];
}

namespace
{
std::string Capital(std::string Text)
{
	if (!Text.empty() && Text[0] >= 'a' && Text[0] <= 'z')
	{
		Text[0] = char(Text[0] - 'a' + 'A');
	}
	return Text;
}

/** For the middle of a sentence. */
std::string Uncapital(std::string Text)
{
	for (const char* Word : {"The ", "Blight ", "Plague ", "Famine ", "Robbers "})
	{
		if (Text.rfind(Word, 0) == 0)
		{
			Text[0] = char(Text[0] - 'A' + 'a');
			break;
		}
	}
	return Text;
}

/** Persons count as their faction; players stand for themselves. */
Actor SideActor(const State& S, Actor Who)
{
	return Who.Kind == ActorKind::Person ? Actor::OfFaction(SideOf(S, Who)) : Who;
}
}

// ------------------------------------------------------------------ telling

std::string World::NameOf(Actor Who) const
{
	switch (Who.Kind)
	{
	case ActorKind::Faction: return Who.Ref < S.Factions.size() ? S.Factions[Who.Ref].Name : "a forgotten people";
	case ActorKind::Player: return Who.Ref < S.Players.size() && !S.Players[Who.Ref].Name.empty() ? S.Players[Who.Ref].Name : "a stranger";
	case ActorKind::Person:
	{
		const Person* Found = FindPerson(Who.Ref);
		return Found ? Found->Name : "someone long dead";
	}
	default: return "nobody knows who";
	}
}

std::string World::Describe(const Event& What) const
{
	const EventMeta& Meta = MetaOf(What.Kind);
	const char* Text = What.By && What.To && Meta.Text ? Meta.Text : Meta.Alone ? Meta.Alone : Meta.Text;
	std::string Out;
	for (const char* At = Text; *At; ++At)
	{
		if (*At != '{')
		{
			Out += *At;
			continue;
		}
		const std::string_view Rest(At + 1);
		const std::string_view Token = Rest.substr(0, Rest.find('}'));
		At += Token.size() + 1;
		if (Token == "by")
		{
			Out += NameOf(What.By);
		}
		else if (Token == "to")
		{
			Out += NameOf(What.To);
		}
		else if (Token == "who")
		{
			Out += What.Person ? NameOf(Actor::OfPerson(What.Person)) : "someone whose name is lost";
		}
		else if (Token == "regions")
		{
			Out += std::to_string(What.Amount) + (What.Amount == 1 ? " region" : " regions");
		}
		else if (Token == "n")
		{
			Out += std::to_string(What.Amount);
		}
		else
		{
			Out += What.Region >= 0 && What.Region < RegionCount() ? S.Regions[size_t(What.Region)].Name : "an unknown place";
		}
	}
	return Capital(Out);
}

std::string World::Describe(const Rumour& What) const
{
	const Event* Truth = FindEvent(What.Event);
	if (!Truth)
	{
		return {};
	}
	Event Told = *Truth;
	Told.By = What.Blamed;
	Told.Amount = What.Amount;
	return (What.Hops == 0 ? "Everyone here knows that " : What.Hops < 3 ? "Travellers say that " : "There is a story from far away that ") + Uncapital(Describe(Told));
}

std::vector<Id> World::CausesOf(Id Wanted) const
{
	std::vector<Id> Found;
	if (FindEvent(Wanted))
	{
		Found.push_back(Wanted);
	}
	for (size_t At = 0; At < Found.size() && Found.size() < 64; ++At)
	{
		for (const Id Cause : FindEvent(Found[At])->Causes)
		{
			if (Cause && std::find(Found.begin(), Found.end(), Cause) == Found.end())
			{
				Found.push_back(Cause);
			}
		}
	}
	return Found;
}

std::string World::Explain(Id Wanted) const
{
	std::string Out;
	for (const Event* At = FindEvent(Wanted); At; At = At->Causes[0] ? FindEvent(At->Causes[0]) : nullptr)
	{
		Out += (Out.empty() ? "Day " : "\nbecause on day ") + std::to_string(At->Hour / kHoursPerDay) + ": " + Describe(*At) + ".";
	}
	return Out;
}

std::string World::TellHistory(i32 MaxEvents) const
{
	std::vector<const Event*> Chosen;
	for (const Event& E : S.Events)
	{
		Chosen.push_back(&E);
	}
	const size_t Most = std::min(Chosen.size(), size_t(std::max(MaxEvents, 0)));
	std::partial_sort(Chosen.begin(), Chosen.begin() + std::ptrdiff_t(Most), Chosen.end(),
		[](const Event* L, const Event* R) { return L->Weight != R->Weight ? L->Weight > R->Weight : L->Self < R->Self; });
	Chosen.resize(Most);
	std::sort(Chosen.begin(), Chosen.end(), [](const Event* L, const Event* R) { return L->Self < R->Self; });
	std::string Out;
	for (const Event* E : Chosen)
	{
		Out += "Day " + std::to_string(E->Hour / kHoursPerDay) + ": " + Describe(*E);
		if (const Event* Cause = FindEvent(E->Causes[0]))
		{
			Out += ", because on day " + std::to_string(Cause->Hour / kHoursPerDay) + " " + Uncapital(Describe(*Cause));
		}
		Out += ".\n";
	}
	const std::vector<Arc> Arcs = FindArcs();
	for (size_t A = 0; A < Arcs.size() && A < 8; ++A)
	{
		Out += (A == 0 ? "\nStories:\n" : "") + Arcs[A].Title + (Arcs[A].Ongoing ? " (not over yet)\n" : "\n");
	}
	return Out;
}

// ------------------------------------------------------------------ story arcs

std::vector<Arc> World::FindArcs() const
{
	std::vector<Arc> Arcs;
	const auto Key = [](Actor Who) { return u64(Who.Kind) << 32 | Who.Ref; };
	const auto Lives = [this](Actor Who) { return Who.Kind != ActorKind::Faction || S.Factions[Who.Ref].Alive; };
	const auto Recent = [this](const Event& E) { return S.Now - E.Hour < 60 * kHoursPerDay; };
	const auto Finish = [&](Arc& Story)
	{
		std::sort(Story.Events.begin(), Story.Events.end());
		Story.Events.erase(std::unique(Story.Events.begin(), Story.Events.end()), Story.Events.end());
		Story.Ongoing = Recent(*FindEvent(Story.Events.back())) && Lives(Story.Hero) && Lives(Story.Rival);
		Arcs.push_back(std::move(Story));
	};

	// Hostile deeds between every two sides, and which of them answer an earlier one.
	struct Quarrel
	{
		std::vector<const Event*> Deeds;
		std::vector<const Event*> Answers;
		Arc Revenge;
	};
	std::map<std::pair<u64, u64>, Quarrel> Quarrels;
	for (const Event& E : S.Events)
	{
		const Actor By = SideActor(S, E.By), To = SideActor(S, E.To);
		if (MetaOf(E.Kind).Feeling >= 0 || !By || !To || By == To)
		{
			continue;
		}
		Quarrel& Between_them = Quarrels[std::minmax(Key(By), Key(To))];
		Between_them.Deeds.push_back(&E);
		// Follow the causes back to something the other side did.
		const Event* Injury = nullptr;
		for (const Id Cause : CausesOf(E.Self))
		{
			const Event& Old = *FindEvent(Cause);
			if (Old.Self != E.Self && MetaOf(Old.Kind).Feeling < 0 && SideActor(S, Old.By) == To && SideActor(S, Old.To) == By && (!Injury || Old.Weight > Injury->Weight))
			{
				Injury = &Old;
			}
		}
		if (!Injury)
		{
			continue;
		}
		Between_them.Answers.push_back(&E);
		const bool bPersonal = E.By.Kind == ActorKind::Person || Injury->To.Kind == ActorKind::Person;
		const i32 Score = E.Weight + Injury->Weight + (bPersonal ? 300 : 0);
		if (E.Weight >= 200 && Injury->Weight >= 150 && Score > Between_them.Revenge.Score)
		{
			const bool bNamed = E.By.Kind == ActorKind::Person;
			Between_them.Revenge = {ArcKind::Revenge, bNamed ? E.By : By, To, {Injury->Self, E.Self}, false, Score,
				"The revenge of " + NameOf(bNamed ? E.By : By) + " on " + NameOf(bNamed && E.To.Kind == ActorKind::Person ? E.To : To)};
		}
	}
	for (auto& [Pair, Between_them] : Quarrels)
	{
		if (Between_them.Revenge.Score > 0)
		{
			Finish(Between_them.Revenge);
		}
		if (Between_them.Answers.size() < 2 || Between_them.Deeds.size() < 4)
		{
			continue;
		}
		Arc Feud{ArcKind::Feud, SideActor(S, Between_them.Deeds[0]->By), SideActor(S, Between_them.Deeds[0]->To), {}, false, 0, {}};
		std::vector<const Event*>& Deeds = Between_them.Deeds;
		std::stable_sort(Deeds.begin(), Deeds.end(), [](const Event* L, const Event* R) { return L->Weight > R->Weight; });
		for (size_t D = 0; D < Deeds.size() && D < 12; ++D)
		{
			Feud.Events.push_back(Deeds[D]->Self);
			Feud.Score += Deeds[D]->Weight / 4;
		}
		Feud.Score += i32(std::min<size_t>(Between_them.Answers.size(), 8)) * 60;
		Feud.Title = "The feud between " + NameOf(Feud.Hero) + " and " + NameOf(Feud.Rival);
		Finish(Feud);
	}

	// Factions that won land and lost it again.
	for (i32 F = 0; F < FactionCount(); ++F)
	{
		const Faction& Power = S.Factions[size_t(F)];
		const Actor Me = Actor::OfFaction(F);
		std::vector<const Event*> Gains, Losses;
		for (const Event& E : S.Events)
		{
			const bool bLand = E.Kind == EventKind::Conquest || E.Kind == EventKind::Founded || E.Kind == EventKind::Restored || E.Kind == EventKind::Splintered;
			if (E.By == Me && (bLand || E.Kind == EventKind::Settled))
			{
				Gains.push_back(&E);
			}
			else if (E.To == Me && (bLand || E.Kind == EventKind::Destroyed))
			{
				Losses.push_back(&E);
			}
		}
		if (Power.PeakRegions < 3 || Gains.size() < 2 || Losses.size() < 2 || (Power.Alive && Power.Regions * 2 > Power.PeakRegions) ||
			Gains[0]->Self > Losses.back()->Self)
		{
			continue;
		}
		Arc Story{ArcKind::RiseAndFall, Me, SideActor(S, Losses.back()->By), {Gains[0]->Self, Losses.back()->Self}, false, 300 + Power.PeakRegions * 60, {}};
		for (std::vector<const Event*>* List : {&Gains, &Losses})
		{
			std::stable_sort(List->begin(), List->end(), [](const Event* L, const Event* R) { return L->Weight > R->Weight; });
			for (size_t E = 0; E < List->size() && E < 5; ++E)
			{
				Story.Events.push_back((*List)[E]->Self);
			}
		}
		Story.Title = "The rise and fall of " + Power.Name;
		Finish(Story);
	}

	// Broken oaths and what came of them.
	for (const Event& E : S.Events)
	{
		if (E.Kind != EventKind::TreatyBroken && E.Kind != EventKind::AllyAbandoned)
		{
			continue;
		}
		Arc Story{ArcKind::Betrayal, SideActor(S, E.To), SideActor(S, E.By), {E.Self}, false, E.Weight, {}};
		std::vector<Id> Reached{E.Self};
		for (const Event& Later : S.Events)
		{
			const bool bFollows = std::any_of(Later.Causes.begin(), Later.Causes.end(), [&](Id C) { return C && std::binary_search(Reached.begin(), Reached.end(), C); });
			if (bFollows)
			{
				Reached.push_back(Later.Self);
				if (Later.Weight >= 250 && Story.Events.size() < 8)
				{
					Story.Events.push_back(Later.Self);
					Story.Score += Later.Weight / 5;
				}
			}
		}
		if (Story.Events.size() >= 3)
		{
			Story.Title = "How " + NameOf(Story.Rival) + " betrayed " + NameOf(Story.Hero);
			Finish(Story);
		}
	}
	std::stable_sort(Arcs.begin(), Arcs.end(), [](const Arc& L, const Arc& R) { return L.Score > R.Score; });
	return Arcs;
}

// ------------------------------------------------------------------ quests

std::vector<QuestSeed> World::FindQuests() const
{
	std::vector<QuestSeed> Quests;
	const auto Alive = [this](i32 F) { return F != kNone && S.Factions[size_t(F)].Alive; };
	const auto Offer = [&](QuestSeed New)
	{
		const Person* Giver = FindPerson(New.Giver);
		if (!Giver || Giver->Dead || !FindEvent(New.Motive))
		{
			return;
		}
		u64 Key = u64(New.Kind) + 1;
		for (const u64 Part : {u64(New.Giver), u64(New.Region + 1), u64(New.Against.Kind), u64(New.Against.Ref), u64(New.Party), u64(New.Motive)})
		{
			Key = Mix(Key * 31 + Part + 0x9e3779b97f4a7c15ull);
		}
		New.Key = Key;
		New.Stakes = std::clamp(New.Stakes, 0, 1000);
		New.Motivation = Giver->Name + " remembers: " + Describe(*FindEvent(New.Motive)) + ".";
		Quests.push_back(std::move(New));
	};
	const auto Name = [this](i32 R) { return S.Regions[size_t(R)].Name; };
	std::vector<Id> LastRobbery(S.Regions.size());
	std::vector<Id> Endings(S.Factions.size());
	for (const Event& E : S.Events)
	{
		if (E.Kind == EventKind::CaravanLost && S.Now - E.Hour < 60 * kHoursPerDay && E.Region != kNone)
		{
			LastRobbery[size_t(E.Region)] = E.Self;
		}
		if (E.Kind == EventKind::Destroyed && E.To.Kind == ActorKind::Faction)
		{
			Endings[E.To.Ref] = E.Self;
		}
	}

	for (i32 R = 0; R < RegionCount(); ++R)
	{
		const Region& Place = S.Regions[size_t(R)];
		if (!Alive(Place.Owner))
		{
			continue;
		}
		const double Daily = DailyNeed(Place, 0);
		const double FoodDays = double(Place.Goods[0]) / std::max(1.0, Daily);
		if (Place.Woe && (Place.Hunger > 150 || FoodDays < 5))
		{
			const i64 Starving = i64(double(Place.People) * 0.012 * std::max(Place.Hunger, 300) / 1000 * 30) + 1;
			Offer({.Kind = QuestKind::FeedTheHungry, .Giver = PickPerson(Place.Owner, Role::Steward), .Faction = Place.Owner, .Region = R, .Motive = Place.Woe,
				.Amount = i64(Daily * 10), .DeadlineHour = S.Now + 10 * kHoursPerDay, .Stakes = 250 + Place.Hunger,
				.Title = "Feed " + Place.Name,
				.Consequence = "About " + std::to_string(Starving) + " people of " + Place.Name + " may die within a month" +
					(Place.Unrest > 450 ? ", and the rest are close to revolt." : ".")});
		}
		if (Place.Danger > 480)
		{
			Offer({.Kind = QuestKind::ClearRoad, .Giver = PickPerson(Place.Owner, Role::Commander), .Faction = Place.Owner, .Region = R,
				.Motive = LastRobbery[size_t(R)] ? LastRobbery[size_t(R)] : Place.Woe, .Amount = Place.Danger, .Stakes = Place.Danger * 7 / 10,
				.Title = "Make " + Place.Name + " safe",
				.Consequence = "No caravan is safe at " + Place.Name + ", and its people pay for that."});
		}
	}
	std::vector<std::pair<const Party*, double>> Richest(S.Regions.size()); // one caravan for each dangerous place
	for (const Party& P : S.Parties)
	{
		if (P.Count == 0 || P.Returning)
		{
			continue;
		}
		const Region& Goal = S.Regions[size_t(P.Goal)];
		const i64 Arrives = P.ArriveHour + std::max(0, TravelHours(P.To, P.Goal));
		if (P.Kind == PartyKind::Army && P.Cause && Alive(Goal.Owner) && Goal.Owner != P.Owner)
		{
			const double Odds = WinChance(double(P.Soldiers), Defence(Goal));
			Offer({.Kind = QuestKind::TurnTheArmy, .Giver = PickPerson(Goal.Owner, Role::Commander), .Faction = Goal.Owner, .Region = P.Goal,
				.Against = Actor::OfFaction(P.Owner), .Party = P.Self, .Motive = P.Cause, .Amount = P.Soldiers, .DeadlineHour = Arrives,
				.Stakes = i32(1000 * Odds), .Title = "Stop the march on " + Goal.Name,
				.Consequence = std::to_string(P.Soldiers) + " soldiers of " + NameOf(Actor::OfFaction(P.Owner)) + " will reach " + Goal.Name +
					(Odds > 0.5 ? ", and it will probably fall." : ", and many will die on its walls.")});
		}
		const i32 Danger = std::max(S.Regions[size_t(P.From)].Danger, S.Regions[size_t(P.To)].Danger);
		if (P.Kind == PartyKind::Caravan && Alive(P.Owner) && Danger > 400)
		{
			const i32 Worse = S.Regions[size_t(P.From)].Danger > S.Regions[size_t(P.To)].Danger ? P.From : P.To;
			double Worth = 0;
			for (i32 G = 0; G < kGoods; ++G)
			{
				Worth += double(P.Cargo[size_t(G)]) * kBasePrice[G];
			}
			if (Worth > Richest[size_t(Worse)].second)
			{
				Richest[size_t(Worse)] = {&P, Worth};
			}
		}
	}
	for (i32 R = 0; R < RegionCount(); ++R)
	{
		if (const auto [Van, Worth] = Richest[size_t(R)]; Van)
		{
			Offer({.Kind = QuestKind::GuardCaravan, .Giver = PickPerson(Van->Owner, Role::Steward), .Faction = Van->Owner, .Region = R, .Party = Van->Self,
				.Motive = LastRobbery[size_t(R)], .Amount = i64(Worth), .DeadlineHour = Van->ArriveHour, .Stakes = S.Regions[size_t(R)].Danger / 2,
				.Title = "Guard a caravan from " + Name(Van->From) + " to " + Name(Van->To),
				.Consequence = "Goods worth " + std::to_string(i64(Worth)) + " measures of food, and " + std::to_string(Van->People) + " lives, are on a road where others were robbed."});
		}
	}
	for (const Person& P : S.People)
	{
		if (P.Dead)
		{
			continue;
		}
		for (const Memory& M : P.Memories)
		{
			const Person* Target = M.About.Kind == ActorKind::Person ? FindPerson(M.About.Ref) : nullptr;
			const bool bThere = Target ? !Target->Dead : M.About.Kind == ActorKind::Player || (M.About.Kind == ActorKind::Faction && Alive(i32(M.About.Ref)));
			if (M.Feeling < -400 && bThere)
			{
				Offer({.Kind = QuestKind::Avenge, .Giver = P.Self, .Faction = P.Faction, .Region = Target ? Target->Region : P.Region, .Against = M.About,
					.Motive = M.Event, .Stakes = -M.Feeling * 8 / 10, .Title = P.Name + " wants revenge on " + NameOf(M.About),
					.Consequence = "Without justice, " + P.Name + " may take it with their own hands."});
			}
		}
		if (P.Faction == kNone && P.Past != kNone && !Alive(P.Past))
		{
			for (i32 R = 0; R < RegionCount(); ++R)
			{
				const Region& Home = S.Regions[size_t(R)];
				if (Home.Homeland == P.Past && Home.Owner != kNone && Home.Unrest > 250)
				{
					Offer({.Kind = QuestKind::RestoreExile, .Giver = P.Self, .Faction = P.Past, .Region = R, .Against = Actor::OfFaction(Home.Owner),
						.Motive = Endings[size_t(P.Past)], .Amount = Home.People, .Stakes = Home.Unrest,
						.Title = "Bring " + P.Name + " home to " + Home.Name,
						.Consequence = "The people of " + Home.Name + " still think of themselves as " + NameOf(Actor::OfFaction(P.Past)) + "."});
					break;
				}
			}
		}
	}
	for (i32 One = 0; One < FactionCount(); ++One)
	{
		for (i32 Other = One + 1; Other < FactionCount(); ++Other)
		{
			const Pact& War = PactRef(One, Other);
			if (War.Kind == PactKind::War && War.Weary[0] + War.Weary[1] > 500)
			{
				const i32 Asks = War.Weary[0] >= War.Weary[1] ? One : Other;
				Offer({.Kind = QuestKind::MakePeace, .Giver = PickPerson(Asks, Role::Envoy), .Faction = Asks, .Region = S.Factions[size_t(Asks)].Capital,
					.Against = Actor::OfFaction(Asks == One ? Other : One), .Motive = War.Cause, .Stakes = (War.Weary[0] + War.Weary[1]) / 2,
					.Title = "End the war of " + NameOf(Actor::OfFaction(One)) + " and " + NameOf(Actor::OfFaction(Other)),
					.Consequence = "It has lasted " + std::to_string(S.Day() - War.Since) + " days, and both sides are tired of it."});
			}
		}
	}
	for (const Misbelief& M : S.Misbeliefs)
	{
		const i32 Accused = SideOf(S, M.Blamed);
		if (Alive(Accused) && Accused != M.Faction && M.Effect < -40)
		{
			Offer({.Kind = QuestKind::RevealTruth, .Giver = PickPerson(Accused, Role::Envoy), .Faction = Accused, .Region = S.Factions[size_t(M.Faction)].Capital,
				.Against = Actor::OfFaction(M.Faction), .Motive = M.Event, .Stakes = i32(-M.Effect * 2),
				.Title = "Clear the name of " + NameOf(Actor::OfFaction(Accused)),
				.Consequence = Capital(NameOf(Actor::OfFaction(M.Faction))) + " blames the wrong people, and may act on it."});
		}
	}
	std::stable_sort(Quests.begin(), Quests.end(), [](const QuestSeed& L, const QuestSeed& R) { return L.Stakes > R.Stakes; });
	return Quests;
}
}
