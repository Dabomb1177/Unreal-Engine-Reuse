#include "QuestReference.h"

using namespace questtest;

namespace
{
const char* const Small = R"(players 1..3
world fact round "the round": 1..50 only rises
player fact holds: nothing | fuse = fuse
event press "press the button" if round >= 2
event walk_away
rule on player_left if player.holds == fuse do holds_left = true
fact holds_left: bool

quest lights "Turn on \"the\" lights"
  fact tries: 0..9 = 1
  start when round >= 3 and
    (holds_left or any(player.holds == fuse))
  reward points 100
  step first "The first"      # a comment
    on press 3 times if player.holds == fuse
    do tries += 1, player.holds = nothing
    hint "Press # it."
    reward key to player
  step second
    after first
    on walk_away by 2 or all players within 1.5m
    limit 2m
    failure retry from first do everyone.holds = random
  step third
    instead of second when tries > 5
    wait 0.5s
)";
}

TEST(ReadsEveryPartOfTheFormat)
{
	const std::shared_ptr<const Program> P = Read(Small);
	REQUIRE(P);
	EXPECT_EQ(P->MaxParty, 3);
	const Fact& Round = P->Facts[std::size_t(P->FindFact("round"))];
	EXPECT(Round.bWorld && Round.Direction == 1 && Round.High == 50 && Round.Default == 1 && Round.Label == "the round");
	const int Holds = P->FindFact("holds");
	EXPECT(P->Facts[std::size_t(Holds)].bPlayer && P->ValueText(Holds, P->Facts[std::size_t(Holds)].Default) == "fuse");
	const Quest& Q = P->Quests[0];
	EXPECT_EQ(Q.Title, "Turn on \"the\" lights");
	EXPECT_EQ(P->ConditionText(Q.StartWhen), "round >= 3 and (holds_left or any(player.holds == fuse))");
	const Step &First = P->Steps[0], &Second = P->Steps[1], &Third = P->Steps[2];
	EXPECT(First.Times == 3 && First.Effects.size() == 2 && First.Rewards.size() == 1 && First.Hints[0] == "Press # it.");
	EXPECT(Second.Crowd == 2 && Second.bCrowdAtMostAll && Second.WindowMs == 90000 && Second.LimitMs == 120000);
	EXPECT(Second.Failure == OnFail::RetryFrom && Second.RetryFrom == 0 && Second.FailEffects[0].How == Change::Random);
	EXPECT(Third.WaitMs == 500 && Third.InsteadOf == 1 && Third.After == Second.After);
}

TEST(SaysExactlyWhereAMistakeIs)
{
	struct Case
	{
		const char* Text;
		int Line, Column;
		const char* Message;
	};
	const Case Cases[] = {
		{"fact Door: bool", 1, 6, "lower case"},
		{"fact step: bool", 1, 6, "word of the format"},
		{"fact door: bool\nfact door: bool", 2, 6, "already the name"},
		{"fact door: 5..5", 1, 12, "higher"},
		{"fact door: red", 1, 15, "expected"},
		{"fact door: bool = 3", 1, 19, "true or false"},
		{"fact n: 0..5 = 9", 1, 16, "only goes from"},
		{"fact door: bool only rises", 1, 17, "world facts"},
		{"event e if dor\nfact door: bool", 1, 12, "did you mean door"},
		{"event e if door == 1\nfact door: bool", 1, 20, "true or false"},
		{"event e if player.door\nfact door: bool", 1, 12, "door"},
		{"player fact p: bool\nworld event e if player.p", 2, 18, "no single player"},
		{"players 0..4", 1, 9, "from 1 to 16"},
		{"quest q\n  step a\n    after b\n    wait 1s", 3, 11, "no step b"},
		{"quest q\n  step a\n    after a\n    wait 1s", 3, 11, "after itself"},
		{"quest q\n  step a\n    after b\n    wait 1s\n  step b\n    after a\n    wait 1s", 2, 3, "waits for it"},
		{"quest q\n  step a", 2, 3, "needs one line that finishes it"},
		{"quest q\n  step a\n    wait 1s\n    wait 2s", 4, 5, "already has such a line"},
		{"quest q\n  step a\n    wait 1x", 3, 10, "write times as"},
		{"event e\nquest q\n  step a\n    on e\n    limit 5s", 3, 3, "say what happens then"},
		{"event e\nquest q\n  step a\n    on e\n    failure retry", 3, 3, "no limit"},
		{"event e\nquest q\n  step a\n    on e 2 times by all players", 4, 18, "not both"},
		{"world fact w: bool\nquest q\n  step a\n    wait 1s\n    do w = true", 5, 8, "only the game changes it"},
		{"player fact p: bool\nquest q\n  step a\n    wait 1s\n    do player.p = true", 5, 8, "no single player"},
		{"quest q\n  step a\n    optional\n    wait 1s", 1, 1, "not optional"},
		{"quest q\n  repeatable\n  step a\n    wait 1s", 1, 1, "start on EVENT"},
		{"quest q \"never closed\n  step a\n    wait 1s", 1, 9, "\""},
		{"quest q\n  stp a\n    wait 1s", 2, 3, "did you mean step"},
		{"event e if (true\nquest q\n  step a\n    on e", 1, 13, "expected a condition"},
	};
	for (const Case& Mine : Cases)
	{
		const ParseResult Result = Parse(Mine.Text);
		const std::string Errors = ErrorsOf(Result);
		const bool bFound = std::any_of(Result.Errors.begin(), Result.Errors.end(), [&](const ParseError& E)
			{ return E.Line == Mine.Line && E.Column == Mine.Column && E.Message.find(Mine.Message) != std::string::npos; });
		if (Result.Quests || !bFound)
		{
			coretest::Fail(__FILE__, __LINE__, std::string(Mine.Text) + "\nshould say \"" + Mine.Message + "\" at " + std::to_string(Mine.Line) +
				":" + std::to_string(Mine.Column) + " but says\n" + Errors);
		}
	}
}

