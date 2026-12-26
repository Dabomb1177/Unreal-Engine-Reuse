#include "coretest.h"

#include "Stage.h"

using namespace arena;

TEST(NoticingTakesLongerFarAwayAtTheEdgeAndBehindCover)
{
	const auto Notice = [](int X, int Y, const std::vector<std::string>& Rows, const Vec3& Facing)
	{
		Stage Scene(Rows);
		const AgentId Me = Scene.Add(1, 5, Facing);
		Scene.Enemy(0, X, Y);
		return Scene.TimeToSee(Me, 0, 6.0);
	};
	const std::vector<std::string> Open(11, std::string(28, '.'));
	std::vector<std::string> Covered = Open;
	Covered[5][6] = 'o';
	const Vec3 East{1.0, 0.0, 0.0};
	const double Plain = Notice(7, 5, Open, East);
	EXPECT(Plain > 0.2 && Plain < 0.6); // reaction time is 0.35 s
	EXPECT(Notice(26, 5, Open, East) > 1.5 * Plain);
	EXPECT(Notice(7, 5, Open, {0.5, 0.9, 0.0}) > 1.2 * Plain);
	EXPECT(Notice(7, 5, Covered, East) > 1.2 * Plain);
	EXPECT(Notice(7, 5, Open, {-1.0, 0.0, 0.0}) >= 6.0); // behind the back
	std::vector<std::string> Walled = Open;
	Walled[5][4] = '#';
	EXPECT(Notice(7, 5, Walled, East) >= 6.0);
}

TEST(SoundFollowsTheWayAroundWallsAndIsVague)
{
	// Both are 9 m from the noise; one in the same hall, the other behind a wall without a door.
	Stage Scene({
		"###############",
		"#.............#",
		"#.............#",
		"#.............#",
		"###############",
		"#.............#",
		"#.............#",
		"###############"});
	const AgentId InHall = Scene.Add(1, 2, {-1.0, 0.0, 0.0});
	const AgentId NextDoor = Scene.Add(2, 6, {-1.0, 0.0, 0.0}, Archetype::Soldier(), 1);
	Scene.Enemy(0, 7, 2);
	Scene.Run(1.0);
	EXPECT(!Scene.Mind(InHall, 0));
	Scene.Side.ReportNoise(0, Arena::At(7, 2), 1000.0);
	Scene.Run(0.05);
	REQUIRE(Scene.Mind(InHall, 0));
	EXPECT(!Scene.Mind(NextDoor, 0));
	const Belief Heard = *Scene.Mind(InHall, 0);
	EXPECT_EQ(int(Heard.How), int(Source::Sound));
	EXPECT(Heard.Confidence < 0.9 && Heard.Uncertainty > 50.0);
	EXPECT(Distance(Heard.Position, Arena::At(7, 2)) < 450.0);
	Scene.Run(0.5);
	Scene.Side.ReportNoise(0, Arena::At(7, 2), 2500.0); // loud enough to come through the wall
	Scene.Run(0.05);
	EXPECT(Scene.Mind(NextDoor, 0));
	Scene.Side.ReportNoise(5, Arena::At(7, 2), 2500.0); // nobody by that number
	Scene.Side.ReportNoise(0, {std::nan(""), 0.0, 0.0}, 2500.0);
	Scene.Side.ReportNoise(0, Arena::At(7, 2), std::nan(""));
}

namespace
{
const std::vector<std::string> Corner{
	"######################",
	"#....................#",
	"#....................#",
	"#..######..........###",
	"#..#.................#",
	"#..#.................#",
	"######################"};
}

