#include "coretest.h"

#include "Stage.h"

using namespace arena;

namespace
{
const std::string& ActionOf(const Stage& Scene, AgentId Who)
{
	static const std::string None = "nothing";
	const Order& Now = *Scene.Side.GetOrder(Who);
	return Now.Action < 0 ? None : Scene.Side.KindOf(Who)->Rules.Actions[std::size_t(Now.Action)].Name;
}

bool Contains(const std::string& Text, const char* Part) { return Text.find(Part) != std::string::npos; }
}

namespace
{
enum class Trouble { None, Killed, Blocked, Slow, OutOfEarshot, LeaderKilled };

struct Raid
{
	double Decided = Never;   // on going around the enemy
	double Launched = Never;  // the signal
	bool bUnheard = false;    // the first flanker was too far away to hear it
	double LongestWait = 0.0; // of any member, for the signal
	double LongestPromise = 0.0; // how long a flanker would wait for it at most
	std::vector<double> Strikes; // when each flanker who was alive and able at the signal could shoot
	bool bAllStruck = true;
};

/** Five soldiers against four enemies who stay behind cover. Something may happen to the first flanker. */
Raid RaidWith(Trouble What, Style Look, std::uint64_t Seed)
{
	Raid Result;
	Stage Scene(Arena::Generate(Look, Seed));
	Random Dice(Seed);
	Archetype Soldier = Archetype::Soldier();
	Soldier.bRadio = What != Trouble::OutOfEarshot;
	Soldier.VoiceRange = What == Trouble::OutOfEarshot ? 900.0 : Soldier.VoiceRange;
	for (int Try = 0; Try < 300 && Scene.Inputs.size() < 5; ++Try)
	{
		const int X = 1 + Dice.Below(4), Y = Scene.Ground.Height / 2 - 6 + Dice.Below(12);
		if (Scene.Ground.IsFree(X, Y)) { Scene.Add(X, Y, {1.0, 0.0, 0.0}, Soldier); }
	}
	const TacticalMap& Map = Scene.Side.Map();
	Vec3 Den;
	for (int Slot = 0; Slot < Map.All().Slots() && Den == Vec3{} && Scene.Inputs.size() == 5; ++Slot)
	{
		const MapNode& Node = *Map.All().At(Slot);
		Den = Node.Position.X > 18 * Cell && Node.Position.X < 28 * Cell && Node.Position.Z < 100.0
			&& Map.CoverFrom(Node, Scene.Inputs[0].second.Position) > 0.7 ? Node.Position : Den;
	}
	if (Den == Vec3{}) { return Result; }
	for (EnemyId Foe = 0; Foe < 4; ++Foe)
	{
		Scene.Side.SetEnemy(Foe, {Map.Find(Map.Nearest(Den + Vec3{0.0, 300.0 * (Foe - 1), 0.0}, 600.0))->Position, {}, 180.0});
	}
	Scene.Side.SetExpectedEnemies(4);
	const auto Start = Scene.Inputs;
	AgentId Victim = NoId;
	double Struck = 0.0; // when the victim was given its task
	std::array<double, 5> Waits{};
	std::array<double, 5> Strikes{};
	std::array<bool, 5> bFlanks{};
	for (int Step = 0; Step < (Result.Decided == Never ? 150 : 600) && (Result.Launched == Never || Scene.Time - Result.Launched < (Result.bUnheard ? 20.0 : 8.0)); ++Step)
	{
		if (Step % 40 == 0) { Scene.Side.ReportNoise(Step / 40 % 4, Den, 6000.0); }
		const auto Before = Scene.Inputs;
		Scene.Run(0.1, true);
		AgentId Leader = NoId;
		for (const auto& [Id, Input] : Scene.Inputs) { Leader = Scene.Side.View(Id).bLeader ? Id : Leader; }
		const bool bGo = CountOf(Scene.Side.TakeCallouts(), CalloutKind::Go) > 0 && Result.Launched == Never && Result.Decided != Never;
		Result.Launched = bGo ? Scene.Time : Result.Launched;
		const bool bAssault = Leader != NoId && Scene.Side.View(Leader).SquadTactic == Tactic::Assault;
		if (Result.Launched == Never) { Result.Decided = !bAssault ? Never : Result.Decided == Never ? Scene.Time : Result.Decided; }
		for (std::size_t I = 0; I < 5; ++I)
		{
			const AgentId Id = Scene.Inputs[I].first;
			const AgentView Now = Scene.Side.View(Id);
			if (!Now.Task) { continue; }
			const bool bFlanker = Now.Task->Task == Role::Flank;
			if (bFlanker && Victim == NoId && Id != Leader) { Victim = Id; Struck = Scene.Time; }
			bFlanks[I] = bFlanks[I] || (bGo && bFlanker && !(Id == Victim && What == Trouble::Blocked));
			const bool bOnFlank = (Now.Facts >> int(Fact::OnFlank)) & 1;
			if (Result.Launched != Never && !(Strikes[I] > 0.0) && (Now.Current->bMayFire || bOnFlank)) { Strikes[I] = Scene.Time; }
			const bool bWaits = ActionOf(Scene, Id) == "Flank" && !Now.Current->bMove && Now.Task->GoAt > Scene.Time;
			Waits[I] = bWaits ? Waits[I] + 0.1 : 0.0;
			Result.LongestPromise = std::max(Result.LongestPromise, Now.Task->GoAt - Scene.Time);
			Result.LongestWait = std::max(Result.LongestWait, Waits[I]);
			if (Id == Victim && What == Trouble::OutOfEarshot && Waits[I] > 0.45 && Result.Launched == Never)
			{
				// The others go back to where they came from and stay there.
				bool bFar = true;
				for (std::size_t J = 0; J < 5; ++J) { bFar &= J == I || Distance(Start[J].second.Position, Scene.Inputs[I].second.Position) > Soldier.VoiceRange; }
				Result.bUnheard |= bFar;
			}
			if (Result.bUnheard && Id != Victim)
			{
				Scene.Inputs[I].second.Position = Start[I].second.Position;
				Scene.Side.SetAgent(Id, Scene.Inputs[I].second);
			}
			if (Id == Victim && Scene.Time - Struck > 1.0 && (What == Trouble::Blocked || What == Trouble::Slow))
			{
				Vec3& Position = Scene.Inputs[I].second.Position;
				Position = Before[I].second.Position + (Position - Before[I].second.Position) * (What == Trouble::Slow ? 0.35 : 0.0);
				Scene.Side.SetAgent(Id, Scene.Inputs[I].second);
			}
		}
		if (Victim != NoId && Scene.Time - Struck > 1.0 && Result.Launched == Never)
		{
			if (What == Trouble::Killed) { Scene.Side.RemoveAgent(Victim, true); }
			if (What == Trouble::LeaderKilled && Victim >= 0) { Scene.Side.RemoveAgent(Leader, true); Struck = Infinite; }
		}
	}
	for (std::size_t I = 0; I < 5; ++I)
	{
		if (bFlanks[I] && Scene.Side.GetOrder(Scene.Inputs[I].first))
		{
			Result.bAllStruck &= Strikes[I] > 0.0;
			if (Strikes[I] > 0.0) { Result.Strikes.push_back(Strikes[I]); }
		}
	}
	std::sort(Result.Strikes.begin(), Result.Strikes.end());
	return Result;
}
}

