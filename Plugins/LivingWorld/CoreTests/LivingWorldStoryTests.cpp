#include "LivingWorldTestTools.h"

#include "Core/LivingWorldInternal.h"

#include <map>
#include <set>
#include <tuple>

using namespace reuse::livingworld;

// What people read: chronicles, rumours and quests. And what can be done about them.

namespace
{
bool Has(const std::string& Text, const std::string& Part) { return Text.find(Part) != std::string::npos; }

/** What a reader would stumble over, or nothing. */
std::string FaultIn(const std::string& Text)
{
	if (Text.empty())
	{
		return "empty";
	}
	for (const char* Wrong : {"{", "}", "[", "]", "|", "  ", " ,", ",,", ",.", "..", " .", ":.", "the the ", "the The ", "a forgotten people", "somebody and", " and and "})
	{
		if (Has(Text, Wrong))
		{
			return std::string("contains '") + Wrong + "'";
		}
	}
	if (Text[0] >= 'a' && Text[0] <= 'z')
	{
		return "begins with a small letter";
	}
	for (size_t At = Text.find("1 "); At != std::string::npos; At = Text.find("1 ", At + 1))
	{
		const bool bAlone = At == 0 || Text[At - 1] < '0' || Text[At - 1] > '9';
		const std::string Word = Text.substr(At + 2, Text.find_first_of(" ,.:;\n", At + 2) - At - 2);
		for (const char* Many : {"days", "regions", "people", "lives", "soldiers", "defenders", "rebels", "measures", "raids", "attacks", "caravans"})
		{
			if (bAlone && Word == Many)
			{
				return "says 1 " + Word;
			}
		}
	}
	return {};
}

std::string Capital(std::string Text)
{
	Text[0] = Text[0] >= 'a' && Text[0] <= 'z' ? char(Text[0] - 'a' + 'A') : Text[0];
	return Text;
}

std::vector<std::string> LinesOf(const std::string& Text)
{
	std::vector<std::string> Lines;
	for (size_t At = 0; At < Text.size();)
	{
		const size_t End = std::min(Text.find('\n', At), Text.size());
		Lines.push_back(Text.substr(At, End - At));
		At = End + 1;
	}
	return Lines;
}

const QuestSeed* FindQuest(const std::vector<QuestSeed>& All, u64 Key)
{
	const auto It = std::find_if(All.begin(), All.end(), [Key](const QuestSeed& Q) { return Q.Key == Key; });
	return It == All.end() ? nullptr : &*It;
}

/** The faction somebody speaks for. */
i32 SideOfGiver(const Person& Giver) { return Giver.Faction != kNone ? Giver.Faction : Giver.Past; }
}