TEST(AMessengerKilledInTimeTellsNobody)
{
	for (const int Fate : {0, 1, 2}) // lives, dies, is knocked down
	{
		const bool bDies = Fate == 1;
		Stage Scene(Corner);
		const AgentId Scout = Scene.Add(4, 1);
		const AgentId Friend = Scene.Add(1, 5, {-1.0, 0.0, 0.0}); // around the corner, looking away
		Scene.Enemy(0, 15, 1);
		Scene.TimeToSee(Scout, 0, 3.0);
		REQUIRE(Scene.Sees(Scout, 0));
		Scene.Run(0.3); // the voice takes 0.8 s
		EXPECT(!Scene.Mind(Friend, 0));
		if (bDies) { Scene.Side.RemoveAgent(Scout, true); }
		if (Fate == 2)
		{
			Scene.Inputs[0].second.bDowned = true;
			Scene.Side.SetAgent(Scout, Scene.Inputs[0].second);
		}
		Scene.Run(1.2);
		if (Fate == 2) { EXPECT(!Scene.Mind(Friend, 0)); }
		else if (bDies)
		{
			EXPECT(!Scene.Mind(Friend, 0));
			EXPECT_EQ(CountOf(Scene.Side.TakeCallouts(), CalloutKind::ManDown), 1); // but they do notice that
		}
		else
		{
			REQUIRE(Scene.Mind(Friend, 0));
			EXPECT_EQ(int(Scene.Mind(Friend, 0)->How), int(Source::Told));
			EXPECT(Distance(Scene.Mind(Friend, 0)->Position, Arena::At(15, 1)) < 300.0);
		}
	}
}

TEST(NewsTravelsAsFarAsVoicesCarryAndIsPassedOn)
{
	Archetype Quiet = Archetype::Soldier();
	Quiet.VoiceRange = 900.0;
	const std::vector<std::string> Hall{std::string(30, '#'), "#" + std::string(28, '.') + "#", std::string(30, '#')};
	const auto Hears = [&](bool bRelay, bool bRadio)
	{
		Stage Scene(Hall);
		Quiet.bRadio = bRadio;
		const AgentId Scout = Scene.Add(14, 1, {1.0, 0.0, 0.0}, Quiet);
		if (bRelay) { Scene.Add(9, 1, {-1.0, 0.0, 0.0}, Quiet); }
		const AgentId Last = Scene.Add(4, 1, {-1.0, 0.0, 0.0}, Quiet);
		Scene.Enemy(0, 24, 1);
		Scene.TimeToSee(Scout, 0, 3.0);
		Scene.Run(2.5);
		return Scene.Mind(Last, 0) != nullptr;
	};
	EXPECT(!Hears(false, false)); // 15 m is too far
	EXPECT(Hears(true, false));
	EXPECT(Hears(false, true));
}

TEST(NobodyLooksOverTheCoverTheyDuckBehind)
{
	std::vector<std::string> Rows(9, std::string(20, '.'));
	Rows[4][3] = 'o';
	Stage Scene(Rows);
	const AgentId Me = Scene.Add(2, 4);
	Scene.Inputs[0].second.EyeHeight = 70.0;
	Scene.Side.SetAgent(Me, Scene.Inputs[0].second);
	Scene.Enemy(0, 9, 4);
	EXPECT(Scene.TimeToSee(Me, 0, 3.0) >= 3.0);
	Scene.Inputs[0].second.EyeHeight = 150.0;
	Scene.Side.SetAgent(Me, Scene.Inputs[0].second);
	EXPECT(Scene.TimeToSee(Me, 0, 3.0) < 1.0);
	Scene.Inputs[0].second.EyeHeight = 70.0;
	Scene.Side.SetAgent(Me, Scene.Inputs[0].second);
	Scene.Run(0.5);
	EXPECT(Scene.Mind(Me, 0) && !Scene.Sees(Me, 0));
}

