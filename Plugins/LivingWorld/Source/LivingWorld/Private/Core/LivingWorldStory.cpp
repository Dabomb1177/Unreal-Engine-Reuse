#include "Core/LivingWorldInternal.h"

#include <map>
#include <utility>

namespace reuse::livingworld
{
const EventMeta& MetaOf(EventKind Kind)
{
	static constexpr EventMeta kMeta[] = {
		{450, 0, false, "{by}[, led by {who},] broke free of {to} at {at}|{at} threw out {to} and became the seat of {by}[, led by {who}]", "{by} made a home at {at}[, led by {who}]"},
		{600, 0, false, "{by}[, led by {who},] rose again and took {at} back from {to}|{at} threw out {to}, and {by} rose again[, led by {who}]", "{by} rose again at {at}[, led by {who}]"},
		{800, -500, false, "{by} put an end to {to}[, who once held {more:region}]|{by} destroyed {to}[, who once held {more:region}]", "{at} was the last that was left of {to}"},
		{750, -450, false, "{who} refused the succession and split {by} from {to}, taking {n:region}|{who} broke with {to} over the succession and founded {by} with {n:region}", nullptr},
		{400, -260, false, "{n:rebel}[, led by {who},] rose against {to} at {at} in the name of {by}|{at} rose against {to}, and {n:rebel} took up arms for {by}", nullptr},
		{260, -60, false, "{by} put down the rising of {to} at {at}[, and {n:rebel} fell]", nullptr},
		{140, 0, false, nullptr, "{by} settled {at}|settlers of {by} made {at} their home"},
		{260, 0, false, nullptr, "{at} was abandoned[, and only {n:person} stayed]"},
		{180, 0, false, nullptr, "blight struck the fields of {at}|the harvest rotted in the fields of {at}"},
		{360, 0, false, nullptr, "plague killed {n:person} in {at}|a plague took {n:life} in {at}"},
		{320, 0, false, nullptr, "famine came to {at}[ and its {n:person}]"},
		{120, 80, true, "{by} and {to} agreed to trade", nullptr},
		{280, 180, true, "{by} and {to} became allies|{by} and {to} swore to defend each other", nullptr},
		{380, 50, true, "{by} and {to} made peace|{by} and {to} laid down their arms", nullptr},
		{190, 220, false, "{by} sent {n:measure} of food to {to} at {at}", nullptr},
		{190, 60, false, "{by} paid {to} tribute worth {n:measure} of food", nullptr},
		{150, -100, false, "{by} refused to pay tribute to {to}|{by} sent home the envoys who came for the tribute of {to}", nullptr},
		{560, -350, false, "{by} broke the {pact} with {to}", nullptr},
		{420, -300, false, "{by} left {to}, an ally, to fight alone|{by} did not come when {to}, an ally, called for help", nullptr},
		{560, -250, false, "{by} declared war on {to}|{by} went to war against {to}", nullptr},
		{180, -170, false, "{by} raided {at} and took goods worth {n:measure} of food from {to}|{by} plundered {at} and robbed {to} of goods worth {n:measure} of food",
			"{by} raided {at} and took goods worth {n:measure} of food"},
		{110, -80, false, "{by} sent raiders to {at}, but {to} drove them off", "{by} sent raiders to {at}, but the people drove them off"},
		{60, 0, false, nullptr, "robbers at {at} took goods worth {n:measure} of food from travellers"},
		{460, -260, false, "{by}[, led by {who},] took {at} from {to}[, beating {n:defender}]|{to} lost {at} to {by}[, led by {who}][, in spite of {n:defender}]",
			"{by}[, led by {who},] took {at}[, beating {n:defender}]"},
		{260, -60, false, "{by} held {at} against {to}[, who lost {n:soldier}]|{to} attacked {at}[ and lost {n:soldier}], but {by} held it", "{at} held out against {to}[, who lost {n:soldier}]"},
		{320, 0, false, nullptr, "{who} became the leader of {by}"},
		{140, 0, false, nullptr, "{to} died at {at}[, aged {n}]"},
		{240, -120, false, "{by} killed {to} at {at}|{to} died at {at} at the hands of {by}", "{to} was killed at {at}"},
		{430, -380, false, "{by} murdered {to} at {at}", nullptr},
		{240, -240, false, "{by} tried to kill {to} at {at} and failed|{by} made an attempt on the life of {to} at {at}", nullptr},
		{260, 0, false, "{by} put a price on the head of {to}", nullptr},
		{150, 200, false, "{by} brought {at} goods worth {n:measure} of food", "{by} brought {at} goods worth {n:measure} of food"},
		{150, -200, false, "{by} stole goods worth {n:measure} of food from {to} at {at}", "{by} stole goods worth {n:measure} of food at {at}"},
		{200, -220, false, "{by} killed {n:person} of {to} at {at}", "{by} killed {n:person} at {at}"},
		{480, -450, false, "{by} killed {to} at {at}", nullptr},
		{240, 260, false, "{by} saved the life of {to} at {at}", nullptr},
		{190, 180, false, "{by} made {at} safer for {to}", "{by} made {at} safer"},
		{240, 60, false, "{by} told {to} the truth", nullptr},
		{420, 150, false, "{by} brokered a peace for {to}", nullptr},
		{420, -350, false, "{by} called the people of {at} to arms against {to}", nullptr},
		{260, 0, false, "{by} declared {to} an outlaw", nullptr},
		{260, 0, false, "{by} honoured {to} as a friend", nullptr},
	};
	static_assert(std::size(kMeta) == size_t(EventKind::Count));
	return kMeta[size_t(Kind)];
}

namespace
{
constexpr const char* kGoodNames[] = {"food", "medicine", "building materials", "arms", "small comforts"};

/** Names keep their own first letter inside a sentence, except for "The". */
std::string Inside(std::string Name)
{
	if (Name.rfind("The ", 0) == 0)
	{
		Name[0] = 't';
	}
	return Name;
}

std::string Capital(std::string Text)
{
	if (!Text.empty() && Text[0] >= 'a' && Text[0] <= 'z')
	{
		Text[0] = char(Text[0] - 'a' + 'A');
	}
	return Text;
}

std::string Count(i64 Number, const std::string& Thing)
{
	return std::to_string(Number) + " " + (Number == 1 ? Thing : Thing == "person" ? "people" : Thing == "life" ? "lives" : Thing + "s");
}

/** "a", "a and b", "a, b and c" */
std::string List(const std::vector<std::string>& All)
{
	std::string Out;
	for (size_t K = 0; K < All.size(); ++K)
	{
		Out += (K == 0 ? "" : K + 1 == All.size() ? " and " : ", ") + All[K];
	}
	return Out;
}

i64 DayOf(const Event& What) { return What.Hour / kHoursPerDay; }

/** "on day 12 this happened", or "that day this happened" if it was the same day as something else. */
std::string OnDay(const Event& What, const std::string& Told, const Event* Same = nullptr)
{
	const std::string When = Same && DayOf(*Same) == DayOf(What) ? "that day" : "on day " + std::to_string(DayOf(What));
	return When + (Told[0] >= '0' && Told[0] <= '9' ? ", " : " ") + Told;
}

/** The sides on that day. Persons count as their faction; players stand for themselves. */
Actor DoerOf(const Event& What) { return What.By.Kind == ActorKind::Person ? Actor::OfFaction(What.Sides[0]) : What.By; }
Actor VictimOf(const Event& What) { return What.To.Kind == ActorKind::Person ? Actor::OfFaction(What.Sides[1]) : What.To; }

bool IsDefence(EventKind Kind) { return Kind == EventKind::AssaultRepelled || Kind == EventKind::RebellionCrushed; }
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
	default: return "somebody";
	}
}