TEST(FlankersStrikeTogether)
{
	std::vector<Raid> Raids(Sanitized ? 24 : 120);
	ForEachInParallel(int(Raids.size()), [&](int I) { Raids[std::size_t(I)] = RaidWith(Trouble::None, Style(I % int(Style::Count)), 720000 + std::uint64_t(I)); });
	int Pairs = 0;
	int Together = 0;
	for (const Raid& Each : Raids)
	{
		Pairs += Each.Strikes.size() >= 2;
		Together += Each.Strikes.size() >= 2 && Each.Strikes.back() - Each.Strikes.front() < 2.5;
	}
	std::printf("%d of %d flank attacks struck together\n", Together, Pairs);
	EXPECT(Pairs >= (Sanitized ? 1 : 20));
	EXPECT(Together >= 0.7 * Pairs);
}

TEST(NobodyWaitsForeverForThoseWhoDoNotCome)
{
	const Trouble Kinds[] = {Trouble::Killed, Trouble::Blocked, Trouble::Slow, Trouble::OutOfEarshot, Trouble::LeaderKilled};
	std::vector<Raid> Raids(Sanitized ? 20 : 180);
	ForEachInParallel(int(Raids.size()), [&](int I) { Raids[std::size_t(I)] = RaidWith(Kinds[I % 5], Style(I / 5 % int(Style::Count)), 730000 + std::uint64_t(I / 5)); });
	for (std::size_t Kind = 0; Kind < 5; ++Kind)
	{
		int Launched = 0;
		int Unheard = 0;
		double LongestDelay = 0.0;
		double LongestWait = 0.0;
		double LongestPromise = 0.0;
		for (std::size_t I = Kind; I < Raids.size(); I += 5)
		{
			const Raid& Each = Raids[I];
			LongestWait = std::max(LongestWait, Each.LongestWait);
			LongestPromise = std::max(LongestPromise, Each.LongestPromise);
			Unheard += Each.bUnheard;
			if (Each.Launched == Never) { continue; }
			++Launched;
			LongestDelay = std::max(LongestDelay, Each.Launched - Each.Decided);
		}
		constexpr const char* Names[] = {"killed", "blocked", "slow", "out of earshot", "leader killed"};
		std::printf("flanker %s: %d attacks launched (%d signals not heard), %.1f s after the decision or sooner; longest wait %.1f s\n",
			Names[Kind], Launched, Unheard, LongestDelay, LongestWait);
		EXPECT(Launched >= (Sanitized ? 0 : 4));
		EXPECT(LongestDelay < 16.0);
		EXPECT(LongestWait < 17.0 && LongestPromise < 17.0);
		if (Kinds[Kind] == Trouble::OutOfEarshot && !Sanitized) { EXPECT(Unheard >= 2 && LongestWait > 5.0); }
	}
}