TEST(WhoeverDucksCannotTellThatThePlaceBeyondTheCoverIsEmpty)
{
	std::vector<std::string> Rows(9, std::string(20, '.'));
	Rows[4][3] = 'o';
	double Left[2]{};
	for (const bool bDucks : {false, true})
	{
		Stage Scene(Rows);
		const AgentId Me = Scene.Add(2, 4);
		Scene.Enemy(0, 9, 4);
		Scene.TimeToSee(Me, 0, 3.0);
		REQUIRE(Scene.Sees(Me, 0));
		Scene.Inputs[0].second.EyeHeight = bDucks ? 70.0 : 150.0;
		Scene.Side.SetAgent(Me, Scene.Inputs[0].second);
		Scene.Side.SetEnemy(0, {Arena::At(18, 8), {}, 180.0, true});
		Scene.Run(2.0);
		Left[bDucks] = Scene.Mind(Me, 0) ? Scene.Mind(Me, 0)->Confidence : 0.0;
	}
	EXPECT(Left[0] < 0.5);
	EXPECT(Left[1] > 0.8);
}

TEST(SmallCreaturesAreNotDucking)
{
	Stage Scene(std::vector<std::string>(9, std::string(20, '.')));
	AgentInput Small;
	Small.Position = Arena::At(2, 4);
	Small.EyeHeight = 60.0;
	const AgentId Me = Scene.Side.AddAgent(Scene.Side.AddArchetype(Archetype::Stalker()), 0, Small);
	Scene.Enemy(0, 9, 4);
	Scene.TimeToSee(Me, 0, 3.0);
	REQUIRE(Scene.Sees(Me, 0));
	Scene.Side.SetEnemy(0, {Arena::At(18, 8), {}, 180.0, true});
	Scene.Run(2.0);
	EXPECT(!Scene.Mind(Me, 0) || Scene.Mind(Me, 0)->Confidence < 0.5); // it sees that nobody is there any more
}

TEST(TheCloakedAreRememberedWhereTheyWereAndCanBeHeard)
{
	Stage Scene(std::vector<std::string>(9, std::string(30, '.')));
	Archetype Soldier = Archetype::Soldier();
	Soldier.HintEvery = 1.0;
	Soldier.HintError = 0.0;
	const AgentId Me = Scene.Add(2, 4, {1.0, 0.0, 0.0}, Soldier);
	Scene.Side.SetEnemy(0, {Arena::At(8, 4), {}, 180.0, true});
	Scene.Run(3.0);
	EXPECT(!Scene.Mind(Me, 0)); // neither seen nor hinted at
	Scene.Enemy(0, 8, 4);
	EXPECT(Scene.TimeToSee(Me, 0, 2.0) < 1.0);
	Scene.Side.SetEnemy(0, {Arena::At(8, 4), {}, 180.0, true});
	Scene.Run(0.5);
	EXPECT(Scene.Mind(Me, 0) && !Scene.Sees(Me, 0));
	Scene.Side.SetEnemy(0, {Arena::At(28, 1), {}, 180.0, true});
	Scene.Run(0.5);
	EXPECT(Distance(Scene.Mind(Me, 0)->Position, Arena::At(8, 4)) < 700.0); // no idea that it has gone over there
	Scene.Side.ReportNoise(0, Arena::At(28, 1), 9000.0);
	Scene.Run(0.1);
	EXPECT(Distance(Scene.Mind(Me, 0)->Position, Arena::At(28, 1)) < 900.0);
	EXPECT(!Scene.Sees(Me, 0));
}

TEST(OldNewsOfADeathDoesNotHideAPlayerWhoIsBack)
{
	Stage Scene(std::vector<std::string>(9, std::string(30, '.')));
	Scene.Add(2, 3);
	const AgentId Friend = Scene.Add(2, 5);
	Scene.Enemy(0, 9, 4);
	Scene.Run(2.0);
	REQUIRE(Scene.Sees(Scene.Inputs[0].first, 0) && Scene.Sees(Friend, 0));
	Scene.Side.RemoveEnemy(0, true);
	EXPECT(!Scene.Mind(Friend, 0));
	Scene.Enemy(0, 7, 4); // up again while the others are still being told
	EXPECT(Scene.TimeToSee(Friend, 0, 1.0) < 0.75);
	for (int Step = 0; Step < 20; ++Step)
	{
		Scene.Run(0.05);
		EXPECT(Scene.Sees(Friend, 0));
	}
}

