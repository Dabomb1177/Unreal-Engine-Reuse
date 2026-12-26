#include "QuestReference.h"

#include <chrono>

using namespace questtest;

TEST(AgreesWithTheSimpleInterpreter)
{
	int Actions = 0, Endless = 0;
	for (int Seed = 0; Seed < 2500; ++Seed)
	{
		const std::string Text = Writer(std::uint64_t(Seed) + 1000000, Size::Big).Write();
		const ParseResult Parsed = Parse(Text);
		if (!Parsed.Quests)
		{
			continue;
		}
		const Program& P = *Parsed.Quests;
		SameLuck Mine(P, std::uint64_t(Seed)), Its(P, std::uint64_t(Seed));
		Machine M(Parsed.Quests);
		M.SetChooser(&Mine);
		M.SetState(Machine::Fresh(P));
		M.Restart();
		M.TakeOutputs();
		Simple S(P, Its);
		Dice D(std::uint64_t(Seed) + 5);
		std::vector<std::pair<int, int>> Given;
		std::string History;
		EXPECT_EQ(M.WasEndless(), S.bEndless);
		for (int Act = 0; Act < 60 && !S.bEndless; ++Act)
		{
			const int Slot = D.Roll(4), Event = D.Roll(int(P.Events.size())), Fact = D.Roll(int(P.Facts.size()));
			const int Way = D.Roll(20);
			if (Way == 0 && int(S.Players.size()) < P.MaxParty)
			{
				const int New = M.AddPlayer("");
				S.Join(New);
				History += " join" + std::to_string(New);
			}
			else if (Way == 1 && S.Players.count(Slot))
			{
				M.RemovePlayer(Slot);
				S.Leave(Slot);
				History += " leave" + std::to_string(Slot);
			}
			else if (Way < 5)
			{
				const std::int64_t To = M.Get().NowMs + D.Roll(6);
				M.Advance(To);
				S.Advance(To);
				History += " to" + std::to_string(To);
			}
			else if (Way < 8 && P.Facts[std::size_t(Fact)].bWorld && (!P.Facts[std::size_t(Fact)].bPlayer || S.Players.count(Slot)))
			{
				const reuse::questgraph::Fact& F = P.Facts[std::size_t(Fact)];
				const int Value = F.Low + D.Roll(F.High - F.Low + 1), Of = F.bPlayer ? Slot : None;
				M.SetFact(Fact, Of, Value);
				S.SetFact(Fact, Of, Value);
				History += " " + F.Name + "=" + std::to_string(Value);
			}
			else if (!P.Events[std::size_t(Event)].bBuiltIn && (P.Events[std::size_t(Event)].bWorld || S.Players.count(Slot)))
			{
				const int Who = P.Events[std::size_t(Event)].bWorld ? None : Slot;
				M.Raise(Event, Who);
				S.Raise(Event, Who);
				History += " " + P.Events[std::size_t(Event)].Name + ":" + std::to_string(Who);
			}
			++Actions;
			for (const Output& O : M.TakeOutputs())
			{
				if (O.Kind == Output::What::Reward)
				{
					Given.push_back({O.Index, O.Slot});
				}
			}
			if (M.WasEndless() || S.bEndless)
			{
				if (M.WasEndless() != S.bEndless)
				{
					coretest::Fail(__FILE__, __LINE__, "seed " + std::to_string(Seed) + (S.bEndless ? " never ends after" : " ends after") + History + "\n" + Text);
				}
				++Endless;
				break; // where each of them stopped says nothing
			}
			bool bSame = Given == S.Given && M.Get().NowMs == S.Now;
			for (const auto& [Key, Value] : S.Facts)
			{
				bSame = bSame && (Key.second != None && !S.Players.count(Key.second) ? true : M.Value(Key.first, Key.second) == Value);
			}
			for (int I = 0; I < int(P.Quests.size()); ++I)
			{
				bSame = bSame && S.QuestIs(I, M.Get().Quests[std::size_t(I)]);
			}
			for (int I = 0; I < int(P.Steps.size()); ++I)
			{
				std::uint32_t Crowd = 0;
				for (const int Player : S.Crowds[I])
				{
					Crowd |= 1u << Player;
				}
				bSame = bSame && S.StepIs(I, M.Get().Steps[std::size_t(I)]) && S.Counts[I] == M.Get().Counts[std::size_t(I)] &&
					Crowd == M.Get().Crowds[std::size_t(I)];
				for (const bool bWindow : {false, true})
				{
					const auto Timer = S.Timers.find(I * 2 + bWindow);
					bSame = bSame && M.DeadlineOf(I, bWindow) == (Timer == S.Timers.end() ? TimerOff : Timer->second);
				}
			}
			if (!bSame)
			{
				coretest::Fail(__FILE__, __LINE__, "seed " + std::to_string(Seed) + " differs after" + History + "\n" + Text);
				return;
			}
		}
	}
	std::printf("  %d actions compared, %d random files ended in an endless loop\n", Actions, Endless);
	EXPECT(Actions > 50000);
}