TEST(TheLastEnemyStandingIsRushed)
{
	// Four came and three have fallen before everyone's eyes: there is nobody left to be careful about.
	Stage Scene({
		"##############################",
		"#............................#",
		"#............................#",
		"#............................#",
		"#...................#........#",
		"#...................#........#",
		"#............................#",
		"#............................#",
		"#............................#",
		"##############################"});
	for (int I = 0; I < 5; ++I) { Scene.Add(3, 2 + I); }
	Scene.Side.SetExpectedEnemies(4);
	for (EnemyId Foe = 0; Foe < 4; ++Foe) { Scene.Enemy(Foe, 16, 2 + Foe); }
	Scene.Run(3.0);
	EXPECT(Scene.Side.View(Scene.Inputs[0].first).SquadTactic != Tactic::Push);
	for (EnemyId Foe = 0; Foe < 3; ++Foe) { Scene.Side.RemoveEnemy(Foe, true); }
	Scene.Enemy(3, 21, 4);
	Scene.Run(3.0);
	EXPECT_EQ(int(Scene.Side.View(Scene.Inputs[0].first).SquadTactic), int(Tactic::Push));
}

TEST(OnlySoManyBrutesStrikeAtOnceAndEveryoneGetsATurn)
{
	Stage Scene(std::vector<std::string>(24, std::string(30, '.')));
	for (int I = 0; I < 6; ++I) { Scene.Add(2, 4 + 3 * I, {1.0, 0.0, 0.0}, Archetype::Brute()); }
	std::array<int, 6> Strikes{};
	int Most = 0;
	Scene.Enemy(0, 15, 11);
	for (int Step = 0; Step < 900; ++Step)
	{
		Scene.Run(0.05, true);
		int Now = 0;
		for (std::size_t I = 0; I < 6; ++I)
		{
			const Order& Each = *Scene.Side.GetOrder(Scene.Inputs[I].first);
			if (Each.Do == Verb::Melee)
			{
				++Now;
				++Strikes[I];
				EXPECT(Distance(Scene.Inputs[I].second.Position, Arena::At(15, 11)) < 300.0);
				if (Step % 10 == 0) { Scene.Side.FinishAction(Scene.Inputs[I].first, Each.Serial, true); }
			}
		}
		Most = std::max(Most, Now);
	}
	EXPECT_EQ(Most, 2);
	for (const int Each : Strikes) { EXPECT(Each > 0); }
}

