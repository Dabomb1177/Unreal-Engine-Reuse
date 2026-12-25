#include "QuestReference.h"

#include <chrono>
#include <fstream>
#include <iterator>

using namespace questtest;
using What = Problem::What;

namespace
{
std::string ReadFile(const std::string& Name)
{
	std::string Path = __FILE__;
	Path = Path.substr(0, Path.find_last_of("/\\") + 1) + "../" + Name;
	std::ifstream File(Path, std::ios::binary);
	return std::string((std::istreambuf_iterator<char>(File)), std::istreambuf_iterator<char>());
}

/** The first problem of a kind: its length, then its trace. Empty if there is none. */
std::string Find(const CheckReport& Report, What Kind)
{
	for (const Problem& Mine : Report.Problems)
	{
		if (Mine.Kind == Kind)
		{
			std::string Text = std::to_string(Mine.Length) + (Mine.bError ? " error" : " warning");
			for (const TraceStep& Step : Mine.Trace)
			{
				Text += " | " + Step.Text;
			}
			return Text;
		}
	}
	return "";
}

std::string Find(const std::string& Text, What Kind)
{
	const std::shared_ptr<const Program> P = Read(Text);
	return P ? Find(Check(P), Kind) : "";
}

std::string AllProblems(const std::string& Text)
{
	const std::shared_ptr<const Program> P = Read(Text);
	return P ? Check(P).Text(*P, "test") : "";
}

bool Passes(const std::string& Text)
{
	const std::shared_ptr<const Program> P = Read(Text);
	return P && Check(P).Passed();
}
}

// ---------------------------------------------------------------------- planted mistakes

TEST(FindsAKeyThatLeavesWithItsPlayer)
{
	const std::string Text = R"(players 1..4
fact fuse_taken: bool
player fact has_fuse: bool
event take_fuse if not fuse_taken
event use_box
rule on take_fuse do player.has_fuse = true, fuse_taken = true
quest lights
  step fix
    on use_box if player.has_fuse
)";
	EXPECT_EQ(Find(Text, What::DeadEnd), "2 error | 2 players start | player 1: take_fuse | player 1 leaves");
	EXPECT(Passes(Text + "rule on player_left if player.has_fuse do fuse_taken = false\n"));
}

TEST(FindsAStepThatNeedsMorePlayersThanThereAre)
{
	const std::string Text = "players 1..4\nevent pull\nquest q\n  step both\n    on pull by 2 players\n";
	EXPECT_EQ(Find(Text, What::DeadEnd), "0 error | 1 player starts");
	EXPECT(Passes("players 1..4\nevent pull\nquest q\n  step both\n    on pull by 2 or all players\n"));
	EXPECT(!Passes("players 2..4\nevent pull\nquest q\n  step both\n    on pull by 3 players\n"));
	EXPECT(Passes("players 2..4\nevent pull\nquest q\n  step both\n    on pull by 2 players\n"));
}

TEST(FindsACharacterWhoDiesTooEarly)
{
	const std::string Before = "world fact doctor_alive: bool = true only falls\nevent talk\nevent read\nquest q\n  step ask\n    on talk if doctor_alive\n";
	EXPECT_EQ(Find(Before, What::DeadEnd), "1 error | 1 player starts | the game sets doctor_alive to false");
	EXPECT(Passes(Before + "  step diary\n    instead of ask when not doctor_alive\n    on read\n"));
}

TEST(FindsADeadEndThatDependsOnlyOnTime)
{
	// The bell has to ring while the door is open, and the wait only helps if it began early enough.
	const std::string Found = AllProblems(R"(event open
event light
fact lit: bool
quest q
  step door
    on open
  step torch
    on light
  step burn
    after torch
    wait 3s
    do lit = true
  step leave
    after door
    when lit
    limit 5s
    failure ends quest
)");
	EXPECT(Found.find("warning: [dead-end]") != std::string::npos && Found.find("only wait for the time to run out") != std::string::npos);
	EXPECT(Found.find("nothing happens for 2 s") != std::string::npos);
}