TEST(LooksOnlyAtWhatAChangeTouches)
{
	std::string Text = "players 1..4\nevent go\n";
	const int NumQuests = 100, NumSteps = 10;
	for (int I = 0; I < NumQuests; ++I)
	{
		Text += "world fact w" + std::to_string(I) + ": 0..1000\n";
	}
	for (int Q = 0; Q < NumQuests; ++Q)
	{
		Text += "quest q" + std::to_string(Q) + "\n";
		for (int S = 0; S < NumSteps; ++S)
		{
			Text += "  step s" + std::to_string(S) + "\n    when w" + std::to_string(Q) + " >= " + std::to_string(S * 100 + 100) + "\n";
		}
	}
	Game G(Text, 4);
	REQUIRE(G.P);
	const std::uint64_t Before = G.M.Evaluations();
	G.M.SetFact(G.P->FindFact("w50"), None, 50);
	EXPECT_EQ(G.M.Evaluations() - Before, std::uint64_t(NumSteps));
	const auto Start = std::chrono::steady_clock::now();
	const int Changes = 200000;
	for (int I = 0; I < Changes; ++I)
	{
		G.M.SetFact(I % NumQuests, None, 1 + I % 90);
	}
	const double Ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - Start).count();
	std::printf("  %d steps in %d quests: one change looks at %d conditions and takes %.2f microseconds\n", NumQuests * NumSteps, NumQuests, NumSteps,
		Ms * 1000 / Changes);
	EXPECT(Ms < 5000);
}

TEST(CountsCrowdsAndWindows)
{
	Game G(R"(players 1..4
player fact zone: outside | altar
world player fact down: bool
event kill
event kneel
event go
rule on go do player.zone = altar
quest q
  step kills
    on kill 3 times if player.zone == altar
  step kneel_down
    after kills
    on kneel by 3 or all players within 10s if player.zone == altar
)", 2);
	REQUIRE(G.P);
	EXPECT(G.Do("kill") == Result::NoEffect);
	G.Do("go", 0);
	G.Do("kill", 0);
	EXPECT_EQ(G.Why("kills"), "waits for: kill (1 of 3)");
	G.Do("kill", 0);
	G.Do("kill", 1);
	EXPECT_EQ(G.Step("kills"), "running");
	G.Do("kill", 0);
	EXPECT_EQ(G.Step("kills"), "done");
	EXPECT_EQ(G.M.CrowdNeeded(1), 2);
	G.Do("go", 1);
	G.Do("kneel", 0);
	EXPECT(G.Do("kneel", 0) == Result::NoEffect);
	G.Wait(9999);
	EXPECT_EQ(G.M.Get().Crowds[1], 1u);
	G.Wait(1);
	EXPECT_EQ(G.M.Get().Crowds[1], 0u);
	G.Do("kneel", 1);
	const int Third = G.M.AddPlayer("person2");
	G.Do("kneel", 0);
	EXPECT_EQ(G.Step("kneel_down"), "running"); // now three are needed
	G.M.RemovePlayer(Third);
	EXPECT_EQ(G.Step("kneel_down"), "done");
	EXPECT_EQ(G.Quest(), "completed");
}

TEST(DoesNotWaitForPlayersWhoCannotTakePart)
{
	Game G(R"(players 1..4
world player fact down: bool
event kneel if not player.down
quest q
  step together
    on kneel by all players except player.down
  step two
    after together
    on kneel by 2 or all players except player.down within 10s
)", 4);
	REQUIRE(G.P);
	EXPECT_EQ(G.M.CrowdNeeded(0), 4);
	G.Do("kneel", 0);
	G.Do("kneel", 1);
	G.Set("down", "true", 2);
	EXPECT_EQ(G.M.CrowdNeeded(0), 3);
	EXPECT_EQ(G.Step("together"), "running");
	G.Set("down", "true", 0); // has done it already, so this one still counts
	EXPECT_EQ(G.M.CrowdNeeded(0), 3);
	G.Set("down", "false", 2);
	EXPECT_EQ(G.M.CrowdNeeded(0), 4);
	G.Set("down", "true", 2);
	EXPECT(G.Do("kneel", 2) == Result::NotNow);
	G.Set("down", "true", 3); // the last one who was missing
	EXPECT_EQ(G.Step("together"), "done");

	// When everybody is down nobody has done it, and that is not the same as everybody.
	G.Set("down", "true", 1);
	EXPECT_EQ(G.M.CrowdNeeded(1), 0);
	EXPECT_EQ(G.Step("two"), "running");
	G.Set("down", "false", 1);
	EXPECT_EQ(G.M.CrowdNeeded(1), 1);
	G.Do("kneel", 1);
	EXPECT_EQ(G.Quest(), "completed");
}

