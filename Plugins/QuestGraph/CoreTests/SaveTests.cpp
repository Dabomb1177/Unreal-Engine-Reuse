#include "QuestReference.h"

using namespace questtest;

namespace
{
/** Loads the save of one game into another file of quests. */
std::string Move(Game& From, Game& To)
{
	std::vector<std::string> Notes;
	EXPECT(To.M.Load(From.M.Save(), Notes));
	std::string Text;
	for (const std::string& Note : Notes)
	{
		Text += Note + "\n";
	}
	return Text;
}

std::string Replace(std::string Text, const std::string& Old, const std::string& New)
{
	const std::size_t At = Text.find(Old);
	EXPECT(At != std::string::npos);
	return At == std::string::npos ? Text : Text.replace(At, Old.size(), New);
}

const std::string Original = R"(players 1..4
world fact round: 1..50 only rises
fact dial: red | green | blue
player fact kills: 0..100
event hit
event turn
event open
rule on hit do player.kills += 1
rule on turn do dial = blue
quest q "The quest"
  reward trophy
  step fight
    on hit 5 times
    reward medal to player
  step door
    after fight
    on open by all players within 20s
    limit 1m
    failure retry
  step left_way
    after door
    choice way
    on open
  step right_way
    after door
    choice way
    on turn
  step finish
    after left_way or right_way
    on hit
)";
}

TEST(ASavedGameGoesOnAsIfNothingHadHappened)
{
	int Compared = 0;
	for (int Seed = 0; Seed < 400; ++Seed)
	{
		const std::shared_ptr<const Program> P = Parse(Writer(std::uint64_t(Seed) + 3000, Size::Big).Write()).Quests;
		if (!P)
		{
			continue;
		}
		Machine A(P, std::uint64_t(Seed)), B(P);
		Dice D{std::uint64_t(Seed)};
		std::vector<int> Both;
		for (int I = 0; I < 80 && !A.WasEndless(); ++I)
		{
			const int Event = D.Roll(int(P->Events.size())), Slot = D.Roll(4), Fact = D.Roll(int(P->Facts.size())), Way = D.Roll(12);
			if (I == 40)
			{
				std::vector<std::string> Notes;
				EXPECT(B.Load(A.Save(), Notes) && Notes.empty());
				EXPECT(A.Get() == B.Get());
				A.TakeOutputs();
				B.TakeOutputs();
			}
			for (Machine* M : {&A, &B})
			{
				if (M == &A || I >= 40)
				{
					Way == 0 ? void(M->AddPlayer("key" + std::to_string(Slot))) : Way == 1 ? void(M->RemovePlayer(Slot)) :
						Way < 4 ? void(M->Advance(M->Get().NowMs + 2)) : Way < 6 ? void(M->SetFact(Fact, Slot, Event)) : void(M->Raise(Event, Slot));
				}
			}
			if (I >= 40)
			{
				const std::vector<Output> Mine = A.TakeOutputs(), Its = B.TakeOutputs();
				bool bSame = Mine.size() == Its.size() && A.Get() == B.Get();
				for (std::size_t O = 0; O < Mine.size() && bSame; ++O)
				{
					bSame = Mine[O].Kind == Its[O].Kind && Mine[O].Index == Its[O].Index && Mine[O].Slot == Its[O].Slot;
				}
				REQUIRE(bSame);
				++Compared;
			}
		}
	}
	EXPECT(Compared > 5000);
}