TEST(ReportsSeveralMistakesAtOnceInOrder)
{
	const ParseResult Result = Parse("fact A: bool\nfact b: 3..1\nquest q\n  step s\n    on nothing\n    after zz\n");
	EXPECT_EQ(Result.Errors.size(), 4u);
	for (std::size_t I = 1; I < Result.Errors.size(); ++I)
	{
		EXPECT(Result.Errors[I - 1].Line <= Result.Errors[I].Line);
	}
}

TEST(RefusesWhatIsTooLarge)
{
	EXPECT(!Parse(std::string(2 << 20, '#')).Quests);
	std::string Many;
	for (int I = 0; I < 2000; ++I)
	{
		Many += "fact f" + std::to_string(I) + ": bool\n";
	}
	const ParseResult Facts = Parse(Many);
	EXPECT(!Facts.Quests && Facts.Errors.size() <= 50);
	EXPECT(!Parse("event e if " + std::string(5000, '(') + "true" + std::string(5000, ')')).Quests);
	std::string Long = "event e if true";
	for (int I = 0; I < 5000; ++I)
	{
		Long += " or true";
	}
	EXPECT(!Parse(Long).Quests);
	EXPECT(!Parse(std::string("quest q\0q", 9)).Quests);
	EXPECT(!Parse("quest q\n  step a\n    wait 99999999999999999999h").Quests);
}

TEST(SurvivesAnythingAndKeepsWhatItAccepts)
{
	Dice D(7);
	const std::string Alphabet = "abcq_ \t\n\"\\#().,|=<>!+-:0123456789\x01\xff";
	const std::vector<std::string> Words{"players", "world", "player", "fact", "event", "rule", "on", "if", "do", "quest", "step", "after",
		"when", "wait", "limit", "failure", "retry", "from", "skip", "instead", "of", "choice", "by", "all", "within", "times", "count(",
		"any(", "done(", "random", "everyone.", "player.", "reward", "to", "hint", "repeatable", "start", "\n", "\n    ", "and", "or", "not",
		"1s", "99999999999", "-5", "..", "|", "=="};
	int Accepted = 0, Tried = 0;
	for (int Seed = 0; Seed < 6000; ++Seed)
	{
		std::string Text = Seed % 3 == 0 ? std::string(Small) : Writer(std::uint64_t(Seed), Seed % 2 == 0).Write();
		for (int Edits = 1 + D.Roll(4); Edits > 0 && !Text.empty(); --Edits)
		{
			const std::size_t At = std::size_t(D.Roll(int(Text.size())));
			const std::size_t Line = Text.rfind('\n', At) + 1, Next = std::min(Text.size(), Text.find('\n', At)) + 1;
			switch (D.Roll(6))
			{
			case 0: Text[At] = Alphabet[std::size_t(D.Roll(int(Alphabet.size())))]; break;
			case 1: Text.erase(At, std::size_t(1 + D.Roll(6))); break;
			case 2: Text.insert(At, " " + D.Pick(Words) + " "); break;
			case 3: Text.erase(Line, Next - Line); break;
			case 4: Text.insert(Line, Text.substr(Line, Next - Line)); break;
			default: Text.resize(At); break;
			}
		}
		++Tried;
		const ParseResult Result = Parse(Text);
		EXPECT(bool(Result.Quests) == Result.Errors.empty());
		const int Lines = 1 + int(std::count(Text.begin(), Text.end(), '\n'));
		for (const ParseError& E : Result.Errors)
		{
			EXPECT(E.Line >= 1 && E.Line <= Lines + 1 && E.Column >= 1 && !E.Message.empty());
		}
		if (!Result.Quests)
		{
			continue;
		}
		++Accepted;
		const Program& P = *Result.Quests;
		Machine M(Result.Quests, std::uint64_t(Seed));
		for (int I = 0; I < 40; ++I)
		{
			const int Event = D.Roll(int(P.Events.size()) + 2) - 1, Fact = D.Roll(int(P.Facts.size()) + 2) - 1, Slot = D.Roll(MaxPlayers + 4) - 2;
			switch (D.Roll(6))
			{
			case 0: M.AddPlayer(D.Chance(50) ? "" : "k" + std::to_string(D.Roll(6))); break;
			case 1: M.RemovePlayer(Slot); break;
			case 2: M.Advance(M.Get().NowMs + D.Roll(100000) - 50000); break;
			case 3: M.SetFact(Fact, Slot, std::int32_t(D.Next())); break;
			default: M.Raise(Event, Slot); break;
			}
			EXPECT(!M.WasEndless() || !P.Quests.empty());
		}
		for (int S = -1; S <= int(P.Steps.size()); ++S)
		{
			M.Explain(S);
		}
		std::vector<std::string> Notes;
		Machine Copy(Result.Quests);
		EXPECT(Copy.Load(M.Save(), Notes) && Notes.empty());
	}
	std::printf("  %d of %d damaged quest files were still valid\n", Accepted, Tried);
	EXPECT(Accepted > 200 && Accepted < Tried);
}