/** One side of an event. Persons are introduced with what they were on that day. */
std::string World::TellActor(const Event& What, bool bDoer) const
{
	const Actor Who = bDoer ? What.By : What.To;
	const Person* Somebody = Who.Kind == ActorKind::Person ? FindPerson(Who.Ref) : nullptr;
	const i32 Side = What.Sides[bDoer ? 0 : 1];
	if (!Somebody || Side == kNone)
	{
		return Inside(NameOf(Who));
	}
	const bool bLed = Somebody->Job == Role::Leader && Somebody->Death == What.Self;
	return Somebody->Name + (bLed ? ", leader of " : " of ") + Inside(S.Factions[size_t(Side)].Name) + (bLed ? "," : "");
}

/** As a clause that can stand inside a sentence. In short: without what is in [ ]. */
std::string World::Tell(const Event& What, bool bShort) const
{
	const EventMeta& Meta = MetaOf(What.Kind);
	std::string_view Text = Meta.Text && ((What.By && What.To) || !Meta.Alone) ? Meta.Text : Meta.Alone;
	for (auto Skip = What.By || !What.Secret ? Mix(What.Self) % u64(1 + std::count(Text.begin(), Text.end(), '|')) : 0; Skip > 0; --Skip)
	{
		Text.remove_prefix(Text.find('|') + 1);
	}
	Text = Text.substr(0, Text.find('|'));

	std::string Out;
	size_t Kept = 0; // of Out, if what is in [ ] is left out
	bool bMissing = false;
	for (size_t At = 0; At < Text.size(); ++At)
	{
		if (Text[At] == '[')
		{
			Kept = Out.size();
			bMissing = bShort;
		}
		else if (Text[At] == ']')
		{
			Out.resize(bMissing ? Kept : Out.size());
		}
		else if (Text[At] != '{')
		{
			Out += Text[At];
		}
		else
		{
			const std::string_view Token = Text.substr(At + 1, Text.find('}', At) - At - 1);
			const std::string_view Name = Token.substr(0, Token.find(':'));
			At += Token.size() + 1;
			if (Name == "by" || Name == "to")
			{
				Out += TellActor(What, Name == "by");
			}
			else if (Name == "who")
			{
				Out += What.Person ? NameOf(Actor::OfPerson(What.Person)) : "somebody";
				bMissing |= !What.Person;
			}
			else if (Name == "at")
			{
				Out += What.Region >= 0 && What.Region < RegionCount() ? S.Regions[size_t(What.Region)].Name : "an unknown place";
			}
			else if (Name == "pact")
			{
				const auto Was = [&](EventKind Kind) { return std::any_of(What.Causes.begin(), What.Causes.end(), [&](Id C) { const Event* E = FindEvent(C); return E && E->Kind == Kind; }); };
				Out += Was(EventKind::Alliance) ? "alliance" : Was(EventKind::PeaceMade) ? "peace" : "treaty";
			}
			else
			{
				Out += Name.size() < Token.size() ? Count(What.Amount, std::string(Token.substr(Name.size() + 1))) : std::to_string(What.Amount);
				bMissing |= What.Amount < (Name == "more" ? 2 : 1);
			}
		}
	}
	if (Out.ends_with(','))
	{
		Out.pop_back(); // after somebody who was introduced
	}
	return Out;
}

