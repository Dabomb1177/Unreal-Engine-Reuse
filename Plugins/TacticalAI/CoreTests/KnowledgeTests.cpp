#include "coretest.h"

#include "Arena.h"

using namespace arena;

namespace
{
const KnowledgeSettings Defaults;

Evidence Sighting(const Vec3& Position, double Time, const Vec3& Velocity = {})
{
	Evidence News;
	News.Enemy = 0;
	News.Position = Position;
	News.Velocity = Velocity;
	News.Time = Time;
	return News;
}

double MassAt(const Belief& Known, NodeId Node)
{
	for (const BeliefCell& Each : Known.Cells)
	{
		if (Each.Node == Node) { return double(Each.Mass); }
	}
	return 0.0;
}
}

TEST(TheEnemyIsAlwaysSomewhereInTheBelief)
{
	// An enemy runs about at full speed after it was lost from sight. Wherever it goes, the belief must allow for it.
	KnowledgeSettings Wide;
	Wide.MaxCells = 5000;
	int Checked = 0;
	for (std::uint64_t Seed = 0; Seed < 30; ++Seed)
	{
		Arena Ground = Arena::Generate(Seed);
		const TacticalMap& Map = Ground.Read();
		Random Dice(Seed);
		KnowledgeScratch Scratch;
		Knowledge Mind;
		NodeId At;
		do { At = Map.All().IdAt(Dice.Below(Map.All().Slots())); } while (!Map.Find(At)->LinkCount);
		Mind.Observe(Sighting(Map.Find(At)->Position, 0.0), Map, Wide, Scratch);
		Mind.LoseSight(0);
		double Arrives = 0.0;
		int Heading = Dice.Below(8);
		for (double Now = 0.25; Now < 8.0; Now += 0.25)
		{
			Mind.Update(Now, 0.25, Map, Wide, Scratch);
			const Belief& Known = *Mind.Find(0);
			while (Arrives <= Now)
			{
				const MapNode& Here = *Map.Find(At);
				Heading = Dice.Below(5) == 0 ? Dice.Below(8) : Heading;
				const MapLink& Way = Here.Links[std::size_t(Heading) % Here.LinkCount];
				Arrives += Way.Length / Wide.EnemySpeed;
				if (Arrives <= Now) { At = Map.All().IdAt(Way.Slot); }
			}
			EXPECT(MassAt(Known, At) > 0.0);
			++Checked;
			double Sum = 0.0;
			for (const BeliefCell& Each : Known.Cells) { Sum += Each.Mass; }
			EXPECT_NEAR(Sum, 1.0, 1.0e-3);
		}
	}
	EXPECT(Checked > 900);
}

TEST(UncertaintyGrowsAlongTheGroundAndNotThroughWalls)
{
	// The enemy was last seen in the closed room on the left; the long way round leads to the right.
	Arena Ground = Arena::Parse({
		"####################",
		"#........#.........#",
		"#........#.........#",
		"#........#.........#",
		"#........#.........#",
		"#........#.........#",
		"#..................#",
		"####################"});
	const TacticalMap& Map = Ground.Read();
	KnowledgeScratch Scratch;
	Knowledge Mind;
	Mind.Observe(Sighting(Arena::At(8, 1), 0.0), Map, Defaults, Scratch);
	Mind.LoseSight(0);
	double Early = 0.0;
	for (double Now = 0.5; Now <= 6.0; Now += 0.5)
	{
		Mind.Update(Now, 0.5, Map, Defaults, Scratch);
		const Belief& Known = *Mind.Find(0);
		for (const BeliefCell& Each : Known.Cells)
		{
			const Vec3& Where = Map.Find(Each.Node)->Position;
			EXPECT(Where.X <= Arena::At(9, 0).X || Now > 6 * Cell / Defaults.EnemySpeed); // five steps to the gap, then around
		}
		Early = Now == 1.0 ? Known.Uncertainty : Early;
	}
	EXPECT(Mind.Find(0)->Uncertainty > 1.5 * Early);
	EXPECT(Mind.Find(0)->Confidence > 0.7 && Mind.Find(0)->Confidence < 1.0);
	// Two metres away through the wall is less likely than two metres away in the room.
	EXPECT(MassAt(*Mind.Find(0), Map.Nearest(Arena::At(10, 1), 10.0)) < 0.2 * MassAt(*Mind.Find(0), Map.Nearest(Arena::At(6, 1), 10.0)));
}

TEST(SomeoneSeenRunningIsExpectedFurtherOn)
{
	Arena Ground(40, 9);
	const TacticalMap& Map = Ground.Read();
	KnowledgeScratch Scratch;
	Knowledge Mind;
	Mind.Observe(Sighting(Arena::At(20, 4), 0.0, {450.0, 0.0, 0.0}), Map, Defaults, Scratch);
	Mind.LoseSight(0);
	for (double Now = 0.25; Now <= 2.0; Now += 0.25) { Mind.Update(Now, 0.25, Map, Defaults, Scratch); }
	double Ahead = 0.0;
	for (const BeliefCell& Each : Mind.Find(0)->Cells) { Ahead += Map.Find(Each.Node)->Position.X > Arena::At(20, 0).X ? Each.Mass : 0.0; }
	EXPECT(Ahead > 0.8);
	EXPECT(Mind.Find(0)->Position.X > Arena::At(21, 0).X);
}