TEST(KeepsRewardsForPlayersWhoAreAway)
{
	const std::string Text = "event go\nquest q\n  reward trophy\n  step s\n    on go\n    reward points 5\n    reward points 7\n";
	Game G(Text, 1);
	REQUIRE(G.P);
	EXPECT(G.M.TakeKept("ada").empty());
	G.M.Keep("ada", 1);
	G.M.Keep("bob", 0);
	G.M.Keep("ada", 0);
	G.M.Keep("ada", 3); // no such reward
	G.M.Keep("ada", -1);
	G.M.Keep("", 1); // nobody can come back as nobody
	EXPECT_EQ(G.M.NumKept(), std::size_t(3));
	Game H(Text, 0);
	std::vector<std::string> Notes;
	EXPECT(H.M.Load(G.M.Save(), Notes) && Notes.empty());
	EXPECT(H.M.TakeKept("ada") == (std::vector<int>{1, 0}));
	EXPECT(H.M.TakeKept("ada").empty());
	EXPECT(H.M.TakeKept("bob") == std::vector<int>{0});
	EXPECT_EQ(H.M.NumKept(), std::size_t(0));

	for (int I = 0; I < 5000; ++I)
	{
		G.M.Keep("crowd" + std::to_string(I), 0);
	}
	EXPECT(G.M.NumKept() <= 1024 && G.M.TakeKept("crowd4999").size() == 1 && G.M.TakeKept("bob").empty());
	Machine Empty;
	Empty.Keep("ada", 0);
	EXPECT(Empty.TakeKept("ada").empty());
}

TEST(KnowsPeopleByCleanKeys)
{
	EXPECT_EQ(Machine::CleanKey("a\"b\\c\n\x01 d"), "abc d");
	const std::string Long(300, 'x');
	EXPECT_EQ(Machine::CleanKey(Long).size(), std::size_t(128));
	EXPECT(Machine::CleanKey(Long, 2) != Machine::CleanKey(Long) && Machine::CleanKey(Long, 2).size() == 128);
	EXPECT_EQ(Machine::CleanKey("ada", 12), "ada#12");
	// A letter of several bytes is never cut in half.
	const std::string Umlauts = "x" + [] { std::string All; for (int I = 0; I < 100; ++I) { All += "\xC3\xA4"; } return All; }();
	EXPECT_EQ(Machine::CleanKey(Umlauts).size(), std::size_t(127));
	EXPECT_EQ(Machine::CleanKey(Umlauts, 2).size(), std::size_t(127));
	for (const std::string& Key : {Long, Umlauts, std::string("\xFF\x80\xE2\x82"), Machine::CleanKey(Umlauts, 2)})
	{
		EXPECT_EQ(Machine::CleanKey(Machine::CleanKey(Key)), Machine::CleanKey(Key));
	}

	// The same person after a save, whatever the key looks like.
	const std::string Text = "player fact n: 0..9\nevent go\nrule on go do player.n += 1\nquest q\n  step s\n    on go 5 times\n";
	Game G(Text, 0);
	const int Slot = G.M.AddPlayer(Long);
	G.Do("go", Slot);
	EXPECT_EQ(G.M.AddPlayer(Long), Slot);
	Game H(Text, 0);
	std::vector<std::string> Notes;
	EXPECT(H.M.Load(G.M.Save(), Notes));
	EXPECT_EQ(H.M.AddPlayer(Long), Slot);
	EXPECT_EQ(H.M.KeyOf(Slot), Machine::CleanKey(Long));
	EXPECT_EQ(H.Fact("n", Slot), "1");
}