TEST(ADownedComradeIsRescued)
{
	Stage Scene(std::vector<std::string>(14, std::string(24, '.')));
	for (int I = 0; I < 3; ++I) { Scene.Add(3, 3 + 3 * I); }
	Scene.Inputs[1].second.Position = Arena::At(9, 6);
	Scene.Inputs[1].second.bDowned = true;
	Scene.Side.SetAgent(Scene.Inputs[1].first, Scene.Inputs[1].second);
	bool bRevived = false;
	for (int Step = 0; Step < 200 && !bRevived; ++Step)
	{
		Scene.Run(0.1, true);
		EXPECT(!Scene.Side.GetOrder(Scene.Inputs[1].first)->bActive);
		for (const std::size_t I : {std::size_t(0), std::size_t(2)})
		{
			const auto& [Id, Input] = Scene.Inputs[I];
			bRevived |= Scene.Side.GetOrder(Id)->Do == Verb::Revive && Distance(Input.Position, Arena::At(9, 6)) < 250.0
				&& Scene.Side.GetOrder(Id)->Ally == Scene.Inputs[1].first;
		}
	}
	EXPECT(bRevived);
}

TEST(FailedActionsLeadToOtherPlansAndLateAnswersAreIgnored)
{
	Stage Scene(std::vector<std::string>(9, std::string(30, '.')));
	const AgentId Me = Scene.Add(2, 4);
	Scene.Enemy(0, 9, 4);
	Scene.Run(1.5);
	EXPECT_EQ(ActionOf(Scene, Me), std::string("FireInOpen"));
	Scene.Inputs[0].second.Ammo = 0.0;
	Scene.Side.SetAgent(Me, Scene.Inputs[0].second);
	Scene.Run(1.0);
	REQUIRE(Scene.Side.GetOrder(Me)->Do == Verb::Reload);
	const std::uint32_t Serial = Scene.Side.GetOrder(Me)->Serial;
	EXPECT(!Scene.Side.FinishAction(Me, Serial - 1, true));
	EXPECT(!Scene.Side.FinishAction(12345, Serial, true));
	EXPECT(Scene.Side.FinishAction(Me, Serial, false)); // it jammed
	Scene.Run(0.1);
	EXPECT(Scene.Side.GetOrder(Me)->Do != Verb::Reload);
	EXPECT(Contains(Scene.Side.Explain(Me), "could not do Reload"));
}

TEST(AGoalThatCannotBeReachedInterruptsNothing)
{
	Archetype Dreamer = Archetype::Soldier();
	const int Key = FirstCustomFact, Open = FirstCustomFact + 1;
	Dreamer.Rules.Actions.push_back({"Unlock", Condition().With(Key), Condition().With(Open), 1.0, {}, Spot::Here, Verb::Custom, 0.0, 5.0, 1.0});
	Dreamer.Rules.Goals.push_back({"Dream", Condition().With(Open), 5.0, {}, {}, 0.0});
	EXPECT(Dreamer.Rules.Problems().empty());
	Stage Scene(std::vector<std::string>(5, std::string(24, '.')));
	const AgentId Me = Scene.Add(3, 2, {1.0, 0.0, 0.0}, Dreamer);
	Scene.Enemy(0, 12, 2);
	Scene.Inputs[0].second.Ammo = 0.0;
	Scene.Side.SetAgent(Me, Scene.Inputs[0].second);
	for (int I = 0; I < 100 && Scene.Side.GetOrder(Me)->Do != Verb::Reload; ++I) { Scene.Run(0.1, true); }
	const Order Begun = *Scene.Side.GetOrder(Me);
	EXPECT(Begun.Do == Verb::Reload);
	for (int I = 0; I < 25; ++I)
	{
		Scene.Run(0.1);
		EXPECT_EQ(Scene.Side.GetOrder(Me)->Serial, Begun.Serial); // the game would reload once more
	}
	EXPECT(Scene.Side.FinishAction(Me, Begun.Serial, true));
	// As soon as it can be reached, it counts.
	Scene.Side.SetFact(Me, Key, true);
	Scene.Run(2.0);
	EXPECT(ActionOf(Scene, Me) == "Unlock");
}