TEST(LosingTheLeaderCostsTime)
{
	Stage Scene(std::vector<std::string>(12, std::string(30, '.')));
	Archetype Chief = Archetype::Soldier();
	Chief.Leadership = 1.0;
	const AgentId Leader = Scene.Add(3, 5, {1.0, 0.0, 0.0}, Chief);
	const AgentId Second = Scene.Add(3, 7);
	Scene.Add(3, 9);
	Scene.Enemy(0, 20, 6);
	Scene.Run(3.0);
	EXPECT(Scene.Side.View(Leader).bLeader);
	EXPECT(Scene.Side.View(Second).Task->Task != Role::None);
	const double Before = Scene.Side.View(Second).Morale;
	Scene.Side.TakeCallouts();
	Scene.Side.RemoveAgent(Leader, true);
	EXPECT(Scene.Side.View(Second).Morale < Before);
	Scene.Run(0.2);
	EXPECT_EQ(CountOf(Scene.Side.TakeCallouts(), CalloutKind::NewLeader), 1);
	int Leaders = 0;
	for (const auto& [Id, Input] : Scene.Inputs) { Leaders += Scene.Side.View(Id).bLeader; }
	EXPECT_EQ(Leaders, 1);
	EXPECT(!Scene.Side.GetOrder(Leader));
}

TEST(AnEnemyDeathIsOnlyKnownToThoseWhoSawItOrWereTold)
{
	Stage Scene(Corner);
	const AgentId Scout = Scene.Add(4, 1);
	const AgentId Friend = Scene.Add(1, 5, {-1.0, 0.0, 0.0});
	Scene.Enemy(0, 15, 1);
	Scene.Run(3.0);
	REQUIRE(Scene.Mind(Scout, 0) && Scene.Mind(Friend, 0));
	Scene.Side.RemoveEnemy(0, true);
	EXPECT(!Scene.Mind(Scout, 0));
	EXPECT(Scene.Mind(Friend, 0));
	Scene.Run(1.2);
	EXPECT(!Scene.Mind(Friend, 0));
}

TEST(TheLikeliestRoomIsSearchedFirst)
{
	// The enemy ran into the upper or the lower room; the searcher comes through the middle door.
	for (const bool bUp : {true, false})
	{
		Stage Scene({
			"##########################",
			"#..............#.........#",
			"#..............#.........#",
			"#..............#.........#",
			"#........................#",
			"#..............#.........#",
			"#..............###########",
			"#..............#.........#",
			"#........................#",
			"#..............#.........#",
			"#..............#.........#",
			"#..............#.........#",
			"##########################"});
		const AgentId Me = Scene.Add(5, 6);
		const int Door = bUp ? 4 : 8;
		for (int X = 8; X <= 15; ++X)
		{
			Scene.Side.SetEnemy(0, {Arena::At(X, Door), {450.0, 0.0, 0.0}, 180.0});
			Scene.Run(1.0 / 3.0);
		}
		for (int Y = Door; Y != (bUp ? 1 : 11); Y += bUp ? -1 : 1)
		{
			Scene.Side.SetEnemy(0, {Arena::At(20, Y), {}, 180.0});
			Scene.Run(1.0 / 3.0);
		}
		REQUIRE(Scene.Mind(Me, 0) && !Scene.Sees(Me, 0));
		double Found = 0.0;
		bool bWrongRoom = false;
		while (!Scene.Sees(Me, 0) && Found < 25.0)
		{
			Scene.Run(0.1, true);
			Found += 0.1;
			const Vec3& At = Scene.Inputs[0].second.Position;
			bWrongRoom |= At.X > Arena::At(16, 0).X && (At.Y < Arena::At(0, 6).Y) != bUp;
		}
		EXPECT(Found < 20.0);
		EXPECT(!bWrongRoom);
	}
}