TEST(FindsStepsAndConditionsThatCannotBe)
{
	const std::string Unreachable = AllProblems(R"(event go
fact mode: a | b | c
quest q
  step first
    on go
    do mode = b
  step second
    optional
    after first
    only if mode == c
    on go
  step third
    optional
    after second
    on go
)");
	EXPECT(Unreachable.find("test:7:1: error: [never-reached] step q.second can never begin") != std::string::npos);
	EXPECT(Unreachable.find("third") == std::string::npos); // only the first cause is worth reading
	const std::string Contradiction = AllProblems(R"(event go
world fact round: 1..50
quest q
  step first
    on go if round > 10 and round < 5
)");
	EXPECT(Contradiction.find("test:5:14: error: [contradiction] no values can make this true: round > 10 and round < 5") != std::string::npos);
	EXPECT(!Passes("event go\nplayer fact a: 0..3\nquest q\n  step s\n    on go if all(player.a > 1) and any(player.a == 0)\n"));
	EXPECT(Passes("event go\nworld player fact a: 0..3\nquest q\n  step s\n    on go if any(player.a > 1) and any(player.a == 0)\n") == false); // alone
	EXPECT(Passes("players 2\nevent go\nworld player fact a: 0..3\nquest q\n  step s\n    on go if any(player.a > 1) and any(player.a == 0)\n"));
}

TEST(FindsRewardsThatAreHeldBack)
{
	const std::string Text = R"(event left
event right
quest q
  step a
    on left
    reward key to everyone
  step b
    on right
    reward key to everyone
)";
	EXPECT_EQ(Find(Text, What::RewardTwice), "2 error | 1 player starts | player 1: right | player 1: left");
	std::string Points = Text;
	for (std::size_t At = 0; (At = Points.find("reward key", At)) != std::string::npos; At += 5)
	{
		Points.replace(At, 10, "reward points 10");
	}
	EXPECT(Passes(Points)); // amounts add up
	// Doing the same step again never gives its reward again, so only the other one is held back.
	const std::string Again = AllProblems(R"(players 1
event dig
event trade
event leave
event cave_in
quest q
  step dig_out
    on dig
    reward key
  step buy
    only if done(dig_out)
    on trade
    reward key
  step escape
    after dig_out
    on leave
    fail on cave_in
    failure retry from dig_out
)");
	EXPECT(Again.find("test:13:1: error: [reward-twice]") != std::string::npos);
	EXPECT_EQ(Again.find("reward-twice"), Again.rfind("reward-twice"));
}