TEST(AGameThatNeverAnswersIsNoticed)
{
	for (const bool bAnswers : {false, true})
	{
		Stage Scene(std::vector<std::string>(5, std::string(24, '.')));
		const AgentId Me = Scene.Add(3, 2, {1.0, 0.0, 0.0}, Archetype::Brute());
		Scene.Enemy(0, 4, 2);
		int Most = 0;
		for (int I = 0; I < 400; ++I)
		{
			Scene.Run(0.1);
			const Order& Now = *Scene.Side.GetOrder(Me);
			if (bAnswers && Now.Do == Verb::Melee && I % 10 == 0) { Scene.Side.FinishAction(Me, Now.Serial, I % 20 == 0); }
			Most = std::max(Most, Scene.Side.View(Me).Unanswered);
		}
		EXPECT(bAnswers ? Most == 0 : Most >= 3);
	}
}

TEST(TheGameCanAddItsOwnActionsAndGoals)
{
	Archetype Boss = Archetype::Brute();
	constexpr int Enraged = FirstCustomFact;
	constexpr int Roared = FirstCustomFact + 1;
	Boss.Rules.Actions.push_back({"Roar", Condition().With(Enraged), Condition().With(Roared), 1.0, {}, Spot::Here, Verb::Custom, 0.0, 5.0, 10.0});
	Boss.Rules.Goals.push_back({"Roar", Condition().With(Roared), 2.0, {}, {}, 30.0});
	Stage Scene(std::vector<std::string>(9, std::string(30, '.')));
	const AgentId Me = Scene.Add(2, 4, {1.0, 0.0, 0.0}, Boss);
	Scene.Enemy(0, 25, 4);
	Scene.Run(2.0);
	EXPECT(ActionOf(Scene, Me) != "Roar");
	EXPECT(Scene.Side.SetFact(Me, Enraged, true));
	EXPECT(!Scene.Side.SetFact(Me, int(Fact::Loaded), true)); // the built-in facts are not for the game to set
	Scene.Run(0.5);
	EXPECT_EQ(ActionOf(Scene, Me), std::string("Roar"));
	EXPECT(Scene.Side.FinishAction(Me, Scene.Side.GetOrder(Me)->Serial, true));
	Scene.Run(1.0);
	EXPECT(ActionOf(Scene, Me) != "Roar"); // rested
}

TEST(AgentsExplainThemselvesAndSpeakUp)
{
	Stage Scene({
		"##############################",
		"#............................#",
		"#............................#",
		"#......o.....................#",
		"#......o.....................#",
		"#............................#",
		"#............................#",
		"##############################"});
	const AgentId Me = Scene.Add(3, 3);
	Scene.Add(3, 5);
	Scene.Enemy(7, 18, 3);
	Scene.Run(3.0, true);
	const std::string Text = Scene.Side.Explain(Me);
	EXPECT(Contains(Text, "Soldier"));
	EXPECT(Contains(Text, "Goal "));
	EXPECT(Contains(Text, "Because "));
	EXPECT(Contains(Text, "Plan:") && Contains(Text, "["));
	EXPECT(Contains(Text, "saw enemy 7 at"));
	EXPECT(CountOf(Scene.Side.TakeCallouts(), CalloutKind::Contact) >= 1);
	EXPECT(Scene.Side.TakeCallouts().empty());
	EXPECT(Scene.Side.Explain(999).size() < 60); // a word about there being no such agent
	bool bMine = true;
	for (const LogEntry& Each : Scene.Side.RecentLog(Me, 100)) { bMine &= Each.Agent == Me; }
	EXPECT(bMine);
}