TEST(OrdersNeverDependOnWhatNobodyCanKnow)
{
	// Two copies of the same fight in which an enemy nobody can see or hear stands in different places. As long as it
	// stays unseen, every order and every explanation has to be the same.
	int Compared = 0;
	for (std::uint64_t Seed = 0; Seed < (Sanitized ? 8 : 40); ++Seed)
	{
		Random Dice(Seed);
		Stage Scene(Arena::Generate(Seed));
		const auto Anywhere = [&](int Low, int High)
		{
			for (;;)
			{
				const int X = Low + Dice.Below(High - Low);
				const int Y = 1 + Dice.Below(26);
				if (Scene.Ground.IsFree(X, Y)) { return std::pair(X, Y); }
			}
		};
		for (int I = 0; I < 5; ++I)
		{
			const auto [X, Y] = Anywhere(1, 10);
			Scene.Add(X, Y);
		}
		for (EnemyId Foe = 0; Foe < 3; ++Foe)
		{
			const auto [X, Y] = Anywhere(20, 38);
			Scene.Enemy(Foe, X, Y);
			Scene.Side.ReportNoise(Foe, Arena::At(X, Y), 4000.0);
		}
		Scene.Run(4.0 + Dice.Below(6), true);

		Stage Twin = Scene;
		const auto IsHidden = [&](const Stage& Which, const Vec3& At)
		{
			return std::none_of(Which.Inputs.begin(), Which.Inputs.end(), [&](const auto& Each)
			{
				const Vec3 Eye = Raised(Each.second.Position, 150.0);
				bool bShows = false;
				for (const double High : {30.0, 45.0, 72.0, 108.0, 162.0}) { bShows |= Which.Ground.Clear(Eye, Raised(At, High)); }
				return bShows;
			});
		};
		for (int Try = 0; Try < 60; ++Try)
		{
			const EnemyId Foe = Try % 3;
			const auto [X, Y] = Anywhere(1, 38);
			const auto [X2, Y2] = Anywhere(1, 38);
			bool bUnseen = IsHidden(Scene, Arena::At(X, Y)) && IsHidden(Scene, Arena::At(X2, Y2));
			for (const auto& [Id, Input] : Scene.Inputs) { bUnseen &= !Scene.Sees(Id, Foe); }
			if (!bUnseen) { continue; }
			Scene.Side.SetEnemy(Foe, {Arena::At(X, Y), {}, 180.0});
			Twin.Side.SetEnemy(Foe, {Arena::At(X2, Y2), {300.0, 0.0, 0.0}, 120.0});
			for (int Step = 0; Step < 100; ++Step)
			{
				if (!IsHidden(Scene, Arena::At(X, Y)) || !IsHidden(Twin, Arena::At(X2, Y2))) { break; }
				Scene.Run(0.05, true);
				Twin.Run(0.05, true);
				for (const auto& [Id, Input] : Scene.Inputs)
				{
					const Order& A = *Scene.Side.GetOrder(Id);
					const Order& B = *Twin.Side.GetOrder(Id);
					EXPECT(A.Serial == B.Serial && A.Action == B.Action && A.bMove == B.bMove && A.Destination == B.Destination
						&& A.LookAt == B.LookAt && A.Target == B.Target && A.bMayFire == B.bMayFire && A.bCrouch == B.bCrouch);
				}
				++Compared;
			}
			EXPECT_EQ(Scene.Side.Explain(Scene.Inputs[0].first), Twin.Side.Explain(Twin.Inputs[0].first));
			break; // from here on the two are different fights
		}
	}
	std::printf("%d steps with a hidden enemy in two places at once\n", Compared);
	EXPECT(Compared > (Sanitized ? 100 : 700));
}