TEST(FindsRacesBetweenTwoPlayers)
{
	// Whoever breaks the vase first locks the other one out of the note under it.
	EXPECT_EQ(Find(R"(players 1..2
fact vase: whole | broken
event break_vase
event read_note if vase == whole
rule on break_vase do vase = broken
quest q
  step note
    on read_note
)", What::Race), "2 error | 1 player starts | player 2 joins | player 1: break_vase | player 2: read_note");
	// A count that is started anew by the other player.
	EXPECT_EQ(Find(R"(players 1..2
event dig
event cave_in
quest q
  step tunnel
    on dig 3 times
    fail on cave_in
    failure retry
  step leave
    optional
    when done(tunnel)
    do lost = true
  step rescue
    only if not lost
    on cave_in
fact lost: bool
)", What::Race), "2 error | 1 player starts | player 2 joins | player 1: dig, 2 times | player 1: dig | player 2: cave_in");
	// What decides here is only looked at by whoever comes second.
	EXPECT_EQ(Find(R"(players 2
world player fact side: left | right
event enter
event finish
quest q
  start on enter
  step s
    on finish
    fail on enter if player.side == right
    failure ends quest
)", What::Race), "2 error | 2 players start | the game sets player 2's side to right | player 1: enter | player 2: enter");
	// Turning a dial at the same time loses nothing.
	EXPECT_EQ(Find(R"(players 1..2
fact dial: red | green
event turn_red
event turn_green
event pull
rule on turn_red do dial = red
rule on turn_green do dial = green
quest q
  step code
    on pull if dial == green
)", What::Race), "");
}

TEST(FindsStepsThatChangeEachOtherForever)
{
	EXPECT_EQ(Find(R"(event go
quest q
  step before
    on go
  step flip
    after before
    only if not active(flop)
    on go
  step flop
    only if active(flip)
    on go
)", What::Endless), "1 error | 1 player starts | player 1: go");
	EXPECT_EQ(Find("event go\nquest q\n  step flip\n    only if not active(flip)\n    on go\n", What::Endless), "0 error | 1 player starts");
}

TEST(CountsLargeNumbersAsOneAction)
{
	const std::shared_ptr<const Program> P = Read("players 1..4\nevent kill\nevent run\nevent leave\nfact gone: bool\nrule on run do gone = true\nquest q\n  step k\n"
		"    on kill 500 times\n  step s\n    after k\n    on leave if not gone\n");
	REQUIRE(P);
	const CheckReport Report = Check(P);
	EXPECT_EQ(Find(Report, What::DeadEnd), "1 error | 1 player starts | player 1: run");
	EXPECT(Report.States < 50);
}

TEST(NeverClaimsMoreThanItTried)
{
	std::string Text = "players 1..4\n";
	for (int I = 0; I < 12; ++I)
	{
		const std::string Name = std::to_string(I);
		Text += "fact n" + Name + ": 0..20\nevent more" + Name + "\nrule on more" + Name + " do n" + Name + " += 1\n";
	}
	Text += "quest q\n";
	for (int I = 0; I < 12; ++I)
	{
		Text += "  step s" + std::to_string(I) + "\n    when n" + std::to_string(I) + " == 20\n";
	}
	const std::shared_ptr<const Program> P = Read(Text);
	REQUIRE(P);
	CheckOptions Options;
	Options.MaxStates = 5000;
	const CheckReport Report = Check(P, Options);
	EXPECT(!Report.bComplete && !Report.Passed() && Report.Limits.size() == 1);
	EXPECT(Report.States <= 5100);
	const std::string Words = Report.Text(*P, "big");
	EXPECT(Words.find("NOT every way of playing was tried") != std::string::npos && Words.find("FAIL") != std::string::npos);
	EXPECT(Words.find("PASS") == std::string::npos);
	for (const Problem& Mine : Report.Problems)
	{
		EXPECT(Mine.Kind != What::NeverReached && Mine.Kind != What::DeadEnd); // nothing of that is known
	}
	// A range that is far too long to follow is admitted too.
	Options.MaxStates = 1000;
	const std::shared_ptr<const Program> Long = Read("event go\nfact n: 0..1000000\nrule on go do n += 1\nquest q\n  step s\n    when n == 900000\n");
	REQUIRE(Long);
	EXPECT(!Check(Long, Options).Passed() && Check(Long, Options).Limits.size() == 2);
	EXPECT(!Check(nullptr).Passed());
}

// ---------------------------------------------------------------------- against the exhaustive search

namespace
{
int CostOf(const CheckReport& Report, What Kind)
{
	int Least = Exhaustive::Never;
	for (const Problem& Mine : Report.Problems)
	{
		Least = Mine.Kind == Kind ? std::min(Least, Mine.Length) : Least;
	}
	return Least;
}

/** Everything in which the checker differs from the exhaustive search. */
std::string Compare(const std::shared_ptr<const Program>& P, const std::string& Text, const Exhaustive& Full, const CheckReport& Report)
{
	std::string Wrong;
	const auto Expect = [&](bool bRight, const std::string& Message) { Wrong += bRight ? "" : "; " + Message; };
	const auto Has = [&](std::string_view Word) { return Text.find(Word) != std::string::npos; };
	Expect(Report.bComplete, "not complete");
	// The checker leaves out timers of another quest that has no influence, so with two quests its ways may be shorter.
	const auto Same = [&](int Mine, int Its) { return Mine == Its || (P->Quests.size() > 1 && Mine < Its && Its != Exhaustive::Never); };
	if (Full.EndlessCost != Exhaustive::Never)
	{
		Expect(Same(CostOf(Check(P), What::Endless), Full.EndlessCost), "endless"); // it may lie in the other quest
		return Wrong;
	}
	Expect(Same(CostOf(Report, What::DeadEnd), Full.DeadCost), "dead end after " + std::to_string(CostOf(Report, What::DeadEnd)) +
		" instead of " + std::to_string(Full.DeadCost));
	std::map<int, int> HeldBack;
	std::set<std::pair<int, int>> Races;
	std::set<int> Never;
	for (const Problem& Mine : Report.Problems)
	{
		if (!Mine.Trace.empty())
		{
			Machine Game;
			Expect(Play(P, Mine, Game), std::string("a trace cannot be played: ") + NameOf(Mine.Kind));
			if (Mine.Kind == What::DeadEnd)
			{
				const bool bDead = Full.IsDead(Game.Get());
				Expect(bDead, "a trace does not end in a dead end");
				// A fact that the game has not set yet counts as if it had any value.
				Expect(!bDead || (Mine.bError && (Has("world fact") || Has("world player"))) || Full.FailsByItself(Game.Get()) != Mine.bError,
					"error or warning");
			}
			if (Mine.Kind == What::RewardTwice)
			{
				const auto It = std::find_if(P->Rewards.begin(), P->Rewards.end(), [&](const Reward& R) { return R.Line == Mine.Line; });
				const int Index = int(It - P->Rewards.begin());
				const std::vector<int>& Held = Game.HeldBack();
				Expect(std::count(Held.begin(), Held.end(), Index) != 0 || Mine.Trace.back().Kind == Act::Begin, "the wrong reward");
				HeldBack[Index] = Mine.Length;
			}
			if (Mine.Kind == What::Race && Mine.bError)
			{
				const int A = Mine.Trace[Mine.Trace.size() - 2].Index, B = Mine.Trace.back().Index;
				Races.insert({std::min(A, B), std::max(A, B)});
			}
		}
		if (Mine.Kind == What::NeverReached)
		{
			Never.insert(Mine.Step);
			const bool bBegins = Mine.Message.find("can begin") != std::string::npos;
			Expect(!Full.Done.count(Mine.Step) && bool(Full.Running.count(Mine.Step)) == bBegins, "a step is reached after all");
		}
	}
	bool bSameRewards = HeldBack.size() == Full.HeldBack.size();
	for (const auto& [Reward, Cost] : Full.HeldBack)
	{
		bSameRewards = bSameRewards && HeldBack.count(Reward) && Same(HeldBack[Reward], Cost);
	}
	Expect(bSameRewards, "rewards that are held back");
	if (!Has("wait") && !Has("limit") && !Has("within") && !Has("random"))
	{
		Expect(Races == Full.RuinousRaces(P), "races");
	}
	const bool bExplained = !Never.empty() || CostOf(Report, What::Contradiction) != Exhaustive::Never || Full.Running.empty();
	Expect(bExplained || Full.Done.size() == std::size_t(P->Quests[0].NumSteps), "a step that is never done is not reported");
	return Wrong;
}
}

TEST(AgreesWithTheExhaustiveSearch)
{
	int Compared = 0, Dead = 0, TooLarge = 0;
	double Full = 0, Reduced = 0, FullMs = 0, ReducedMs = 0;
	const auto Now = [] { return std::chrono::steady_clock::now(); };
	const auto Since = [&](auto Start) { return std::chrono::duration<double, std::milli>(Now() - Start).count(); };
	std::vector<int> Seeds{129862, 141705, 159699, 162614, 170529, 221234, 225231, 32071, 315772, 344162, 388375, 537521, 656326}; // rare cases
	for (int Seed = 0; Seed < 400; ++Seed)
	{
		Seeds.push_back(Seed);
	}
	for (const int Seed : Seeds)
	{
		const std::string Text = Writer(std::uint64_t(Seed), false).Write();
		const std::shared_ptr<const Program> P = Parse(Text).Quests;
		if (!P)
		{
			continue;
		}
		const auto Before = Now();
		const Exhaustive All(P, 0, 6000);
		if (!All.bComplete)
		{
			++TooLarge;
			continue;
		}
		const auto Between = Now();
		CheckOptions Options;
		Options.OnlyQuest = 0;
		Options.MaxProblems = 1000;
		const CheckReport Report = Check(P, Options);
		FullMs += std::chrono::duration<double, std::milli>(Between - Before).count();
		ReducedMs += Since(Between);
		Full += double(All.States);
		Reduced += double(Report.States);
		Dead += CostOf(Report, What::DeadEnd) != Exhaustive::Never;
		++Compared;
		const std::string Wrong = Compare(P, Text, All, Report);
		if (!Wrong.empty())
		{
			coretest::Fail(__FILE__, __LINE__, "seed " + std::to_string(Seed) + Wrong + "\n" + Text + Report.Text(*P, "random"));
			return;
		}
	}
	std::printf("  %d random quests, %d with dead ends, %d too large: %.0f states instead of %.0f, %.0f ms instead of %.0f ms\n", Compared, Dead,
		TooLarge, Reduced, Full, ReducedMs, FullMs);
	EXPECT(Compared > 350 && Dead > 100 && Compared - Dead > 100);
}

// ---------------------------------------------------------------------- looking ahead

TEST(KnowsWhetherAGameCanStillBeWon)
{
	const std::string Text = R"(players 1..2
fact fuse: in_cellar | carried | lost
player fact has_fuse: bool
event take_fuse "take the fuse" if fuse == in_cellar
event use_box "use the fuse box"
event drop_in_well
rule on take_fuse do player.has_fuse = true, fuse = carried
rule on drop_in_well if player.has_fuse do player.has_fuse = false, fuse = lost
quest q
  step fix
    on use_box if player.has_fuse
    hint "Look in the cellar."
  step rest
    after fix
    wait 30s
)";
	Game G(Text, 2);
	REQUIRE(G.P);
	EXPECT(LookAhead(G.M, 0).CanFinish == Outlook::Answer::Yes);
	EXPECT_EQ(MakeHint(G.M, 0, 0), "Look in the cellar.");
	EXPECT_EQ(MakeHint(G.M, 0, 1), "player 1: take the fuse");
	G.Do("take_fuse", 1);
	EXPECT_EQ(MakeHint(G.M, 0, 5), "player 2: use the fuse box");
	Game Unlucky(Text, 2);
	Unlucky.Do("take_fuse", 0);
	Unlucky.Do("drop_in_well", 0);
	EXPECT(LookAhead(Unlucky.M, 0).CanFinish == Outlook::Answer::No);
	EXPECT(LookAhead(G.M, 0, 1).CanFinish == Outlook::Answer::Unclear);
	G.Do("use_box", 1);
	G.Wait(10500);
	EXPECT_EQ(MakeHint(G.M, 0, 0), "wait 20 s");
	G.Wait(20000);
	EXPECT_EQ(G.Quest(), "completed");
	EXPECT(LookAhead(G.M, 0).CanFinish == Outlook::Answer::Yes);
	EXPECT_EQ(MakeHint(G.M, 0, 0), "");
	EXPECT(LookAhead(G.M, 7).CanFinish == Outlook::Answer::Unclear && MakeHint(Machine(), 0, 0).empty());
}

// ---------------------------------------------------------------------- the example

/** Agents copy from the README, so what it shows has to be right. */
TEST(TheReadmeTellsTheTruth)
{
	const std::string Readme = ReadFile("README.md");
	const auto Block = [&](const std::string& Fence, std::size_t& At)
	{
		At = Readme.find("\n" + Fence + "\n", At);
		const std::size_t From = At == std::string::npos ? Readme.size() : At + Fence.size() + 2;
		At = std::min(Readme.find("\n```", From), Readme.size());
		return From < At ? Readme.substr(From, At + 1 - From) : "";
	};
	std::size_t At = 0;
	const std::string Stuck = Block("```quest-stuck", At);
	const std::shared_ptr<const Program> P = Read(Stuck);
	REQUIRE(P);
	At = Readme.find("It has found a way", At);
	EXPECT_EQ(Block("```", At), Check(P).Text(*P, "MyMap.quest"));
	std::size_t FixAt = At + 4;
	std::string Fixed = Stuck;
	Fixed.insert(Fixed.find("quest lights"), Block("```", FixAt));
	EXPECT(Passes(Fixed));
	int Patterns = 0;
	for (std::size_t From = 0; From < Readme.size();)
	{
		const std::string Text = Block("```quest", From);
		EXPECT(Text.empty() || Passes(Text));
		Patterns += !Text.empty();
	}
	EXPECT(Patterns >= 2);
}

TEST(TheExampleQuestPassesTheChecker)
{
	const std::string Text = ReadFile("Examples/the_long_night.quest");
	const std::shared_ptr<const Program> P = Read(Text);
	REQUIRE(P);
	EXPECT(P->Quests[0].NumSteps >= 15 && P->MaxParty == 4);
	const auto Start = std::chrono::steady_clock::now();
	const CheckReport Report = Check(P);
	const double Ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - Start).count();
	std::printf("  %d steps for 1 to 4 players: %lld states, %lld actions tried in %.0f ms\n", int(P->Steps.size()), (long long)Report.States,
		(long long)Report.Actions, Ms);
	EXPECT(Report.Passed() && Report.Problems.empty());
	if (!Report.Passed())
	{
		std::printf("%s", Report.Text(*P, "the_long_night.quest").c_str());
	}
	// The checker is not blind: one line written wrongly is found.
	const auto With = [&](const std::string& Old, const std::string& New)
	{
		const std::size_t At = Text.find(Old);
		EXPECT(At != std::string::npos);
		return At == std::string::npos ? Text : std::string(Text).replace(At, Old.size(), New);
	};
	EXPECT(!Passes(With("rule on put_down or player_left if player.holds == fuse", "rule on put_down if player.holds == fuse")));
	EXPECT(!Passes(With("    instead of ask_doctor when not doctor_alive\n", "    after repair_panel\n    optional\n")));
	EXPECT(!Passes(With("by 3 or all players", "by 3 players")));
}

TEST(TheExampleCanAlwaysBeFinishedWhateverPlayersDo)
{
	const std::shared_ptr<const Program> P = Read(ReadFile("Examples/the_long_night.quest"));
	REQUIRE(P);
	int Hints = 0;
	for (int Seed = 0; Seed < 6; ++Seed)
	{
		Dice D(std::uint64_t(Seed) + 77);
		Machine M(P, std::uint64_t(Seed));
		for (int I = 0; I <= Seed % 4; ++I)
		{
			M.AddPlayer("");
		}
		// First everyone does what they like, then they follow the hints.
		for (int I = 0; I < 300 && M.Get().Quests[0] != QuestStatus::Completed; ++I)
		{
			const int Slot = D.Roll(4), Players = std::popcount(M.Get().Present);
			const int Way = D.Roll(40);
			Way == 0 && Players < 4 ? void(M.AddPlayer("")) : Way == 1 && Players > 1 ? void(M.RemovePlayer(Slot)) :
				Way < 8 ? void(M.SetFact(D.Roll(int(P->Facts.size())), Slot, D.Roll(6))) : Way < 12 ? void(M.Advance(M.Get().NowMs + D.Roll(20000))) :
				void(M.Raise(D.Roll(int(P->Events.size())), Slot));
		}
		for (int Guard = 0; Guard < 60 && M.Get().Quests[0] != QuestStatus::Completed; ++Guard)
		{
			const Outlook Ahead = LookAhead(M, 0);
			EXPECT(Ahead.CanFinish == Outlook::Answer::Yes && !Ahead.Next.empty());
			EXPECT(!MakeHint(M, 0, 9).empty());
			++Hints;
			for (const TraceStep& Step : Ahead.Next)
			{
				M.Advance(Step.AtMs);
				for (int I = 0; I < Step.Times; ++I)
				{
					Step.Kind == Act::Event ? void(M.Raise(Step.Index, Step.Player)) :
						Step.Kind == Act::SetFact ? void(M.SetFact(Step.Index, Step.Player, Step.Value)) : void();
				}
			}
		}
		EXPECT(M.Get().Quests[0] == QuestStatus::Completed);
	}
	std::printf("  6 games finished with %d looks ahead\n", Hints);
}