TEST(HabitsAreLearnedSlowlyWithinLimitsAndNotAtAllWhenDisabled)
{
	AdaptationSettings Settings;
	const auto Learn = [&](double Seconds, bool bCamps)
	{
		PlayerModel Model;
		double Last = 0.0;
		for (double Now = 0.0; Now < Seconds; Now += 0.1)
		{
			const Vec3 Position = bCamps ? Vec3{} : Vec3{3000.0 - std::fmod(450.0 * Now, 2500.0), 0.0, 0.0};
			Model.Watch(Position, bCamps ? Vec3{} : Vec3{-450.0, 0.0, 0.0}, bCamps ? 2800.0 : Position.X, {0.0, 0.0, 0.0}, 0.1);
			Model.Update(0.1, Settings);
			EXPECT(std::fabs(Model.Get().Camping - Last) <= Settings.ChangePerSecond * 0.1 + 1.0e-12);
			EXPECT(std::fabs(Model.Get().Camping) <= Settings.Strength && std::fabs(Model.Get().Range) <= Settings.Strength);
			Last = Model.Get().Camping;
		}
		return Model;
	};
	EXPECT(std::fabs(Learn(5.0, true).Get().Camping) < 0.1); // too early to tell
	const Leaning Camper = Learn(240.0, true).Get();
	const Leaning Rusher = Learn(240.0, false).Get();
	EXPECT(Camper.Camping > 0.3 && Camper.Rushing < 0.0 && Camper.Range > 0.3);
	EXPECT(Rusher.Camping < 0.0 && Rusher.Rushing > 0.3);
	Settings.bEnabled = false;
	EXPECT_EQ(Learn(240.0, true).Get().Camping, 0.0);

	PlayerModel Walker;
	for (int I = 0; I < 12; ++I) { Walker.UsePassage(I % 4 == 0 ? 3 : 8); }
	EXPECT_EQ(Walker.FavouritePassage(0.5), 8);
	EXPECT_EQ(Walker.FavouritePassage(0.9), NoId);
	Walker.Watch({std::nan(""), 0.0, 0.0}, {}, std::nan(""), {}, 1.0);
	Walker.Update(std::nan(""), {});
	EXPECT_EQ(Walker.Get().Camping, 0.0);
}

TEST(UnknownGroundIsNoExcuse)
{
	// No navmesh here, the character was knocked off it, or it has only just been spawned.
	struct OpenField final : WorldQuery { bool IsClear(const Vec3&, const Vec3&) override { return true; } } World;
	for (const Archetype& Kind : {Archetype::Soldier(), Archetype::Brute(), Archetype::Stalker()})
	{
		Battle Side;
		const int Index = Side.AddArchetype(Kind);
		AgentInput Input;
		const AgentId Me = Side.AddAgent(Index, 0, Input);
		const Vec3 Target{3600.0, 500.0, 0.0};
		Side.SetEnemy(0, {Target, {}, 180.0});
		bool bAttacks = false;
		double Time = 0.0;
		for (; Time < 30.0 && !bAttacks; Time += 0.05)
		{
			Side.Step(Time, World);
			const Order& Now = *Side.GetOrder(Me);
			const double Away = Distance(Input.Position, Target);
			bAttacks = Kind.bHasGun ? Now.bMayFire && Away <= Kind.MaxRange : Now.Do == Verb::Melee && Away <= Kind.MeleeRange;
			const Vec3 Way = Now.Destination - Input.Position;
			Input.Position = Now.bMove ? Input.Position + Way * (std::min(Kind.RunSpeed * 0.05, Length(Way)) / std::max(Length(Way), 1.0)) : Input.Position;
			Side.SetAgent(Me, Input);
		}
		EXPECT(bAttacks);
		EXPECT(Time < 5.0 + 3600.0 / Kind.RunSpeed);
	}
}