TEST(LimitsFailuresAndRetries)
{
	Game G(R"(event ring
event kill
event run
quest q
  fact tries: 0..9
  step bell
    on ring
  step fight
    after bell
    on kill 5 times
    limit 4m
    fail on run
    failure retry from bell do tries += 1
  step leave
    after fight
    on run
    limit 1s
    failure ends quest
)");
	REQUIRE(G.P);
	G.Do("ring");
	G.Do("kill");
	G.Wait(239999);
	EXPECT_EQ(G.Step("fight"), "running");
	G.Wait(1);
	EXPECT_EQ(G.Step("fight"), "open");
	EXPECT_EQ(G.Step("bell"), "running");
	EXPECT_EQ(G.Fact("tries"), "1");
	G.Do("ring");
	G.Do("run");
	EXPECT_EQ(G.Fact("tries"), "2");
	G.Do("ring");
	for (int I = 0; I < 5; ++I)
	{
		G.Do("kill");
	}
	EXPECT_EQ(G.Step("leave"), "running");
	G.Wait(5000);
	EXPECT_EQ(G.Quest(), "failed");
	EXPECT(G.Do("run") == Result::NoEffect);
}

TEST(RewiresAroundWhatIsGone)
{
	const std::string Text = R"(world fact doctor_alive: bool = true only falls
event talk
event read
event burn
event keep
quest q
  step ask
    on talk if doctor_alive
  step diary
    instead of ask when not doctor_alive
    on read
  step burn_it
    after ask
    choice fate
    on burn
  step keep_it
    after ask
    choice fate
    on keep
  step after_burning
    after burn_it
    on read
  step end
    after burn_it or keep_it
    on talk
)";
	Game Alive(Text);
	REQUIRE(Alive.P);
	EXPECT_EQ(Alive.Step("diary"), "open");
	Alive.Do("talk");
	EXPECT_EQ(Alive.Step("diary"), "closed");
	Alive.Do("keep");
	EXPECT_EQ(Alive.Step("burn_it"), "closed");
	EXPECT_EQ(Alive.Step("after_burning"), "closed");
	Alive.Do("talk");
	EXPECT_EQ(Alive.Quest(), "completed");

	Game Dead(Text);
	Dead.Set("doctor_alive", "false");
	EXPECT_EQ(Dead.Step("ask"), "open");
	EXPECT_EQ(Dead.Step("diary"), "running");
	Dead.Do("read");
	EXPECT_EQ(Dead.Step("burn_it"), "running");
}

TEST(GivesEveryRewardExactlyOnce)
{
	Game G(R"(players 1..3
event open
event again
event fall
quest q
  reward trophy to everyone
  step chest
    on open
    reward gold 50 to player
    reward medal to everyone
  step fight
    after chest
    on again
    fail on fall
    failure retry from chest
)", 2);
	REQUIRE(G.P);
	G.Do("open", 1);
	EXPECT_EQ(G.Rewards(), "gold>1 medal>0 medal>1");
	G.Do("fall");
	G.Do("open", 1);
	EXPECT_EQ(G.Rewards(), "");
	G.Do("fall");
	G.Do("open", 0);
	EXPECT_EQ(G.Rewards(), "gold>0"); // this player has not had it yet
	// Leaving and coming back earns nothing twice, a new player gets their own.
	G.M.RemovePlayer(1);
	EXPECT_EQ(G.M.AddPlayer("person1"), 1);
	G.M.AddPlayer("person2");
	G.Do("fall");
	G.Do("open", 1);
	EXPECT_EQ(G.Rewards(), "medal>2");
	G.Do("again");
	EXPECT_EQ(G.Rewards(), "trophy>0 trophy>1 trophy>2");
	G.Do("again");
	EXPECT_EQ(G.Rewards(), "");
}

TEST(RepeatsAQuestFromAFreshStart)
{
	Game G(R"(event start_it
event hit
quest q
  fact hits: 0..5
  start on start_it
  repeatable
  step strike
    on hit 2 times
    do hits += 1
    reward coin to player
)");
	REQUIRE(G.P);
	EXPECT_EQ(G.Quest(), "waiting");
	for (int Run = 0; Run < 3; ++Run)
	{
		G.Do("start_it");
		EXPECT_EQ(G.Fact("hits"), "0");
		G.Do("hit");
		EXPECT(G.Do("start_it") == Result::NoEffect); // it is running already
		G.Do("hit");
		EXPECT_EQ(G.Quest(), "completed");
		EXPECT_EQ(G.Rewards(), "coin>0");
	}
	EXPECT_EQ(G.M.Get().Runs[0], 3);
}