TEST(PlacesFoundEmptyAreRuledOutAndABeliefWithoutPlacesFades)
{
	Arena Ground(20, 20);
	const TacticalMap& Map = Ground.Read();
	KnowledgeScratch Scratch;
	Knowledge Mind;
	Mind.Observe(Sighting(Arena::At(10, 10), 0.0), Map, Defaults, Scratch);
	Mind.LoseSight(0);
	for (double Now = 0.5; Now <= 3.0; Now += 0.5) { Mind.Update(Now, 0.5, Map, Defaults, Scratch); }
	const double Before = Mind.Find(0)->Confidence;
	const auto IsLeft = [&](NodeId Id) { return Map.Find(Id)->Position.X < Arena::At(11, 0).X; };
	const auto MassLeft = [&]
	{
		double Sum = 0.0;
		for (const BeliefCell& Each : Mind.Find(0)->Cells) { Sum += IsLeft(Each.Node) ? Each.Mass : 0.0; }
		return Sum;
	};
	const double Left = MassLeft();
	Mind.RuleOut(0, Map, IsLeft);
	// Bayes: a look misses one time in ten.
	EXPECT_NEAR(MassLeft(), 0.1 * Left / (0.1 * Left + 1.0 - Left), 1.0e-3);
	EXPECT(!IsLeft(Map.Nearest(Mind.Find(0)->Position, 10.0)));
	EXPECT_NEAR(Mind.Find(0)->Confidence, Before * (1.0 - 0.9 * Left) / (Before * (1.0 - 0.9 * Left) + 1.0 - Before), 1.0e-3);
	const double After = Mind.Find(0)->Confidence;
	for (int I = 0; I < 9; ++I) { Mind.RuleOut(0, Map, [](NodeId) { return true; }); }
	EXPECT_EQ(Mind.Find(0)->Confidence, After); // staring at the same moment proves nothing new
	for (double Now = 3.5; Now <= 6.0 && Mind.Find(0); Now += 0.5)
	{
		Mind.Update(Now, 0.5, Map, Defaults, Scratch);
		Mind.RuleOut(0, Map, [](NodeId) { return true; });
	}
	EXPECT(!Mind.Find(0)); // it is not here at all
}

TEST(VagueNewsAddsUpAndOldNewsIsIgnored)
{
	Arena Ground(40, 40);
	const TacticalMap& Map = Ground.Read();
	KnowledgeScratch Scratch;
	Knowledge Mind;
	Evidence Noise = Sighting(Arena::At(18, 20), 1.0);
	Noise.Error = 900.0;
	Noise.Confidence = 0.5;
	Noise.How = Source::Sound;
	Mind.Observe(Noise, Map, Defaults, Scratch);
	const double First = Mind.Find(0)->Uncertainty;
	Noise.Position = Arena::At(24, 20);
	Noise.Time = 1.1;
	Mind.Observe(Noise, Map, Defaults, Scratch);
	EXPECT(Mind.Find(0)->Uncertainty < 0.85 * First); // only what fits both is left
	EXPECT_NEAR(Mind.Find(0)->Confidence, 0.75, 1.0e-9);
	EXPECT(Mind.Find(0)->Position.X > Arena::At(18, 0).X && Mind.Find(0)->Position.X < Arena::At(24, 0).X);

	Mind.Observe(Sighting(Arena::At(5, 5), 2.0), Map, Defaults, Scratch);
	Noise.Time = 1.5;
	Mind.Observe(Noise, Map, Defaults, Scratch); // from before the sighting
	EXPECT(Mind.Find(0)->Position == Arena::At(5, 5));
	Noise.Time = 3.0;
	Mind.Observe(Noise, Map, Defaults, Scratch); // cannot beat one's own eyes
	EXPECT(Mind.Find(0)->Position == Arena::At(5, 5));
}

TEST(BrokenEvidenceIsRefusedAndBeliefsAreLimited)
{
	Arena Ground(10, 10);
	const TacticalMap& Map = Ground.Read();
	KnowledgeScratch Scratch;
	Knowledge Mind;
	Evidence Bad = Sighting({std::nan(""), 0.0, 0.0}, 1.0);
	Mind.Observe(Bad, Map, Defaults, Scratch);
	Bad = Sighting({1.0e300, 0.0, 0.0}, 1.0);
	Mind.Observe(Bad, Map, Defaults, Scratch);
	Bad = Sighting({}, 1.0);
	Bad.Enemy = -3;
	Mind.Observe(Bad, Map, Defaults, Scratch);
	Bad = Sighting({}, 1.0);
	Bad.Confidence = std::nan("");
	Mind.Observe(Bad, Map, Defaults, Scratch);
	EXPECT(Mind.All().empty());

	Bad = Sighting(Arena::At(200, 200), 1.0, {std::nan(""), 0.0, 0.0}); // far from any ground, and a broken velocity
	Bad.Error = 1.0e30;
	Bad.How = Source::Sound;
	Mind.Observe(Bad, Map, Defaults, Scratch);
	Mind.Update(1.0e8, 1.0e8, Map, Defaults, Scratch);
	Mind.Update(1.0e8 + 1.0, std::nan(""), Map, Defaults, Scratch);
	Mind.RuleOut(0, Map, [](NodeId) { return true; });
	for (const Belief& Known : Mind.All()) { EXPECT(IsUsable(Known.Position) && Known.Confidence >= 0.0 && Known.Confidence <= 1.0); }

	for (EnemyId Foe = 0; Foe < 100; ++Foe)
	{
		Evidence News = Sighting(Arena::At(3, 3), 2.0e8);
		News.Enemy = Foe;
		News.Confidence = 0.2 + 0.005 * Foe;
		Mind.Observe(News, Map, Defaults, Scratch);
	}
	EXPECT_EQ(Mind.All().size(), std::size_t(Defaults.MaxEnemies));
	EXPECT(Mind.Find(99) && !Mind.Find(1)); // the most certain ones are kept
	EXPECT(Mind.Forget(99) && !Mind.Forget(99));
}