TEST(WhoeverIsBeingFreedKeepsItsPlan)
{
	for (const bool bHelped : {false, true})
	{
		Stage Scene({"....................", "....................", "...................."});
		const AgentId Brute = Scene.Add(1, 1, {1.0, 0.0, 0.0}, Archetype::Brute());
		Scene.Enemy(0, 18, 1);
		Scene.Run(2.0);
		const Order Before = *Scene.Side.GetOrder(Brute);
		EXPECT(Before.bMove);
		Scene.Inputs[0].second.bMovedByOthers = bHelped;
		Scene.Side.SetAgent(Brute, Scene.Inputs[0].second);
		int Without = 0;
		for (int I = 0; I < 80; ++I)
		{
			Scene.Run(0.1); // caught on something, it does not come any closer
			Without += !Scene.Side.GetOrder(Brute)->bMove || Scene.Side.GetOrder(Brute)->Serial != Before.Serial;
		}
		EXPECT((Without > 0) == !bHelped); // on its own it tries something else
		// Once it is free and left alone, being stuck counts again.
		Scene.Inputs[0].second.bMovedByOthers = false;
		Scene.Side.SetAgent(Brute, Scene.Inputs[0].second);
		const std::uint32_t Serial = Scene.Side.GetOrder(Brute)->Serial;
		Scene.Run(8.0);
		EXPECT(Scene.Side.GetOrder(Brute)->Serial != Serial);
	}
}

TEST(TheWayThatIsLeftIsKnownUnlessTheMapKnowsNone)
{
	Stage Scene({"....................", ".........#..........", ".........#..........", ".........#.........."});
	const AgentId Brute = Scene.Add(1, 3, {1.0, 0.0, 0.0}, Archetype::Brute());
	Scene.Enemy(0, 18, 3);
	Evidence Alarm;
	Alarm.Enemy = 0;
	Alarm.Position = Arena::At(18, 3);
	Scene.Side.Tell(Brute, Alarm);
	double Last = Infinite;
	int Walked = 0;
	Vec3 End;
	for (int I = 0; I < 100; ++I)
	{
		Scene.Run(0.1, true);
		const Order& Now = *Scene.Side.GetOrder(Brute);
		if (!Now.bMove)
		{
			EXPECT_EQ(Now.WayLeft, 0.0);
			continue;
		}
		if (Now.WayLeft >= 0.0)
		{
			EXPECT(Now.WayLeft >= Distance(Scene.Inputs[0].second.Position, Now.FinalDestination) - 50.0); // never shorter than the straight line
			const bool bSame = Now.FinalDestination == End;
			EXPECT(!bSame || Now.WayLeft <= Last + 1.0); // also when the next corner is a new one
			Walked += bSame && Now.WayLeft < Last - 20.0;
			Last = Now.WayLeft;
			End = Now.FinalDestination;
		}
	}
	EXPECT(Walked > 10);

	Stage Unknown({"....................", "...................."});
	Unknown.Side.Map() = TacticalMap();
	const AgentId Lost = Unknown.Add(1, 1, {1.0, 0.0, 0.0}, Archetype::Brute());
	Unknown.Enemy(0, 18, 1);
	Unknown.Run(2.0);
	EXPECT(Unknown.Side.GetOrder(Lost)->bMove);
	EXPECT(Unknown.Side.GetOrder(Lost)->WayLeft < 0.0);
}

TEST(HabitsOutliveThePlayersBody)
{
	Stage Scene(std::vector<std::string>(9, std::string(30, '.')));
	Scene.Add(2, 4);
	Scene.Enemy(3, 22, 4);
	Scene.Run(90.0);
	const double Camping = Scene.Side.ModelOf(3)->Get().Camping;
	EXPECT(Camping > 0.1);
	Scene.Side.RemoveEnemy(3, true);
	EXPECT(!Scene.Side.ModelOf(3));
	for (EnemyId Other = 10; Other < 30; ++Other) { Scene.Enemy(Other, 22, 4); Scene.Side.RemoveEnemy(Other, false); }
	Scene.Enemy(3, 5, 4);
	EXPECT_EQ(Scene.Side.ModelOf(3)->Get().Camping, Camping);
	Scene.Enemy(4, 5, 4);
	EXPECT_EQ(Scene.Side.ModelOf(4)->Get().Camping, 0.0);
}