TEST(RefusesWhatDoesNotFit)
{
	Game G(R"(players 1..2
world fact round: 1..50 only rises
fact mine: bool
event press if round >= 2
world event boom
quest q
  step a
    on press
)", 1);
	REQUIRE(G.P);
	EXPECT(G.Do("press") == Result::NotNow);
	EXPECT(G.Set("mine", "true") == Result::NotWorldFact);
	EXPECT(G.Set("round", "99999999999") == Result::Applied);
	EXPECT_EQ(G.Fact("round"), "50");
	EXPECT(G.Set("round", "3") == Result::WrongWay);
	EXPECT(G.Do("press", 1) == Result::NoSuchPlayer);
	EXPECT(G.Do("press", 99) == Result::NoSuchPlayer);
	EXPECT(G.Do("press", -7) == Result::NoSuchPlayer);
	EXPECT(G.M.Raise(-1, 0) == Result::Invalid && G.M.Raise(1000, 0) == Result::Invalid);
	EXPECT(G.M.SetFact(77, 0, 1) == Result::Invalid);
	EXPECT(G.M.Raise(G.P->FindEvent("player_left"), 0) == Result::Invalid);
	EXPECT_EQ(G.M.AddPlayer("person0"), 0); // already here
	EXPECT_EQ(G.M.AddPlayer("b"), 1);
	for (int Slot = 2; Slot < MaxPlayers; ++Slot)
	{
		EXPECT_EQ(G.M.AddPlayer(""), Slot); // more than the file asks for, but the game decides who may play
	}
	EXPECT_EQ(G.M.AddPlayer("c"), None);
	G.M.RemovePlayer(5);
	EXPECT(!G.M.RemovePlayer(5) && !G.M.RemovePlayer(-1));
	const std::int64_t Now = G.M.Get().NowMs;
	G.M.Advance(-100);
	EXPECT_EQ(G.M.Get().NowMs, Now); // the clock never goes back
	Machine Empty;
	EXPECT(Empty.AddPlayer("a") == None && Empty.Raise(0, 0) == Result::Invalid && Empty.SetFact(0, 0, 0) == Result::Invalid);
	EXPECT(Empty.Advance(1000) && Empty.Explain(0).empty() && !Empty.RemovePlayer(0));
}

TEST(CutsOffAnEndlessLoop)
{
	Game G(R"(event go
event other
quest q
  step before
    on go
  step flip
    after before
    only if not active(flop)
    on other
  step flop
    only if active(flip)
    on other
quest calm
  step a
    on other
)");
	REQUIRE(G.P);
	EXPECT(!G.M.WasEndless());
	G.M.TakeOutputs();
	G.Do("go");
	EXPECT(G.M.WasEndless());
	const std::vector<Output> All = G.M.TakeOutputs();
	EXPECT(!All.empty() && All.back().Kind == Output::What::Endless);
	EXPECT_EQ(G.M.Get().Steps.size(), 4u); // and the game goes on
	G.Do("other");
	EXPECT_EQ(G.Quest(1), "completed");
}

TEST(ExplainsWhatIsMissing)
{
	Game G(R"(players 1..4
world fact power "the power is on": bool
world fact round: 1..99
player fact holds: nothing | fuse
event use_box "use the fuse box"
event take
rule on take do player.holds = fuse
quest q
  start when round >= 5
  step fix
    only if power
    on use_box if player.holds == fuse
  step rest
    after fix
    wait 10s
)", 2);
	REQUIRE(G.P);
	EXPECT_EQ(G.Why("fix"), "the quest has not started: it waits for round >= 5 (now 1)");
	G.Set("round", "7");
	EXPECT_EQ(G.Why("fix"), "only possible with: the power is on");
	G.Set("power", "true");
	EXPECT_EQ(G.Why("fix"), "waits for: use the fuse box, which needs player.holds == fuse (now nothing)");
	EXPECT_EQ(G.Why("rest"), "comes after: fix");
	G.Do("take", 1);
	G.Do("use_box", 1);
	EXPECT_EQ(G.Why("rest"), "takes 10 s more");
	EXPECT_EQ(G.Why("fix"), "");
}

TEST(GivesTheSameGameForTheSameSeed)
{
	for (int Seed = 0; Seed < 200; ++Seed)
	{
		const ParseResult Parsed = Parse(Writer(std::uint64_t(Seed), Size::Big).Write());
		if (!Parsed.Quests)
		{
			continue;
		}
		Machine A(Parsed.Quests, std::uint64_t(Seed)), B(Parsed.Quests, std::uint64_t(Seed));
		Dice D(std::uint64_t(Seed) + 1);
		for (int I = 0; I < 100; ++I)
		{
			const int Event = D.Roll(int(Parsed.Quests->Events.size())), Slot = D.Roll(4);
			for (Machine* M : {&A, &B})
			{
				if (I % 17 == 0)
				{
					M->AddPlayer("");
				}
				M->Raise(Event, Slot);
				M->Advance(I);
			}
		}
		EXPECT(A.Get() == B.Get() && A.Save() == B.Save());
	}
}