TEST(ASaveFitsAnEditedQuestFile)
{
	Game G(Original, 2);
	REQUIRE(G.P);
	G.Set("round", "12");
	for (int I = 0; I < 5; ++I)
	{
		G.Do("hit", 1);
	}
	G.Do("turn");
	G.Do("open");
	EXPECT_EQ(G.Step("door"), "running");
	EXPECT_EQ(G.Rewards(), "medal>1");

	// The same step under a new name, a new step in the middle, another range, one more value, other lines above.
	std::string Edited = Replace(Original, "step fight", "step brawl was fight");
	Edited = Replace(Edited, "after fight", "after brawl, talk");
	Edited = Replace(Edited, "red | green | blue", "violet | blue | red | green");
	Edited = Replace(Edited, "kills: 0..100", "kills: 0..3");
	Edited = Replace(Edited, "event hit", "event chat\nevent hit");
	Edited = Replace(Edited, "  step door", "  step talk\n    on chat\n  step door");
	Game H(Edited, 0);
	REQUIRE(H.P);
	const std::string Notes = Move(G, H);
	EXPECT_EQ(H.Fact("round"), "12");
	EXPECT_EQ(H.Fact("dial"), "blue");
	EXPECT_EQ(H.Fact("kills", 1), "3"); // brought into the new range
	EXPECT_EQ(H.Step("brawl"), "done");
	EXPECT_EQ(H.Step("talk"), "running"); // new, and comes before what players were working on
	EXPECT_EQ(H.Step("door"), "open");
	EXPECT(Notes.find("kills") != std::string::npos);
	H.M.AddPlayer("person0");
	H.M.AddPlayer("person1");
	EXPECT_EQ(std::popcount(H.M.Get().Present), 2);
	H.Do("chat");
	H.Do("open", 0);
	H.Do("open", 1);
	EXPECT_EQ(H.Step("left_way"), "running");
	H.Do("turn");
	H.Do("hit");
	EXPECT_EQ(H.Rewards(), "trophy>0 trophy>1"); // and the medal is not given again
}

TEST(ASaveSurvivesWhatWasTakenOutOfTheFile)
{
	Game G(Original, 1);
	REQUIRE(G.P);
	for (int I = 0; I < 5; ++I)
	{
		G.Do("hit");
	}
	G.Do("open");
	G.Do("open"); // left_way is chosen
	EXPECT_EQ(G.Step("right_way"), "closed");
	// A third way is added to a choice that was already made, and a step that was done is gone.
	std::string Edited = Replace(Original, "  step finish", "  step middle_way\n    after door\n    choice way\n    on hit\n  step finish");
	Edited = Replace(Edited, "  step fight\n    on hit 5 times\n    reward medal to player\n", "");
	Edited = Replace(Edited, "    after fight\n", "");
	Game H(Edited, 0);
	REQUIRE(H.P);
	const std::string Notes = Move(G, H);
	EXPECT(Notes.find("fight") != std::string::npos);
	EXPECT_EQ(H.Step("middle_way"), "closed");
	EXPECT_EQ(H.Step("finish"), "running");
	H.Do("hit");
	EXPECT_EQ(H.Quest(), "completed");
}

TEST(ANewStepThatPlayersArePastIsSkipped)
{
	Game G(Original, 1);
	for (int I = 0; I < 5; ++I)
	{
		G.Do("hit");
	}
	G.Do("open");
	Game H(Replace(Replace(Original, "after fight", "after fight, talk"), "  step door", "  step talk\n    on turn\n  step door"), 0);
	EXPECT_EQ(Move(G, H), "step q.talk is new and lies behind the players, so it is skipped\n");
	EXPECT_EQ(H.Step("talk"), "skipped");
	EXPECT_EQ(H.Step("left_way"), "running");
}

TEST(KeptRewardsFollowAnEditedFile)
{
	const std::string Text = "event go\nquest q\n  reward trophy\n  step s\n    on go\n    reward points 5\n    reward points 7\n    reward medal\n";
	Game G(Text, 1);
	REQUIRE(G.P);
	for (int R = 0; R < 4; ++R)
	{
		G.M.Keep("ada", R);
	}
	const auto NamesOf = [](Game& To)
	{
		std::string All;
		for (const int R : To.M.TakeKept("ada"))
		{
			All += To.P->Rewards[std::size_t(R)].Name + std::to_string(To.P->Rewards[std::size_t(R)].Amount) + " ";
		}
		return All;
	};
	Game Same(Text, 0);
	EXPECT_EQ(Move(G, Same), "");
	EXPECT_EQ(NamesOf(Same), "trophy0 points5 points7 medal0 ");

	// The medal is given elsewhere, the trophy is gone, and there is a new line above.
	Game Other("event go\nquest q\n  step r was s\n    on go\n    reward cap\n    reward points 5\n    reward points 7\n  step t\n    on go\n    reward medal\n", 0);
	EXPECT_EQ(Move(G, Other), "reward trophy of q no longer exists; ada is still owed it and will not get it\nstep q.t is new\n");
	EXPECT_EQ(NamesOf(Other), "points5 points7 medal0 ");

	std::vector<std::string> Notes;
	for (const std::string Line : {"owed \"\" q - trophy", "owed \"ada\" q -", "owed \"ada\" q - trophy#0", "owed \"ada\" q - trophy#x"})
	{
		Game Damaged(Text, 0);
		Damaged.M.Load(G.M.Save() + Line + "\n", Notes);
		EXPECT(Damaged.M.NumKept() == 0 || Damaged.M.NumKept() == 4);
	}
}