TEST(NonsenseFromTheGameDoesNoHarm)
{
	for (std::uint64_t Seed = 0; Seed < (Sanitized ? 6 : 40); ++Seed)
	{
		Random Dice(Seed);
		Arena Ground = Arena::Generate(Seed, 24, 20);
		BattleSettings Options;
		Options.MaxThinksPerStep = Dice.Below(3) ? 8 : -5;
		Options.SightTraces = Dice.Below(3) ? 60 : -1;
		Options.ThinkEvery = Dice.Below(3) ? 0.25 : std::nan("");
		Battle Side(Options);
		Side.Map() = Ground.Read();
		const auto Number = [&]() -> double
		{
			switch (Dice.Below(12))
			{
			case 0: return std::nan("");
			case 1: return Infinite;
			case 2: return -1.0e30;
			case 3: return 0.0;
			default: return Dice.Range(-200.0, 3600.0);
			}
		};
		const auto Point = [&] { return Dice.Below(4) ? Arena::At(Dice.Below(24), Dice.Below(20)) : Vec3{Number(), Number(), Number()}; };
		const auto Input = [&]
		{
			return AgentInput{Point(), Point(), Number(), Dice.Below(3) ? Dice.Unit() : Number(), Dice.Below(3) ? Dice.Unit() : Number(), Dice.Below(2) == 0, Dice.Below(5) - 1, Dice.Below(9) == 0, Dice.Below(9) == 0};
		};
		Archetype Odd = Archetype::Soldier();
		Odd.BestRange = Number();
		Odd.FieldOfView = Number();
		Odd.ReactionTime = Number();
		Odd.VoiceDelay = Number();
		Odd.HintEvery = 2.0;
		Odd.HintError = Number();
		Archetype Broken = Archetype::Soldier();
		Broken.Rules.Actions.clear();
		const int Kinds[] = {Side.AddArchetype(Archetype::Soldier()), Side.AddArchetype(Archetype::Stalker()), Side.AddArchetype(Odd), Side.AddArchetype(Broken), 77, -1};
		std::vector<AgentId> Ids{NoId, 5, 1 << 21};
		double Now = 0.0;
		for (int Step = 0; Step < 400; ++Step)
		{
			const AgentId Who = Ids[std::size_t(Dice.Below(int(Ids.size())))];
			const EnemyId Foe = Dice.Below(8) - 1;
			switch (Dice.Below(14))
			{
			case 0: Ids.push_back(Side.AddAgent(Kinds[Dice.Below(6)], Dice.Below(4) - 1, Input())); break;
			case 1: Side.RemoveAgent(Dice.Below(3) ? NoId : Who, Dice.Below(2) == 0); break;
			case 2: Side.SetEnemy(Foe, {Point(), Point(), Number(), Dice.Below(4) == 0}); break;
			case 3: Side.RemoveEnemy(Dice.Below(3) ? NoId : Foe, Dice.Below(2) == 0); break;
			case 4: Side.ReportNoise(Foe, Point(), Number()); break;
			case 5: Side.ReportHit(Who, Foe, Number()); break;
			case 6: Side.ReportNearMiss(Who, Number()); break;
			case 7: Side.Tell(Who, {Foe, Point(), Point(), Number(), Number(), Number(), Source::Hint}); break;
			case 8: Side.FinishAction(Who, Side.GetOrder(Who) ? Side.GetOrder(Who)->Serial : 3u, Dice.Below(2) == 0); break;
			case 9: Side.SetFact(Who, Dice.Below(80) - 5, true); break;
			case 10: Side.Map().RemoveNode(Side.Map().All().IdAt(Dice.Below(Side.Map().All().Slots()))); break;
			case 11: Side.Map().MarkChanged(Point(), Number()); break;
			default: Side.SetAgent(Who, Input()); break;
			}
			Now += Dice.Below(20) ? 0.05 : 5.0;
			Side.Step(Dice.Below(30) ? Now : Number(), Ground);
			for (const AgentId Each : Ids)
			{
				const Order* Given = Side.GetOrder(Each);
				if (Given && Given->bMove) { EXPECT(IsUsable(Given->Destination) && IsUsable(Given->FinalDestination)); }
				if (Given) { EXPECT(IsUsable(Given->LookAt)); }
			}
			Side.Explain(Who);
		}
	}
}