TEST(EveryTextCanBeReadAloud)
{
	i32 Texts = 0, Faults = 0;
	const auto Check = [&](const std::string& Text)
	{
		++Texts;
		const std::string Fault = FaultIn(Text);
		if (!Fault.empty() && ++Faults <= 10)
		{
			std::printf("  %s: %s\n", Fault.c_str(), Text.c_str());
		}
	};
	const Rules Tunings[] = {{}, {.Aggression = 3, .Calamities = 3}, {.Trade = 0, .Resistance = 4, .RumourError = 4}};
	for (u64 Seed = 1; Seed <= u64(Scaled(22, 4)); ++Seed)
	{
		World Of = MakeWorld(Seed + 1800, 200, i32(6 + Seed % 5 * 8), i32(3 + Seed % 5), Tunings[Seed % 3]);
		const i32 Player = Of.FindOrAddPlayer("p", "Robin");
		for (i32 Part = 0; Part < 6; ++Part)
		{
			const State& S = Of.Get();
			const auto Any = [&](i64 Number, size_t Size) { return i32(size_t(Number * 7 + Part) % Size); };
			Of.Report({.Kind = DeedKind::KillPerson, .Player = Player, .Person = S.People[size_t(Any(i64(Seed), S.People.size()))].Self, .Witnessed = Part % 2 == 0});
			Of.Report({.Kind = DeedKind::GiveGoods, .Player = Player, .Region = Any(1, S.Regions.size()), .Amount = 1 + Part * 50});
			Of.Report({.Kind = DeedKind::TakeGoods, .Player = Player, .Region = Any(2, S.Regions.size()), .Amount = 1 + Part * 50, .Witnessed = Part % 2 == 1});
			Of.Report({.Kind = DeedKind::KillSoldiers, .Player = Player, .Region = Any(3, S.Regions.size()), .Amount = 1 + Part});
			Of.Report({.Kind = DeedKind::RaiseRebellion, .Player = Player, .Region = Any(4, S.Regions.size()), .Witnessed = Part % 2 == 1});
			Of.Run(40 * kHoursPerDay);
			for (const Region& R : S.Regions)
			{
				for (const Rumour& Story : R.Rumours)
				{
					Check(Of.Describe(Story));
				}
			}
			for (const QuestSeed& Q : Of.FindQuests())
			{
				Check(Q.Title);
				Check(Q.Motivation);
				Check(Q.Consequence);
				EXPECT(Q.Motivation.back() == '.' && Q.Consequence.back() == '.');
			}
		}
		for (const Event& E : Of.Get().Events)
		{
			Check(Of.Describe(E));
			for (const std::string& Line : LinesOf(Of.Explain(E.Self)))
			{
				Check(Capital(Line));
				EXPECT(Line.back() == '.');
			}
		}
		for (const std::string& Line : LinesOf(Of.TellHistory(1000)))
		{
			if (!Line.empty())
			{
				Check(Line);
			}
		}
	}
	std::printf("  %d texts, %d faults\n", Texts, Faults);
	EXPECT(Texts > 20'000 || kSanitized);
	EXPECT_EQ(Faults, 0);
}

TEST(AChronicleIsInOrderAndDoesNotRepeatItself)
{
	i32 Wars = 0, Alike = 0, Lines = 0;
	for (u64 Seed = 1; Seed <= u64(Scaled(30, 5)); ++Seed)
	{
		World Of = MakeWorld(Seed + 2700, 600);
		const i32 Most = 40;
		const std::string Text = Of.TellHistory(Most);
		std::set<std::string> Seen;
		std::map<std::string, i32> Pattern; // the same words with other days and numbers
		i64 Last = 0;
		i32 Told = 0;
		std::set<std::pair<i32, i32>> Fighting;
		for (const std::string& Line : LinesOf(Text))
		{
			if (Line == "Stories:")
			{
				break;
			}
			if (Line.rfind("Day ", 0) != 0)
			{
				continue;
			}
			++Told;
			++Lines;
			const i64 Day = std::stoll(Line.substr(4));
			EXPECT(Day >= Last);
			Last = Day;
			EXPECT(Seen.insert(Line).second);
			std::string Bare;
			std::copy_if(Line.begin(), Line.end(), std::back_inserter(Bare), [](char C) { return C < '0' || C > '9'; });
			Alike += ++Pattern[Bare] > 2;
			// A war is never told to begin twice without the peace between, or the end of one side.
			const std::string Sentence = Line.substr(0, Line.find_first_of(",."));
			std::vector<std::pair<size_t, i32>> Named;
			for (i32 F = 0; F < i32(Of.Get().Factions.size()); ++F)
			{
				const size_t At = Sentence.find(Of.Get().Factions[size_t(F)].Name.substr(4)); // without "the "
				if (At != std::string::npos)
				{
					Named.push_back({At, F});
				}
			}
			std::sort(Named.begin(), Named.end());
			const bool bWar = Has(Sentence, " declared war on ") || Has(Sentence, " went to war against ");
			if (bWar && Named.size() == 2)
			{
				++Wars;
				EXPECT(Fighting.insert(std::minmax(Named[0].second, Named[1].second)).second);
			}
			if ((Has(Sentence, " made peace") || Has(Sentence, " laid down their arms")) && Named.size() == 2)
			{
				Fighting.erase(std::minmax(Named[0].second, Named[1].second));
			}
			if (Has(Line, "That was the end of ") || Has(Line, " rose again"))
			{
				Fighting.clear(); // enough for this check
			}
		}
		EXPECT(Told <= Most);
		EXPECT(Told >= 15);
	}
	std::printf("  %d lines, %d wars; %d lines said for the third time or more\n", Lines, Wars, Alike);
	EXPECT(kSanitized || Wars > 100);
	EXPECT(Alike * 50 <= Lines);
}

TEST(EvenAQuietWorldHasAStoryToTell)
{
	i32 Least = 1000, Quiet = 0;
	const i32 Worlds = Scaled(50, 10);
	for (u64 Seed = 1; Seed <= u64(Worlds); ++Seed)
	{
		const World Of = MakeWorld(Seed + 9000, 240, 17); // what a project gets that sets nothing
		const i32 Told = i32(LinesOf(Of.TellHistory(30)).size());
		Quiet += std::none_of(Of.Get().Events.begin(), Of.Get().Events.end(), [](const Event& E) { return E.Kind == EventKind::WarDeclared; });
		Least = std::min(Least, Told);
	}
	std::printf("  %d of %d worlds had no war; the shortest chronicle has %d lines\n", Quiet, Worlds, Least);
	EXPECT(Quiet * 6 <= Worlds);
	EXPECT(Least >= 12);
}

TEST(WhatHappenedIsToldTheSameWayLater)
{
	// People change sides and die, but not what they were on the day.
	i32 Compared = 0;
	for (u64 Seed = 1; Seed <= u64(Scaled(14, 3)); ++Seed)
	{
		World Of = MakeWorld(Seed + 1240);
		std::map<Id, std::string> First;
		for (i32 Day = 0; Day < 400; ++Day)
		{
			Of.Run(kHoursPerDay);
			for (const Event& E : Of.Get().Events)
			{
				First.try_emplace(E.Self, Of.Describe(E));
			}
		}
		for (const Event& E : Of.Get().Events)
		{
			const bool bPerson = E.By.Kind == ActorKind::Person || E.To.Kind == ActorKind::Person;
			const bool bKnown = (E.By.Kind != ActorKind::Person || Of.FindPerson(E.By.Ref)) && (E.To.Kind != ActorKind::Person || Of.FindPerson(E.To.Ref));
			if (bPerson && bKnown && (!E.Person || Of.FindPerson(E.Person)))
			{
				++Compared;
				EXPECT_EQ(Of.Describe(E), First[E.Self]);
			}
		}
	}
	std::printf("  %d deeds of notables\n", Compared);
	EXPECT(Compared > Scaled(50, 5));
}

TEST(AGiverTellsWhatTheyBelieveAndNotTheTruth)
{
	i32 Deceived = 0, Told = 0, Robbed = 0;
	for (u64 Seed = 1; Seed <= u64(Scaled(45, 8)); ++Seed)
	{
		World Of = MakeWorld(Seed + 5600, 300, 24, 6, {.RumourError = 3});
		for (const QuestSeed& Q : Of.FindQuests())
		{
			const Event& Truth = *Of.FindEvent(Q.Motive);
			const i32 Side = SideOfGiver(*Of.FindPerson(Q.Giver));
			++Told;
			Actor Blamed = Truth.Blamed;
			if (Q.Kind == QuestKind::Avenge)
			{
				Blamed = Q.Against;
			}
			else if (Q.Kind == QuestKind::RevealTruth)
			{
				Blamed = Actor::OfFaction(Q.Faction);
			}
			else if (Side != kNone && (Truth.HeardBy >> Side & 1))
			{
				Blamed = Truth.By;
				for (const Misbelief& M : Of.Get().Misbeliefs)
				{
					Blamed = M.Faction == Side && M.Event == Q.Motive ? M.Blamed : Blamed;
				}
			}
			if (!Truth.By || Blamed == Truth.By || SideOf(Of.Get(), Blamed) == Truth.Sides[0])
			{
				continue;
			}
			++Deceived;
			EXPECT(Has(Q.Motivation, Of.NameOf(Blamed).substr(4)));
			// The one who really did it is not mentioned, unless they are asking.
			EXPECT(Side == Truth.Sides[0] || !Has(Q.Motivation.substr(Q.Motivation.find(" day ")), Of.NameOf(Truth.By)));
		}
		// Somebody whose place starves after a raid names those whom their leaders blame.
		const std::vector<Misbelief> Lies = Of.Get().Misbeliefs;
		for (const Misbelief& Lie : Lies)
		{
			const Event& Raid = *Of.FindEvent(Lie.Event);
			Region& Place = const_cast<State&>(Of.Get()).Regions[size_t(std::max(Raid.Region, 0))];
			if (Raid.Kind != EventKind::Raid || Place.Owner != Lie.Faction || Raid.By.Kind != ActorKind::Faction || Lie.Blamed.Kind != ActorKind::Faction)
			{
				continue;
			}
			Place.Woe = Lie.Event;
			Place.Goods[0] = 0;
			for (const QuestSeed& Q : Of.FindQuests())
			{
				if (Q.Kind == QuestKind::FeedTheHungry && Q.Motive == Lie.Event)
				{
					++Robbed;
					EXPECT(Has(Q.Motivation, Of.NameOf(Lie.Blamed).substr(4)));
					EXPECT(!Has(Q.Motivation, Of.NameOf(Raid.By).substr(4)));
				}
			}
		}
	}
	std::printf("  %d of %d quests are about something the giver, or somebody else, is wrong about; %d robbed places blame the wrong side\n", Deceived, Told, Robbed);
	EXPECT(kSanitized || (Deceived > 20 && Robbed > 10));
}

TEST(ALieCanStartAWarAndTheChronicleKnowsIt)
{
	i32 Mistaken = 0, Wars = 0;
	for (u64 Seed = 1; Seed <= u64(Scaled(30, 5)); ++Seed)
	{
		World Of = MakeWorld(Seed + 1, 600, 24, 6, {.RumourError = 2});
		for (const Event& E : Of.Get().Events)
		{
			Wars += E.Kind == EventKind::WarDeclared;
			if (!E.Mistaken || MetaOf(E.Kind).Feeling >= 0)
			{
				continue;
			}
			++Mistaken;
			// It hit somebody who had not done what it was for.
			const Event* Cause = Of.FindEvent(E.Causes[0]);
			REQUIRE(Cause || Of.FindEvent(E.Causes[1]));
			EXPECT(!Cause || E.Causes[1] || Cause->Sides[0] != E.Sides[1]);
			if (Cause && !E.Causes[1])
			{
				EXPECT(Has(Of.Explain(E.Self), "in the false belief that " ));
			}
		}
	}
	std::printf("  %d hostile deeds out of a false belief, beside %d wars\n", Mistaken, Wars);
	EXPECT(kSanitized || Mistaken > 5);
}

TEST(DoingWhatIsAskedEndsAQuest)
{
	std::map<QuestKind, i32> Tried, Ended;
	for (u64 Seed = 1; Seed <= u64(Scaled(40, 6)); ++Seed)
	{
		World Before = MakeWorld(Seed + 1100, 200 + i32(Seed % 7) * 40);
		const i32 Player = Before.FindOrAddPlayer("p", "Robin");
		for (const QuestSeed& Q : Before.FindQuests())
		{
			World Of = Before;
			Deed Do{.Player = Player, .Region = Q.Region};
			switch (Q.Kind)
			{
			case QuestKind::FeedTheHungry: Do.Amount = Q.Amount; break;
			case QuestKind::ClearRoad: Do.Kind = DeedKind::SecureRegion; Do.Amount = Q.Amount - 480; break; // what the tooltip asks for
			case QuestKind::TurnTheArmy: Do.Kind = DeedKind::DestroyParty; Do.Party = Q.Party; break;
			case QuestKind::Avenge: Do.Kind = DeedKind::KillPerson; Do.Person = Q.Target; break;
			case QuestKind::MakePeace: Do.Kind = DeedKind::MakePeace; Do.Faction = Q.Faction; Do.OtherFaction = i32(Q.Against.Ref); break;
			case QuestKind::RestoreExile: Do.Kind = DeedKind::RaiseRebellion; break;
			case QuestKind::RevealTruth: Do.Kind = DeedKind::RevealTruth; Do.Event = Q.Motive; Do.Faction = i32(Q.Against.Ref); break;
			case QuestKind::GuardCaravan: Of.Run(Q.DeadlineHour - Of.Get().Now); break; // it only has to arrive
			}
			if (Q.Kind == QuestKind::Avenge && Q.Against.Kind == ActorKind::Player)
			{
				continue;
			}
			++Tried[Q.Kind];
			if (Q.Kind != QuestKind::GuardCaravan)
			{
				EXPECT(Of.Report(Do).Result == DeedResult::Done);
			}
			const std::vector<QuestSeed> After = Of.FindQuests();
			const bool bEnded = !FindQuest(After, Q.Key);
			Ended[Q.Kind] += bEnded;
			if (!bEnded)
			{
				std::printf("  still open: %s\n", Q.Title.c_str());
			}
			if (Q.Kind == QuestKind::RestoreExile)
			{
				EXPECT(Of.Get().Factions[size_t(Q.Faction)].Alive);
				EXPECT(Of.FindPerson(Q.Giver)->Faction == Q.Faction);
			}
			if (Q.Kind == QuestKind::Avenge)
			{
				const Person& Giver = *Of.FindPerson(Q.Giver);
				const std::vector<Memory>& All = Giver.Memories;
				const bool bTorn = std::any_of(Giver.Bonds.begin(), Giver.Bonds.end(), [&](const Bond& B) { return B.Person == Q.Target; }); // hated a friend
				EXPECT(bTorn || std::any_of(All.begin(), All.end(), [&](const Memory& M) { return M.About == Actor::OfPlayer(Player) && M.Feeling > 0; }));
			}
			EXPECT(IsConserved(Of) && Of.Validate());
		}
	}
	i32 All = 0;
	for (const auto& [Kind, Times] : Tried)
	{
		All += Times;
		EXPECT_EQ(Ended[Kind], Times);
	}
	std::printf("  %d quests of %zu kinds were done\n", All, Tried.size());
	EXPECT(kSanitized || Tried.size() == 8);
}

TEST(AQuestKeepsItsDeadlineAndIsOfferedOnce)
{
	i32 Followed = 0, Deadlines = 0;
	for (u64 Seed = 1; Seed <= u64(Scaled(20, 3)); ++Seed)
	{
		World Of = MakeWorld(Seed + 420, 250);
		std::map<u64, i64> Deadline;
		for (i32 Part = 0; Part < 200; ++Part)
		{
			std::set<std::tuple<QuestKind, i32, ActorKind, std::uint32_t, i32>> Asked;
			for (const QuestSeed& Q : Of.FindQuests())
			{
				const auto [Known, bNew] = Deadline.try_emplace(Q.Key, Q.DeadlineHour);
				Followed += !bNew;
				Deadlines += Q.DeadlineHour > 0;
				EXPECT_EQ(Q.DeadlineHour, Known->second);
				EXPECT(Q.DeadlineHour == 0 || Q.DeadlineHour > Of.Get().Now);
				// Nor does anybody ask for the same thing twice: a name is cleared before the one who believes the lie most.
				const bool bName = Q.Kind == QuestKind::RevealTruth;
				const Actor Whom = bName ? Actor{} : Q.Against;
				EXPECT(Asked.insert({Q.Kind, Q.Faction, Whom.Kind, Whom.Ref, bName || Q.Kind == QuestKind::Avenge ? kNone : Q.Region}).second || Q.Kind == QuestKind::GuardCaravan);
			}
			Of.Run(7); // not only at the end of a day
		}
	}
	std::printf("  %d times a quest was seen again, %d with a deadline\n", Followed, Deadlines);
	EXPECT(Followed > 100 && Deadlines > 50);
}

TEST(ACallToArmsNeedsPeopleWhoAreReadyForIt)
{
	i32 Rose = 0, Refused = 0;
	for (u64 Seed = 1; Seed <= u64(Scaled(20, 4)); ++Seed)
	{
		World Of = MakeWorld(Seed + 1100, 300);
		const i32 Player = Of.FindOrAddPlayer("p", "Robin");
		for (i32 R = 0; R < 24; ++R)
		{
			const Region Before = Of.Get().Regions[size_t(R)];
			const DeedOutcome Call = Of.Report({.Kind = DeedKind::RaiseRebellion, .Player = Player, .Region = R});
			if (Before.Owner == kNone)
			{
				EXPECT(Call.Result == DeedResult::NoSuchTarget);
				continue;
			}
			if (Call.Result != DeedResult::Done)
			{
				++Refused;
				EXPECT(Call.Result == DeedResult::Refused);
				EXPECT_EQ(Of.Get().Regions[size_t(R)].People, Before.People);
				continue;
			}
			++Rose;
			EXPECT(Before.Unrest >= kReadyToRise);
			const i64 Gone = Before.People - Of.Get().Regions[size_t(R)].People;
			EXPECT(Gone == Call.Amount || Gone == Call.Amount + 1); // one more may become a leader
			const Event* Deed = Of.FindEvent(Call.Event);
			REQUIRE(Deed && Deed->Kind == EventKind::PlayerRoused);
			const Event& Rising = Of.Get().Events.back();
			EXPECT(Rising.Kind == EventKind::Rebellion && Rising.Causes[0] == Call.Event && Rising.Amount == Call.Amount);
			EXPECT(Of.Report({.Kind = DeedKind::RaiseRebellion, .Player = Player, .Region = R}).Result == DeedResult::Refused); // they are fighting
			EXPECT(IsConserved(Of) && Of.Validate());
		}
	}
	std::printf("  %d places rose and %d refused\n", Rose, Refused);
	EXPECT(Rose > 5 && Refused > Rose);
}

TEST(AWorldCanBeBuiltInSlices)
{
	Setup In{.Seed = 77, .HistoryDays = 90};
	const World Whole(In);
	World Sliced = MakeWorld(3, 20);
	Sliced.Begin(In);
	EXPECT_EQ(Sliced.HoursOwed(), i64(90) * kHoursPerDay);
	EXPECT_EQ(Sliced.Get().Day(), i64(0));
	i64 Steps = 0;
	while (Sliced.StepOne())
	{
		++Steps;
	}
	EXPECT(Steps > 90 * 24);
	EXPECT_EQ(Sliced.HoursOwed(), i64(0));
	EXPECT_EQ(Sliced.Hash(), Whole.Hash());
}

TEST(APlaceOnALaterMapGetsTheLandNextToTheOthers)
{
	const World Of = MakeWorld(31, 0, 40, 8);
	std::vector<i32> Taken{7};
	for (i32 K = 0; K < 39; ++K)
	{
		const std::vector<i32> Near = K < 5 ? std::vector<i32>{7} : Taken;
		const i32 Land = Of.ChooseLand(Near, Taken);
		REQUIRE(Land >= 0 && Land < 40);
		EXPECT(std::find(Taken.begin(), Taken.end(), Land) == Taken.end());
		const auto Distance = [&](i32 R)
		{
			i32 Least = 1 << 20;
			for (const i32 Known : Near)
			{
				Least = std::min(Least, Of.TravelHours(Known, R));
			}
			return Least;
		};
		for (i32 R = 0; R < 40; ++R)
		{
			EXPECT(std::find(Taken.begin(), Taken.end(), R) != Taken.end() || Distance(Land) <= Distance(R));
		}
		Taken.push_back(Land);
	}
	EXPECT_EQ(Of.ChooseLand(Taken, Taken), kNone); // every land has a place
	EXPECT_EQ(Of.ChooseLand({}, {}), 0);
	EXPECT_EQ(World().ChooseLand({}, {}), kNone);
	EXPECT(Of.ChooseLand(std::vector<i32>{-5, 900}, {}) != kNone);
}