std::string World::Describe(const Event& What) const { return Capital(Tell(What)); }

/** The event as somebody tells it who blames this side for it. */
std::string World::Tell(const Event& What, Actor Blamed, i64 Amount) const
{
	Event Told = What;
	Told.Amount = Amount;
	if (Blamed != What.By)
	{
		Told.By = Blamed;
		Told.Sides[0] = SideOf(S, Blamed);
		Told.Person = What.To == Actor::OfPerson(What.Person) ? What.Person : 0; // the one who really led it is not known
	}
	return Tell(Told);
}

std::string World::Describe(const Rumour& What) const
{
	const Event* Truth = FindEvent(What.Event);
	if (!Truth)
	{
		return {};
	}
	static constexpr const char* kStart[3][3] = {
		{"Everyone here knows that ", "People here talk of nothing else: ", "It is certain that "},
		{"Travellers say that ", "Word has come that ", "The traders have heard that "},
		{"There is a story from far away that ", "They say in distant places that ", "Somebody has heard from somebody that "},
	};
	const size_t Way = size_t(Mix(What.Event + 7) % 3);
	const std::string Start = What.Hops == 0 && Truth->Secret ? "Nobody saw it, but people here are sure that " : kStart[What.Hops == 0 ? 0 : What.Hops < 3 ? 1 : 2][Way];
	return Start + Tell(*Truth, What.Blamed, What.Amount);
}

/** The end of the sentence about an event: why it happened. Told is the cause given for the event before it, and then for this one. */
std::string World::TellReason(const Event& What, Id& Told) const
{
	const Id Before = std::exchange(Told, 0);
	const Event* Cause = FindEvent(What.Causes[0]);
	const Event* Second = FindEvent(What.Causes[1]);
	const bool bHostile = MetaOf(What.Kind).Feeling < 0;
	std::string Out;
	if (What.Kind == EventKind::WarDeclared)
	{
		if (Cause && Cause->Kind == EventKind::TreatyBroken)
		{
			const Event* Treaty = nullptr;
			for (const Id Old : Cause->Causes)
			{
				const Event* Found = FindEvent(Old);
				Treaty = Found && MetaOf(Found->Kind).Mutual ? Found : Treaty;
			}
			Out = !Treaty ? ", breaking the treaty between them"
				: std::string(", breaking the ") + (Treaty->Kind == EventKind::Alliance ? "alliance" : "peace") + " of day " + std::to_string(DayOf(*Treaty));
			Cause = Second;
		}
		else if (Cause && Second && Cause->Kind == EventKind::WarDeclared && Cause->By == What.To && Second->Kind == EventKind::Alliance)
		{
			return " in defence of " + TellActor(*Cause, false);
		}
		if (!Cause)
		{
			return Out.empty() ? What.Self % 2 ? ", hoping for more land" : ", without giving a reason" : Out;
		}
	}
	if (!Cause)
	{
		return Out;
	}
	if ((What.Kind == EventKind::WarDeclared || What.Kind == EventKind::Raid) && Cause->Kind == EventKind::AssaultRepelled && Cause->To == What.By && Cause->By == What.To)
	{
		return Out + ", to make up for the defeat at " + S.Regions[size_t(Cause->Region)].Name + " on day " + std::to_string(DayOf(*Cause));
	}
	const auto Between = [](const Event& E, Actor One, Actor Other) { return (E.By == One && E.To == Other) || (E.By == Other && E.To == One); };
	switch (What.Kind)
	{
	case EventKind::PeaceMade:
		if (Cause->Kind == EventKind::WarDeclared)
		{
			return " after " + Count(std::max<i64>(1, DayOf(What) - DayOf(*Cause)), "day") + " of war";
		}
		return Cause->Kind == EventKind::PlayerMediated ? " with the help of " + TellActor(*Cause, true) : "";
	case EventKind::Aid: return ", where people were hungry";
	case EventKind::RaidRepelled:
	case EventKind::AssaultRepelled:
	case EventKind::RebellionCrushed:
	case EventKind::AllyAbandoned: return {};
	case EventKind::Raid:
	case EventKind::Conquest:
		if (Cause->Kind == EventKind::WarDeclared && Between(*Cause, What.By, What.To))
		{
			return {}; // the war has been told
		}
		break;
	case EventKind::Splintered:
		if (Cause->Kind == EventKind::Succession)
		{
			return ", when " + Tell(*Cause);
		}
		break;
	case EventKind::Alliance:
		if (const Actor Threat = DoerOf(*Cause); Threat && MetaOf(Cause->Kind).Feeling < 0 && Threat != What.By && Threat != What.To)
		{
			Out = " against " + (What.Mistaken ? "the wrong enemy" : Inside(NameOf(Threat)));
		}
		break;
	case EventKind::Murdered:
	case EventKind::AttemptFailed:
	case EventKind::BountyPlaced:
		if (Cause->To.Kind == ActorKind::Person && FindPerson(Cause->To.Ref) && FindPerson(Cause->To.Ref)->Death == Cause->Self && !What.Mistaken)
		{
			return " to avenge " + NameOf(Cause->To) + ", who was killed at " + (Cause->Region == kNone ? "an unknown place" : S.Regions[size_t(Cause->Region)].Name) + " on day " +
				std::to_string(DayOf(*Cause));
		}
		break;
	default: break;
	}
	Told = Cause->Self;
	if (Before == Told)
	{
		return Out + ", for the same reason";
	}
	if (What.Mistaken && bHostile)
	{
		Event Believed = *Cause;
		Believed.By = VictimOf(What);
		Believed.Sides[0] = What.Sides[1];
		return Out + ", in the false belief that " + OnDay(*Cause, Tell(Believed, true), &What);
	}
	return Out + (bHostile && !Cause->By && What.Kind != EventKind::Rebellion ? " out of need: " : ", because ") + OnDay(*Cause, Tell(*Cause, true), &What);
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
	const Event* Effect = nullptr;
	for (const Event* At = FindEvent(Wanted); At; Effect = At, At = FindEvent(At->Causes[0]))
	{
		if (Effect && MetaOf(At->Kind).Mutual && (Effect->Kind == EventKind::TreatyBroken || Effect->Kind == EventKind::AllyAbandoned))
		{
			break; // the treaty is what was broken, not why
		}
		const bool bWrong = Effect && Effect->Mistaken && MetaOf(Effect->Kind).Feeling < 0;
		const std::string When = "day " + std::to_string(DayOf(*At)) + ": ";
		Out += !Effect ? Capital(When) + Describe(*At)
			: bWrong   ? "\nin the false belief that " + Inside(NameOf(VictimOf(*Effect))) + " had done this on " + When + Tell(*At)
					   : "\nbecause on " + When + Tell(*At);
		Out += ".";
	}
	return Out;
}