TEST(ALimitThatBecameShorterAppliesToARunningTimer)
{
	Game G(Original, 1);
	for (int I = 0; I < 5; ++I)
	{
		G.Do("hit");
	}
	G.Wait(10000);
	Game H(Replace(Original, "limit 1m", "limit 15s"), 0), Same(Original, 0);
	Move(G, H);
	Move(G, Same);
	const int Door = G.IndexOf("door");
	EXPECT_EQ(Same.M.DeadlineOf(Door, false) - Same.M.Get().NowMs, 50000);
	EXPECT_EQ(H.M.DeadlineOf(Door, false) - H.M.Get().NowMs, 15000);
}

TEST(ADamagedSaveNeverBreaksAGame)
{
	Game G(Original, 3);
	REQUIRE(G.P);
	for (int I = 0; I < 7; ++I)
	{
		G.Do("hit", I % 3);
	}
	G.M.RemovePlayer(2);
	G.M.Keep("person2", 0);
	const std::string Good = G.M.Save();
	std::vector<std::string> Notes;
	Game Other(Original, 1);
	const State Before = Other.M.Get();
	EXPECT(!Other.M.Load("", Notes) && !Other.M.Load("something else", Notes));
	EXPECT(Other.M.Get() == Before);
	Machine Empty;
	EXPECT(!Empty.Load(Good, Notes));

	Dice D(3);
	int Loaded = 0;
	for (int I = 0; I < 20000; ++I)
	{
		std::string Text = Good;
		for (int Edits = 1 + D.Roll(3); Edits > 0 && !Text.empty(); --Edits)
		{
			const std::size_t At = std::size_t(D.Roll(int(Text.size())));
			switch (D.Roll(5))
			{
			case 0: Text[At] = char(D.Roll(256)); break;
			case 1: Text.erase(At, std::size_t(1 + D.Roll(9))); break;
			case 2: Text.insert(At, D.Chance(50) ? "-99999999999999999999" : "4294967295"); break;
			case 3: Text.insert(At, Text.substr(At / 2, 40)); break;
			default: Text.resize(At); break;
			}
		}
		Machine M(G.P);
		Notes.clear();
		if (!M.Load(Text, Notes))
		{
			continue;
		}
		++Loaded;
		const State& S = M.Get();
		bool bSound = S.Steps.size() == G.P->Steps.size() && S.Deadlines.size() == S.Steps.size() * 2 && M.NumKept() <= 4;
		bSound = bSound && (S.Quests[0] != QuestStatus::Active || S.Runs[0] > 0); // otherwise nobody is shown the quest
		for (const int R : M.TakeKept("person2"))
		{
			bSound = bSound && R >= 0 && R < int(G.P->Rewards.size());
		}
		for (std::size_t F = 0; F < G.P->SharedFacts.size(); ++F)
		{
			const Fact& Mine = G.P->Facts[std::size_t(G.P->SharedFacts[F])];
			bSound = bSound && S.Shared[F] >= Mine.Low && S.Shared[F] <= Mine.High;
		}
		for (std::size_t T = 0; T < S.Steps.size(); ++T)
		{
			bSound = bSound && S.Counts[T] >= 0 && S.Counts[T] < G.P->Steps[T].Times && (S.Crowds[T] & ~S.Present) == 0;
		}
		EXPECT(bSound);
		M.Advance(S.NowMs + 100000);
		M.AddPlayer("person1");
		for (int E = 0; E < 12; ++E)
		{
			M.Raise(E % int(G.P->Events.size()), E % 4);
		}
	}
	EXPECT(Loaded > 5000);
}