std::string World::TellHistory(i32 MaxEvents) const
{
	// What follows at once from something is told together with it.
	struct Line
	{
		const Event* Main;
		std::vector<const Event*> Dead, Again;
		const Event* Ended = nullptr;
		const Event* Heir = nullptr;
		const Event* Fled = nullptr;
		bool bWar = false;
		i32 Weight = 0;
	};
	std::vector<Line> Lines;
	std::vector<size_t> LineOf(S.Events.size(), size_t(-1));
	std::vector<std::string> First;
	for (size_t E = 0; E < S.Events.size(); ++E)
	{
		const Event& Now = S.Events[E];
		if (Now.Hour == 0 && Now.Kind == EventKind::Founded)
		{
			First.push_back(Inside(NameOf(Now.By)) + " at " + S.Regions[size_t(Now.Region)].Name + (Now.Person ? " under " + NameOf(Actor::OfPerson(Now.Person)) : ""));
			continue;
		}
		if (Now.Kind == EventKind::TreatyBroken && E + 1 < S.Events.size() && S.Events[E + 1].Kind == EventKind::WarDeclared && S.Events[E + 1].Causes[0] == Now.Self)
		{
			continue;
		}
		const Event* Cause = FindEvent(Now.Causes[0]);
		const size_t Before = Cause ? LineOf[size_t(Cause - S.Events.data())] : size_t(-1);
		size_t Into = size_t(-1);
		if (Before != size_t(-1) && Cause->Hour == Now.Hour)
		{
			Line& Same = Lines[Before];
			Into = Before;
			if (Now.Kind == EventKind::FellInBattle && Now.Region == Same.Main->Region)
			{
				Same.Dead.push_back(&Now);
			}
			else if (Now.Kind == EventKind::Destroyed && !Same.Ended)
			{
				Same.Ended = &Now;
			}
			else if (Now.Kind == EventKind::Exodus && !Same.Fled)
			{
				Same.Fled = &Now;
			}
			else if (Now.Kind == EventKind::Succession && !Same.Heir)
			{
				Same.Heir = &Now;
			}
			else if (Now.Kind == EventKind::WarDeclared && Cause->Kind == EventKind::Splintered)
			{
				Same.bWar = true;
			}
			else
			{
				Into = size_t(-1);
			}
		}
		// Attacks and gifts that come again and again are told once.
		if (Now.Kind == EventKind::Raid || Now.Kind == EventKind::RaidRepelled || Now.Kind == EventKind::AssaultRepelled || Now.Kind == EventKind::Aid)
		{
			for (size_t L = Lines.size(); L > 0 && Into == size_t(-1); --L)
			{
				const Event& Old = *Lines[L - 1].Main;
				const Event& Last = Lines[L - 1].Again.empty() ? Old : *Lines[L - 1].Again.back();
				if (Now.Hour - Last.Hour > 60 * kHoursPerDay && Now.Hour - Old.Hour > 60 * kHoursPerDay)
				{
					continue;
				}
				if (Old.Kind == Now.Kind && Old.By == Now.By && Old.To == Now.To && Old.Region == Now.Region)
				{
					Into = L - 1;
					Lines[Into].Again.push_back(&Now);
				}
			}
		}
		if (Into == size_t(-1))
		{
			Into = Lines.size();
			Lines.emplace_back().Main = &Now;
		}
		LineOf[E] = Into;
		// A second war between the same two makes no sense to anybody who was not told of the peace.
		Lines[Into].Weight = std::max(Lines[Into].Weight, Now.Kind == EventKind::PeaceMade ? MetaOf(EventKind::WarDeclared).Weight : Now.Weight);
	}
	std::vector<Id> Mattered;
	for (const Event& E : S.Events)
	{
		Mattered.insert(Mattered.end(), E.Causes.begin(), E.Causes.end());
	}
	std::sort(Mattered.begin(), Mattered.end());
	std::vector<size_t> Order;
	for (size_t L = 0; L < Lines.size(); ++L)
	{
		// Everyday life is no history.
		const Event& Main = *Lines[L].Main;
		const bool bIdle = (Main.Kind == EventKind::DiedOfAge && !Lines[L].Heir) ||
			(Main.Kind == EventKind::Blight && !std::binary_search(Mattered.begin(), Mattered.end(), Main.Self));
		if (Lines[L].Weight > 80 && !bIdle)
		{
			Order.push_back(L);
		}
	}
	const size_t Most = std::min(Order.size(), size_t(std::max(MaxEvents, 0)));
	std::partial_sort(Order.begin(), Order.begin() + std::ptrdiff_t(Most), Order.end(),
		[&](size_t L, size_t R) { return Lines[L].Weight != Lines[R].Weight ? Lines[L].Weight > Lines[R].Weight : L < R; });
	Order.resize(Most);
	std::sort(Order.begin(), Order.end());

	std::string Out;
	if (!First.empty() && MaxEvents > 0)
	{
		Out = "In the beginning there " + std::string(First.size() == 1 ? "was " : "were ") + List(First) + ".\n";
	}
	Id Told = 0;
	std::vector<Id> Commanders(S.Factions.size());
	for (const size_t L : Order)
	{
		const Line& Now = Lines[L];
		Event Main = *Now.Main;
		if (Main.Kind == EventKind::Conquest && Main.Sides[0] != kNone && Main.Person)
		{
			Id& Last = Commanders[size_t(Main.Sides[0])]; // is named only when somebody else took over
			Main.Person = Last == Main.Person ? 0 : Main.Person;
			Last = Now.Main->Person;
		}
		Out += "Day " + std::to_string(DayOf(Main)) + ": " + Describe(Main) + TellReason(Main, Told) + ".";
		if (const size_t Times = Now.Again.size(); Times > 0)
		{
			const bool bAid = Now.Main->Kind == EventKind::Aid;
			const std::string What = bAid ? "gift" : Now.Main->Kind == EventKind::Raid ? "raid" : "attack", Verb = bAid || Now.Main->Kind == EventKind::Raid ? " followed" : " failed";
			const std::string Last = "day " + std::to_string(DayOf(*Now.Again.back()));
			Out += Times == 1 ? " Another " + What + Verb + " on " + Last + "." : " " + Count(i64(Times), "more " + What) + Verb + ", the last on " + Last + ".";
		}
		if (Now.Fled)
		{
			Out += " Its people fled" + (Now.Fled->Amount > 0 ? ", and only " + Count(Now.Fled->Amount, "person") + " stayed." : std::string("."));
		}
		if (!Now.Dead.empty())
		{
			std::vector<std::string> Names;
			for (const Event* Death : Now.Dead)
			{
				Names.push_back(NameOf(Death->To));
			}
			Out += " " + List(Names) + (Now.Main->Kind == EventKind::AttemptFailed ? " did not survive it." : " died there.");
		}
		if (Now.Heir)
		{
			const Event* Death = FindEvent(Now.Heir->Causes[0]);
			Out += " " + NameOf(Actor::OfPerson(Now.Heir->Person)) + " followed " +
				(Death && Death != Now.Main ? NameOf(Death->To) + " as leader of " + Inside(NameOf(Now.Heir->By)) : "as leader") + ".";
		}
		if (Now.Ended)
		{
			Out += " That was the end of " + Inside(NameOf(Now.Ended->To)) + (Now.Ended->Amount > 1 ? ", who once held " + Count(Now.Ended->Amount, "region") : "") + ".";
		}
		Out += Now.bWar ? " It came to war at once.\n" : "\n";
	}
	const std::vector<Arc> Arcs = FindArcs();
	for (size_t A = 0; A < Arcs.size() && A < 8; ++A)
	{
		const Event& Start = *FindEvent(Arcs[A].Events.front());
		const Event& End = *FindEvent(Arcs[A].Events.back());
		Out += (A == 0 ? "\nStories:\n" : "") + Arcs[A].Title + ". " + Capital(OnDay(Start, Tell(Start, true))) + ", and " + OnDay(End, Tell(End, true), &Start) +
			(Arcs[A].Ongoing ? ". It is not over yet.\n" : ".\n");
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
		const Actor By = DoerOf(E), To = VictimOf(E);
		if (MetaOf(E.Kind).Feeling >= 0 || !By || !To || By == To)
		{
			continue;
		}
		Quarrel& Between_them = Quarrels[std::minmax(Key(By), Key(To))];
		Between_them.Deeds.push_back(&E);
		if (IsDefence(E.Kind) || E.Mistaken)
		{
			continue; // who only defends themselves, or hits the wrong side, does not pay anything back
		}
		// Follow the causes back to something the other side did.
		const Event* Injury = nullptr;
		for (const Id Cause : CausesOf(E.Self))
		{
			const Event& Old = *FindEvent(Cause);
			if (Old.Self != E.Self && MetaOf(Old.Kind).Feeling < 0 && DoerOf(Old) == To && VictimOf(Old) == By && !IsDefence(Old.Kind) && (!Injury || Old.Weight > Injury->Weight))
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
				"The revenge of " + Inside(NameOf(bNamed ? E.By : By)) + " on " + Inside(NameOf(bNamed && E.To.Kind == ActorKind::Person ? E.To : To))};
		}
	}
	for (auto& [Pair, Between_them] : Quarrels)
	{
		const bool bFeud = Between_them.Answers.size() >= 2 && Between_them.Deeds.size() >= 4;
		if (Between_them.Revenge.Score > 0 && (!bFeud || Between_them.Revenge.Hero.Kind == ActorKind::Person)) // or else the feud tells the same story
		{
			Finish(Between_them.Revenge);
		}
		if (!bFeud)
		{
			continue;
		}
		Arc Feud{ArcKind::Feud, DoerOf(*Between_them.Deeds[0]), VictimOf(*Between_them.Deeds[0]), {}, false, 0, {}};
		std::vector<const Event*>& Deeds = Between_them.Deeds;
		std::stable_sort(Deeds.begin(), Deeds.end(), [](const Event* L, const Event* R) { return L->Weight > R->Weight; });
		std::map<std::tuple<u64, EventKind, i32>, i32> Times;
		for (size_t D = 0; D < Deeds.size() && Feud.Events.size() < 12; ++D)
		{
			if (++Times[{Key(DoerOf(*Deeds[D])), Deeds[D]->Kind, Deeds[D]->Region}] > 2)
			{
				continue; // one more raid on the same place adds nothing
			}
			Feud.Events.push_back(Deeds[D]->Self);
			Feud.Score += Deeds[D]->Weight / 4;
		}
		Feud.Score += i32(std::min<size_t>(Between_them.Answers.size(), 8)) * 60;
		Feud.Title = "The feud between " + Inside(NameOf(Feud.Hero)) + " and " + Inside(NameOf(Feud.Rival));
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
		if (Power.PeakRegions < 4 || Gains.size() < 2 || Losses.size() < 2 || (Power.Alive && Power.Regions * 2 > Power.PeakRegions) ||
			Gains[0]->Self > Losses.back()->Self)
		{
			continue;
		}
		Arc Story{ArcKind::RiseAndFall, Me, DoerOf(*Losses.back()), {Gains[0]->Self, Losses.back()->Self}, false, 300 + Power.PeakRegions * 60, {}};
		for (std::vector<const Event*>* List : {&Gains, &Losses})
		{
			std::stable_sort(List->begin(), List->end(), [](const Event* L, const Event* R) { return L->Weight > R->Weight; });
			for (size_t E = 0; E < List->size() && E < 5; ++E)
			{
				Story.Events.push_back((*List)[E]->Self);
			}
		}
		Story.Title = "The rise and fall of " + Inside(Power.Name);
		Finish(Story);
	}

	// Broken oaths and what came of them.
	for (const Event& E : S.Events)
	{
		if (E.Kind != EventKind::TreatyBroken && E.Kind != EventKind::AllyAbandoned)
		{
			continue;
		}
		Arc Story{ArcKind::Betrayal, VictimOf(E), DoerOf(E), {E.Self}, false, E.Weight, {}};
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
			Story.Title = "How " + Inside(NameOf(Story.Rival)) + " betrayed " + Inside(NameOf(Story.Hero));
			const auto Same = std::find_if(Arcs.begin(), Arcs.end(), [&Story](const Arc& A) { return A.Title == Story.Title; });
			if (Same == Arcs.end())
			{
				Finish(Story);
			}
			else if (Same->Score < Story.Score)
			{
				Arcs.erase(Same); // the worse of two betrayals is the one that is told
				Finish(Story);
			}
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
	const auto Call = [this](i32 F) { return Inside(NameOf(Actor::OfFaction(F))); };
	const auto Name = [this](i32 R) { return S.Regions[size_t(R)].Name; };
	const auto InDays = [this](i64 Hour) { const i64 Days = (Hour - S.Now + kHoursPerDay - 1) / kHoursPerDay; return Days > 0 ? "in " + Count(Days, "day") : std::string("at any moment"); };
	// Whom a faction blames. Somebody who has not heard of it says what is said on the spot.
	const auto BlamedBy = [this](i32 F, const Event& What)
	{
		const auto Wrong = std::find_if(S.Misbeliefs.begin(), S.Misbeliefs.end(), [&](const Misbelief& M) { return M.Faction == F && M.Event == What.Self; });
		return Wrong != S.Misbeliefs.end() ? Wrong->Blamed : F != kNone && (What.HeardBy >> F & 1) ? What.By : What.Blamed;
	};
	/** Before is followed by "day 12, when this happened" or "on day 12 this happened", as the giver believes it. */
	const auto Offer = [&](QuestSeed New, const std::string& Before, const Actor* Blamed = nullptr, bool bWhen = true)
	{
		const Person* Giver = FindPerson(New.Giver);
		const Event* Motive = FindEvent(New.Motive);
		if (!Giver || Giver->Dead || !Motive)
		{
			return;
		}
		// What belongs to a place or to people on the road stays the same quest when one more thing happens there.
		const bool bOfPlace = New.Kind == QuestKind::FeedTheHungry || New.Kind == QuestKind::ClearRoad || New.Kind == QuestKind::GuardCaravan;
		u64 Key = u64(New.Kind) + 1;
		for (const u64 Part : {u64(New.Giver), u64(New.Region + 1), u64(New.Against.Kind), u64(New.Against.Ref), u64(New.Party), bOfPlace ? 0 : u64(New.Motive)})
		{
			Key = Mix(Key * 31 + Part + 0x9e3779b97f4a7c15ull);
		}
		New.Key = Key;
		New.Stakes = std::clamp(New.Stakes, 0, 1000);
		const i32 Side = Giver->Faction != kNone ? Giver->Faction : Giver->Past;
		static constexpr const char* kJobs[] = {"leader", "commander", "envoy", "steward"};
		const std::string Happened = Tell(*Motive, Blamed ? *Blamed : BlamedBy(Side, *Motive), Motive->Amount);
		New.Motivation = Giver->Name + (Side == kNone ? "" : std::string(", ") + (Giver->Faction == kNone ? "exile" : kJobs[size_t(Giver->Job)]) + " of " + Call(Side) + ",") + " " +
			Before + (bWhen ? "day " + std::to_string(DayOf(*Motive)) + ", when " + Happened : OnDay(*Motive, Happened)) + ".";
		Quests.push_back(std::move(New));
	};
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
		if (Place.Woe && (FoodDays < 5 || (Place.Hunger > 150 && FoodDays < 10)))
		{
			const i64 Starving = i64(double(Place.People) * 0.012 * std::max(Place.Hunger, 300) / 1000 * 30) + 1;
			Offer({.Kind = QuestKind::FeedTheHungry, .Giver = PickPerson(Place.Owner, Role::Steward), .Faction = Place.Owner, .Region = R, .Motive = Place.Woe,
				.Amount = i64(Daily * 10), .Stakes = 250 + Place.Hunger, .Title = "Feed " + Place.Name,
				.Consequence = (FoodDays < 1 ? "There is nothing left to eat in " + Place.Name : "The food in " + Place.Name + " will last for " + Count(i64(FoodDays), "day")) + ". Without help about " +
					Count(Starving, "person") + " may die within a month" + (Place.Unrest > 450 ? ", and the rest are close to revolt." : ".")},
				"cannot feed the people of " + Place.Name + ". It has been bad since ");
		}
		if (Place.Danger > 480)
		{
			const bool bRobbed = LastRobbery[size_t(R)] != 0;
			const double Dear = PriceAt(Place, 1) / kBasePrice[1];
			Offer({.Kind = QuestKind::ClearRoad, .Giver = PickPerson(Place.Owner, Role::Commander), .Faction = Place.Owner, .Region = R,
				.Motive = bRobbed ? LastRobbery[size_t(R)] : Place.Woe, .Amount = Place.Danger, .Stakes = Place.Danger * 7 / 10,
				.Title = "Make " + Place.Name + " safe",
				.Consequence = "Every caravan that passes " + Place.Name + " may be robbed" +
					(Dear >= 2 ? ", and medicine already costs " + std::to_string(i32(Dear)) + " times what it should." : ", and traders will begin to stay away.")},
				bRobbed ? "wants the roads around " + Place.Name + " cleared: " : "says that " + Place.Name + " has not been safe since ", nullptr, !bRobbed);
		}
	}
	std::vector<std::pair<const Party*, double>> Richest(S.Regions.size()); // one caravan for each dangerous place
	for (const Party& P : S.Parties)
	{
		const Region& Goal = S.Regions[size_t(P.Goal)];
		const i64 Arrives = P.ArriveHour + std::max(0, TravelHours(P.To, P.Goal));
		if (P.Count == 0 || P.Returning || Arrives <= S.Now) // far from players an arrival is dealt with at the end of the day
		{
			continue;
		}
		if (P.Kind == PartyKind::Army && P.Cause && Alive(Goal.Owner) && Goal.Owner != P.Owner)
		{
			const double Odds = WinChance(double(P.Soldiers), Defence(Goal));
			Offer({.Kind = QuestKind::TurnTheArmy, .Giver = PickPerson(Goal.Owner, Role::Commander), .Faction = Goal.Owner, .Region = P.Goal,
				.Against = Actor::OfFaction(P.Owner), .Target = P.Commander, .Party = P.Self, .Motive = P.Cause, .Amount = P.Soldiers, .DeadlineHour = Arrives,
				.Stakes = i32(1000 * Odds), .Title = "Stop the march on " + Goal.Name,
				.Consequence = Count(P.Soldiers, "soldier") + " of " + Call(P.Owner) + (P.Commander ? ", led by " + NameOf(Actor::OfPerson(P.Commander)) + "," : "") + " will reach " +
					Goal.Name + " " + InDays(Arrives) + (Odds > 0.5 ? ", and it will probably fall." : ", and many will die at its walls.")},
				"has too few soldiers to send to " + Goal.Name + ". It goes back to ");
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
			std::vector<std::string> Load;
			for (i32 G = 0; G < kGoods; ++G)
			{
				if (double(Van->Cargo[size_t(G)]) * kBasePrice[G] > Worth * 0.2)
				{
					Load.push_back(kGoodNames[G]);
				}
			}
			Offer({.Kind = QuestKind::GuardCaravan, .Giver = PickPerson(Van->Owner, Role::Steward), .Faction = Van->Owner, .Region = R, .Party = Van->Self,
				.Motive = LastRobbery[size_t(R)], .Amount = i64(Worth), .DeadlineHour = Van->ArriveHour, .Stakes = S.Regions[size_t(R)].Danger / 2,
				.Title = "Guard " + std::string(Van->Count == 1 ? "a caravan" : Count(Van->Count, "caravan")) + " from " + Name(Van->From) + " to " + Name(Van->To),
				.Consequence = Count(Van->People, "person") + " with " + (double(Van->Cargo[0]) >= Worth ? "" : List(Load) + " worth ") + Count(i64(Worth), "measure") + " of food will arrive " + InDays(Van->ArriveHour) +
					", if nobody stops them."},
				"fears for those who must pass " + Name(R) + ": ", nullptr, false);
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
			const Event* Motive = FindEvent(M.Event);
			const bool bPerson = M.About.Kind == ActorKind::Person, bFaction = M.About.Kind == ActorKind::Faction;
			// To get back at a faction is to get at whoever leads it.
			const Person* Target = bPerson ? FindPerson(M.About.Ref) : bFaction && Alive(i32(M.About.Ref)) ? FindPerson(S.Factions[M.About.Ref].Leader) : nullptr;
			if (M.Feeling >= -400 || !Motive || (Target ? Target->Dead || Target->Self == P.Self : M.About.Kind != ActorKind::Player))
			{
				continue;
			}
			const bool bDead = M.Lost != Tie::None && Motive->To.Kind == ActorKind::Person;
			const std::string Who = Target ? Target->Name : NameOf(M.About);
			Offer({.Kind = QuestKind::Avenge, .Giver = P.Self, .Faction = P.Faction != kNone ? P.Faction : P.Past, .Region = Target ? Target->Region : P.Region, .Against = M.About,
				.Target = Target ? Target->Self : 0, .Motive = M.Event, .Stakes = -M.Feeling * 8 / 10,
				.Title = bDead ? "Avenge " + NameOf(Motive->To)
					: "Make " + Inside(NameOf(M.About)) + " pay" + (bPerson || (Motive->Kind != EventKind::Conquest && Motive->Kind != EventKind::Raid) ? "" : " for " + Name(Motive->Region)),
				.Consequence = !Target ? P.Name + " may put a price on the head of " + Who + "."
					: (bFaction ? Who + " leads " + Inside(NameOf(M.About)) + " from " : Who + " is at ") + Name(Target->Region) + ". If nobody else does it, " + P.Name + (P.Job == Role::Leader ? " may go there alone." : " may go there with a knife.")},
				M.Lost == Tie::Kin ? "lost family on " : M.Lost == Tie::Friend ? "lost a friend on " : "has not forgotten ", &M.About);
		}
		if (P.Faction == kNone && P.Past != kNone && !Alive(P.Past))
		{
			for (i32 R = 0; R < RegionCount(); ++R)
			{
				const Region& Home = S.Regions[size_t(R)];
				const bool bFighting = std::any_of(S.Battles.begin(), S.Battles.end(), [R](const Battle& B) { return !B.Over && B.Region == R; });
				if (Home.Homeland == P.Past && Alive(Home.Owner) && Home.Unrest >= kReadyToRise && Home.People > 200 && !bFighting)
				{
					Offer({.Kind = QuestKind::RestoreExile, .Giver = P.Self, .Faction = P.Past, .Region = R, .Against = Actor::OfFaction(Home.Owner),
						.Motive = Endings[size_t(P.Past)], .Amount = Home.People, .Stakes = Home.Unrest, .Title = "Bring " + P.Name + " home to " + Home.Name,
						.Consequence = "The people of " + Home.Name + " still think of themselves as " + Call(P.Past) + ". If somebody calls them to arms against " + Call(Home.Owner) +
							", they will rise."},
						"has had no home since ");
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
			if (War.Kind == PactKind::War && War.Weary[0] + War.Weary[1] > 500 && PeaceUtility(One, Other) > -25 && PeaceUtility(Other, One) > -25)
			{
				const i32 Asks = War.Weary[0] >= War.Weary[1] ? One : Other, Enemy = Asks == One ? Other : One;
				Offer({.Kind = QuestKind::MakePeace, .Giver = PickPerson(Asks, Role::Envoy), .Faction = Asks, .Region = S.Factions[size_t(Asks)].Capital,
					.Against = Actor::OfFaction(Enemy), .Motive = War.Cause, .Stakes = (War.Weary[0] + War.Weary[1]) / 2,
					.Title = "End the war between " + Call(One) + " and " + Call(Other),
					.Consequence = "After " + Count(std::max<i64>(1, S.Day() - War.Since), "day") + " of war both sides would listen, but neither wants to be the first to ask."},
					"wants an end to what began on ");
			}
		}
	}
	for (const Misbelief& M : S.Misbeliefs)
	{
		const i32 Accused = SideOf(S, M.Blamed);
		if (Alive(Accused) && Alive(M.Faction) && Accused != M.Faction && M.Effect < -40)
		{
			Offer({.Kind = QuestKind::RevealTruth, .Giver = PickPerson(Accused, Role::Envoy), .Faction = Accused, .Region = S.Factions[size_t(M.Faction)].Capital,
				.Against = Actor::OfFaction(M.Faction), .Motive = M.Event, .Stakes = i32(std::min<i64>(1000, -M.Effect * 2)), .Title = "Clear the name of " + Call(Accused),
				.Consequence = PactBetween(Accused, M.Faction) == PactKind::War ? "The two are at war, and this lie helps to keep it going."
					: Capital(Call(M.Faction)) + " may take revenge for something that " + Call(Accused) + " never did."},
				"swears that this is not true, whatever " + Call(M.Faction) + " may say: ", &M.Blamed, false);
		}
	}
	std::stable_sort(Quests.begin(), Quests.end(), [](const QuestSeed& L, const QuestSeed& R) { return L.Stakes > R.Stakes; });
	// Of several people who want the same done, the one who wants it most asks. A name is cleared one accuser at a time.
	std::vector<QuestSeed> Different;
	for (QuestSeed& Q : Quests)
	{
		const bool bAsked = std::any_of(Different.begin(), Different.end(), [&Q](const QuestSeed& D)
			{ return D.Kind == Q.Kind && D.Faction == Q.Faction && (Q.Kind == QuestKind::RevealTruth || (D.Against == Q.Against && (D.Region == Q.Region || Q.Kind == QuestKind::Avenge))); });
		if (!bAsked || Q.Kind == QuestKind::GuardCaravan)
		{
			Different.push_back(std::move(Q));
		}
	}
	return Different;
}
}
