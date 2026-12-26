#include "coretest.h"

#include "Arena.h"
#include "Core/WalkSampler.h"

#include <map>

using namespace arena;

namespace
{
constexpr int Plenty = 1 << 30;

NodeId NodeAt(const TacticalMap& Map, int X, int Y) { return Map.Nearest(Arena::At(X, Y), 10.0); }

/** Eye to eye; lines that only graze a corner may differ by direction, and either answer is right. */
bool InSight(const Arena& Ground, const Vec3& A, const Vec3& B, bool bExpected)
{
	const Vec3 From = Raised(A, 150.0);
	const Vec3 To = Raised(B, 150.0);
	return Ground.Clear(From, To) == bExpected || Ground.Clear(To, From) == bExpected;
}

const Arena& Rooms()
{
	// Two rooms, one door at (10, 5).
	static const Arena Ground = Arena::Parse({
		"#####################",
		"#.........#.........#",
		"#.........#.........#",
		"#.........#.........#",
		"#.........#.........#",
		"#...................#",
		"#.........#.........#",
		"#.........#.........#",
		"#.........#.........#",
		"#.........#.........#",
		"#####################"});
	return Ground;
}
}

TEST(CoverIsFoundWithItsDirectionAndHeight)
{
	Arena Ground = Arena::Parse({
		".........",
		".........",
		"....o....",
		".........",
		".........",
		"....#....",
		".........",
		"........."});
	const TacticalMap& Map = Ground.Read();
	const MapNode& BehindLow = *Map.Find(NodeAt(Map, 3, 2));
	const MapNode& BehindWall = *Map.Find(NodeAt(Map, 3, 5));
	const MapNode& Open = *Map.Find(NodeAt(Map, 6, 3));
	const Vec3 East = Arena::At(20, 2);
	const Vec3 West = Arena::At(-20, 2);
	EXPECT(Map.CoverFrom(BehindLow, East) > 0.4);
	EXPECT_EQ(Map.CoverFrom(BehindLow, West), 0.0);
	EXPECT(BehindLow.LowCover && !BehindLow.HighCover);
	EXPECT(BehindWall.LowCover && BehindWall.HighCover);
	EXPECT(Map.CoverFrom(BehindWall, East) >= Map.CoverFrom(BehindLow, East));
	EXPECT(!Open.LowCover && !Open.HighCover);
}

TEST(TheDoorIsTheChokePointAndOpenGroundHasNone)
{
	Arena Ground = Rooms();
	const TacticalMap& Map = Ground.Read();
	const std::vector<NodeId> Chokes = Map.ChokePoints(Arena::At(10, 5), 1500.0, 3);
	REQUIRE(!Chokes.empty());
	EXPECT(Distance(Map.Find(Chokes[0])->Position, Arena::At(10, 5)) <= Cell * 1.01);
	EXPECT(Map.Find(Chokes[0])->Choke > 0.6f);
	EXPECT(Map.Find(NodeAt(Map, 3, 3))->Choke < 0.2f);

	Arena Field(20, 20);
	const TacticalMap& Flat = Field.Read();
	for (int X = 3; X < 17; ++X) { EXPECT(Flat.Find(NodeAt(Flat, X, 10))->Choke < 0.2f); }
}

TEST(CoverHidesACrouchingAgentAndStillAllowsAShot)
{
	int Found = 0;
	for (std::uint64_t Seed = 0; Seed < 30; ++Seed)
	{
		Arena Ground = Arena::Generate(Seed);
		TacticalMap Map = Ground.Read();
		Random Dice(Seed);
		const Threat Danger{Map.All().IdAt(Dice.Below(Map.All().Slots())), {}, 1.0};
		const Threat Enemy{Danger.Node, Map.Find(Danger.Node)->Position, 1.0};
		PlaceQuery Query;
		Query.From = Map.All().IdAt(Dice.Below(Map.All().Slots()));
		Query.Threats = std::span(&Enemy, 1);
		Query.MinRange = 300.0;
		Tracer Trace(Ground, Plenty);
		const Place Cover = Map.FindCover(Query, Trace);
		if (!Cover.IsFound())
		{
			continue;
		}
		++Found;
		EXPECT_EQ(Cover.Guesses, 0);
		const Vec3 Eye = Raised(Enemy.Position, 150.0);
		const Vec3 Hidden = Map.Find(Cover.Node)->Position;
		const Vec3 Peek = Map.Find(Cover.Peek)->Position;
		EXPECT(!Ground.Clear(Eye, Raised(Hidden, 70.0)));
		EXPECT(InSight(Ground, Enemy.Position, Peek, true));
		EXPECT(Distance(Hidden, Peek) < 2.0 * Cell);
		EXPECT(Distance(Hidden, Enemy.Position) >= Query.MinRange && Distance(Hidden, Enemy.Position) <= Query.MaxRange);
		// The route is a real walk from here to there.
		REQUIRE(!Cover.Route.empty());
		EXPECT_EQ(Cover.Route.front(), Query.From);
		EXPECT_EQ(Cover.Route.back(), Cover.Node);
		for (std::size_t I = 1; I < Cover.Route.size(); ++I) { EXPECT(Map.IsLinked(Cover.Route[I - 1], Cover.Route[I])); }
		// A comrade who takes that place makes us look elsewhere.
		Query.Taken = std::span(&Cover.Node, 1);
		const Place Other = Map.FindCover(Query, Trace);
		EXPECT(!Other.IsFound() || Distance(Map.Find(Other.Node)->Position, Hidden) > 0.9 * Cell);
	}
	EXPECT(Found > 22);
}

TEST(FlanksComeFromTheSideAndStayOutOfSight)
{
	int Found = 0;
	double SeenCarefully = 0.0;
	double SeenDirectly = 0.0;
	for (std::uint64_t Seed = 0; Seed < 30; ++Seed)
	{
		Arena Ground = Arena::Generate(Seed);
		TacticalMap Map = Ground.Read();
		Random Dice(Seed);
		const NodeId Target = Map.Nearest(Arena::At(28 + Dice.Below(8), 6 + Dice.Below(16)), 400.0);
		const Threat Enemy{Target, Map.Find(Target)->Position, 1.0};
		PlaceQuery Query;
		Query.From = Map.Nearest(Arena::At(4 + Dice.Below(8), 6 + Dice.Below(16)), 400.0);
		Query.Threats = std::span(&Enemy, 1);
		Query.MinRange = 300.0;
		Query.MaxTravel = 9000.0;
		Query.ExposureWeight = 4.0;
		Tracer Trace(Ground, Plenty);
		const Vec3 Front = Map.Find(Query.From)->Position - Enemy.Position;
		const Place Flank = Map.FindFlank(Query, Front, 0, Trace);
		if (!Flank.IsFound())
		{
			continue;
		}
		++Found;
		const Vec3 End = Map.Find(Flank.Node)->Position;
		EXPECT(Dot(FlatDirection(End - Enemy.Position), FlatDirection(Front)) < 0.75); // well off the axis
		EXPECT(InSight(Ground, Enemy.Position, End, true));
		// Whoever waits at LastHidden is out of sight, and from there on it is all in view.
		for (int I = std::max(0, Flank.LastHidden); I < int(Flank.Route.size()); ++I)
		{
			const Vec3 Step = Map.Find(Flank.Route[std::size_t(I)])->Position;
			EXPECT(InSight(Ground, Enemy.Position, Step, I > Flank.LastHidden));
		}
		PlaceQuery Careless = Query;
		Careless.ExposureWeight = 0.0;
		SeenCarefully += Flank.Exposed;
		SeenDirectly += Map.FindRoute(Careless, Flank.Node, Trace).Exposed;
		// Asked for one side, it keeps to that side.
		for (const int Side : {1, -1})
		{
			if (const Place One = Map.FindFlank(Query, Front, Side, Trace); One.IsFound())
			{
				EXPECT(CrossZ(FlatDirection(Front), FlatDirection(Map.Find(One.Node)->Position - Enemy.Position)) * Side > 0.0);
			}
		}
	}
	EXPECT(Found > 20);
	EXPECT(SeenDirectly > 1.5 * SeenCarefully); // the shortest way to the same place is in view for much longer
}

TEST(AnAmbushSeesTheZoneFromSeveralHiddenPosts)
{
	int Found = 0;
	for (std::uint64_t Seed = 0; Seed < 25; ++Seed)
	{
		Arena Ground = Arena::Generate(Seed);
		TacticalMap Map = Ground.Read();
		const NodeId From = Map.Nearest(Arena::At(33, 14), 600.0);
		const Threat Enemy{From, Map.Find(From)->Position, 1.0};
		PlaceQuery Query;
		Query.From = Map.Nearest(Arena::At(8, 14), 600.0);
		Query.Threats = std::span(&Enemy, 1);
		Query.MinRange = 300.0;
		Query.MaxTravel = 2500.0;
		Tracer Trace(Ground, Plenty);
		const Ambush Trap = Map.FindAmbush(Query, 4, Trace);
		if (Trap.Posts.size() < 2)
		{
			continue;
		}
		++Found;
		const Vec3 Zone = Map.Find(Trap.Zone)->Position;
		for (std::size_t I = 0; I < Trap.Posts.size(); ++I)
		{
			const Vec3 Post = Map.Find(Trap.Posts[I])->Position;
			EXPECT(!Ground.Clear(Raised(Zone, 150.0), Raised(Post, 70.0)));
			int Guesses = 0;
			EXPECT(Map.PeekFrom(Trap.Posts[I], Trap.Zone, Trace, Guesses) != NoId);
			for (std::size_t J = 0; J < I; ++J) { EXPECT(Trap.Posts[I] != Trap.Posts[J]); }
		}
	}
	EXPECT(Found > 15);
}

TEST(ChangesAreReadPieceByPieceToTheSameResultAsAFreshRead)
{
	for (std::uint64_t Seed = 0; Seed < 6; ++Seed)
	{
		Arena Ground = Arena::Generate(Seed);
		TacticalMap Map = Ground.Read();
		Random Dice(Seed);
		// Walls rise and fall in ten places; the walkable ground changes with them.
		for (int I = 0; I < 10; ++I)
		{
			const int X = 2 + Dice.Below(Ground.Width - 4);
			const int Y = 2 + Dice.Below(Ground.Height - 4);
			if (Ground.IsFree(X, Y))
			{
				Ground.Put(X, Y, Dice.Below(2) ? 300.0f : 115.0f);
				EXPECT(Map.RemoveNode(NodeAt(Map, X, Y)));
				for (const auto [DX, DY] : {std::pair{0, 0}, {-1, 0}, {0, -1}, {-1, -1}})
				{
					// Nobody can cut the new corner any more.
					Map.Unlink(NodeAt(Map, X + DX, Y + DY + 1), NodeAt(Map, X + DX + 1, Y + DY));
					Map.Unlink(NodeAt(Map, X + DX, Y + DY), NodeAt(Map, X + DX + 1, Y + DY + 1));
				}
			}
			else
			{
				Ground.Put(X, Y, 0.0f);
				const NodeId New = Map.AddNode(Arena::At(X, Y));
				for (int DX = -1; DX <= 1; ++DX)
				{
					for (int DY = -1; DY <= 1; ++DY)
					{
						if ((DX || DY) && Ground.IsFree(X + DX, Y + DY) && Ground.IsFree(X + DX, Y) && Ground.IsFree(X, Y + DY))
						{
							Map.Link(New, NodeAt(Map, X + DX, Y + DY), Cell * std::hypot(DX, DY), Cell * std::hypot(DX, DY));
						}
					}
				}
				for (const auto [A, B] : {std::pair{1, 1}, {1, -1}, {-1, 1}, {-1, -1}})
				{
					if (Ground.IsFree(X + A, Y) && Ground.IsFree(X, Y + B) && Ground.IsFree(X + A, Y + B))
					{
						Map.Link(NodeAt(Map, X + A, Y), NodeAt(Map, X, Y + B), Cell * std::sqrt(2.0), Cell * std::sqrt(2.0));
					}
				}
			}
			Map.MarkChanged(Arena::At(X, Y), 0.75 * Cell);
			Tracer Little(Ground, 200);
			Map.Update(Little, 20);
			EXPECT(Little.Used() <= 200 + 64);
		}
		Tracer Trace(Ground, Plenty);
		for (int Round = 0; Map.Pending() && Round < 100000; ++Round) { Map.Update(Trace, 50); }
		EXPECT_EQ(Map.Pending(), 0);

		TacticalMap Fresh;
		Ground.Fill(Fresh);
		Fresh.Update(Trace, Plenty);
		REQUIRE(Map.All().Num() == Fresh.All().Num());
		int Different = 0;
		for (int Slot = 0; Slot < Fresh.All().Slots(); ++Slot)
		{
			const MapNode& Right = *Fresh.All().At(Slot);
			const MapNode& Mine = *Map.Find(Map.Nearest(Right.Position, 10.0));
			Different += Mine.LowCover != Right.LowCover || Mine.HighCover != Right.HighCover || Mine.LinkCount != Right.LinkCount
				|| std::fabs(Mine.Choke - Right.Choke) > 0.051f;
		}
		EXPECT_EQ(Different, 0);
		// Remembered sight lines must have been dropped where walls changed.
		for (int I = 0; I < 200; ++I)
		{
			const int A = Dice.Below(Fresh.All().Slots());
			const int B = Dice.Below(Fresh.All().Slots());
			const Vec3 From = Fresh.All().At(A)->Position;
			const Vec3 To = Fresh.All().At(B)->Position;
			EXPECT_EQ(int(Map.Sees(Map.Nearest(From, 10.0), Map.Nearest(To, 10.0), Stance::Stand, Trace)),
				int(Fresh.Sees(Fresh.Nearest(From, 10.0), Fresh.Nearest(To, 10.0), Stance::Stand, Trace)));
		}
	}
}

TEST(AFallenBarricadeIsNoticedWithoutBeingReported)
{
	Arena Ground(7, 5);
	for (int Y = 0; Y < 5; ++Y) { Ground.Put(3, Y, 300.0f); }
	TacticalMap Map = Ground.Read();
	const NodeId Left = NodeAt(Map, 2, 2);
	const NodeId Right = NodeAt(Map, 4, 2);
	Tracer Trace(Ground, Plenty);
	EXPECT(Map.Sees(Left, Right, Stance::Stand, Trace) == Seen::Hidden);
	EXPECT(Map.Find(Left)->HighCover != 0);
	for (int Y = 0; Y < 5; ++Y) { Ground.Put(3, Y, 0.0f); }
	for (int I = 0; I < 600; ++I) // 30 s of the game
	{
		Tracer Little(Ground, 80);
		Map.Update(Little, 24);
		EXPECT(Little.Used() <= 32);
	}
	EXPECT(Map.Sees(Left, Right, Stance::Stand, Trace) == Seen::Visible);
	EXPECT_EQ(int(Map.Find(Left)->HighCover), 0);
}

TEST(ReportedChangesAreNoticedWithinAFewUpdatesHoweverManyThereAre)
{
	for (const int Doors : {1, 60})
	{
		Arena Ground(7, Doors + 2);
		for (int Y = 0; Y < Ground.Height; ++Y) { Ground.Put(3, Y, 300.0f); }
		TacticalMap Map = Ground.Read();
		Tracer Trace(Ground, Plenty);
		for (int Y = 1; Y <= Doors; ++Y) { EXPECT(Map.Sees(NodeAt(Map, 2, Y), NodeAt(Map, 4, Y), Stance::Stand, Trace) == Seen::Hidden); }
		for (int Y = 1; Y <= Doors; ++Y)
		{
			Ground.Put(3, Y, 0.0f);
			Map.MarkChanged(Arena::At(3, Y), 0.5 * Cell);
		}
		for (int I = 0; I < 5; ++I) { Map.Update(Trace, 24); }
		for (int Y = 1; Y <= Doors; ++Y) { EXPECT(Map.Sees(NodeAt(Map, 2, Y), NodeAt(Map, 4, Y), Stance::Stand, Trace) == Seen::Visible); }
	}
}

TEST(TheMapRefusesNonsense)
{
	Arena Ground(4, 4);
	TacticalMap Map;
	Tracer Trace(Ground, 100);
	EXPECT_EQ(Map.AddNode({std::nan(""), 0.0, 0.0}), NoId);
	EXPECT_EQ(Map.AddNode({0.0, 1.0e20, 0.0}), NoId);
	const NodeId A = Map.AddNode({});
	const NodeId B = Map.AddNode({150.0, 0.0, 0.0});
	EXPECT(!Map.Link(A, A, 1.0, 1.0));
	EXPECT(!Map.Link(A, 12345, 1.0, 1.0));
	EXPECT(!Map.Link(A, B, std::nan(""), -1.0));
	EXPECT(Map.Link(A, B, 150.0, Infinite)); // one way, like a ledge
	EXPECT(Map.IsLinked(A, B));
	EXPECT(Map.RemoveNode(B) && !Map.RemoveNode(B));
	EXPECT(!Map.IsLinked(A, B));
	const NodeId Again = Map.AddNode({150.0, 0.0, 0.0});
	EXPECT(Again != B && !Map.Find(B)); // same slot, but the old id stays dead
	PlaceQuery Query;
	Query.From = B;
	const Threat Gone{B, {}, std::nan("")};
	Query.Threats = std::span(&Gone, 1);
	EXPECT(!Map.FindCover(Query, Trace).IsFound());
	EXPECT(!Map.FindFlank(Query, {}, 1, Trace).IsFound());
	EXPECT(!Map.FindRoute(Query, A, Trace).IsFound());
	EXPECT(Map.FindAmbush(Query, 3, Trace).Posts.empty());
	Query.From = A;
	Map.FindCover(Query, Trace);
	Map.FindRetreat(Query, Trace);
	Map.FindVantage(Query, Trace);
	Map.FindRing(Query, Trace);
	Map.MarkChanged({std::nan(""), 0.0, 0.0}, 100.0);
	Map.MarkChanged({}, std::nan(""));
	Map.MarkChanged({}, 1.0e300);
	Map.Update(Trace, 100);
	EXPECT(TacticalMap().Sees(0, 1, Stance::Stand, Trace) != Seen::Visible);
	EXPECT_EQ(TacticalMap().Nearest({}, 1.0e9), NoId);
}

namespace
{
/** A ground floor, an upper floor above part of it, stairs between them, and a door that can be shut. */
class House final : public GroundQuery
{
public:
	bool bDoorOpen = true;
	bool bUpperFloor = true;
	int Asked = 0;

	bool Project(const Vec3& At, double Radius, double Height, Vec3& Found) override
	{
		++Asked;
		double Best = Height;
		bool bFound = false;
		const auto Offer = [&](double Z)
		{
			if (std::fabs(Z - At.Z) <= Best)
			{
				Best = std::fabs(Z - At.Z);
				Found = {At.X, At.Y, Z};
				bFound = true;
			}
		};
		(void)Radius;
		if (At.X < 0.0 || At.Y < 0.0 || At.X > 3000.0 || At.Y > 1500.0) { return false; }
		const bool bStairs = At.X > 1500.0 && At.X < 2400.0 && At.Y > 1200.0;
		const bool bWall = std::fabs(At.X - 1200.0) < 60.0 && !(bDoorOpen && std::fabs(At.Y - 600.0) < 100.0);
		if (bStairs) { Offer((At.X - 1500.0) / 900.0 * 400.0); }
		else if (!bWall) { Offer(0.0); }
		if (bUpperFloor && At.X >= 2400.0) { Offer(400.0); }
		return bFound;
	}
	double WalkDistance(const Vec3& A, const Vec3& B) override
	{
		++Asked;
		for (int I = 1; I < 8; ++I)
		{
			Vec3 Found;
			const Vec3 Between = A + (B - A) * (I / 8.0);
			if (!Project(Between, 10.0, 60.0, Found)) { return -1.0; }
			--Asked;
		}
		return Distance(A, B);
	}
};
}

TEST(TheSamplerClimbsStairsFindsFloorsAndNoticesDoors)
{
	House Ground;
	TacticalMap Map;
	WalkSampler Sampler;
	Sampler.SetSeeds({{300.0, 600.0, 0.0}});
	const auto Reaches = [&](const Vec3& From, const Vec3& To)
	{
		bool bFound = false;
		const NodeId Goal = Map.Nearest(To, 150.0);
		Map.Flood(Map.Nearest(From, 150.0), 1.0e6, [](int, const MapLink& Way) { return Way.Length; },
			[&](int Slot, double) { bFound |= Map.All().IdAt(Slot) == Goal; return bFound; });
		return Goal != NoId && bFound;
	};
	const auto Run = [&](int Steps)
	{
		for (int I = 0; I < Steps; ++I)
		{
			Ground.Asked = 0;
			Sampler.Update(Map, Ground, 100);
			EXPECT(Ground.Asked <= 100 + 32); // finishes the node it is working on
		}
	};
	Run(100);
	EXPECT(!Sampler.IsSpreading());
	const Vec3 Start{300.0, 600.0, 0.0};
	const Vec3 Upstairs{2700.0, 600.0, 400.0};
	const Vec3 Below{2700.0, 600.0, 0.0};
	EXPECT(Reaches(Start, Below));
	EXPECT(Reaches(Start, Upstairs));
	EXPECT(Map.Nearest(Upstairs, 100.0) != Map.Nearest(Below, 100.0));

	Ground.bDoorOpen = false;
	Run(100);
	EXPECT(!Reaches(Start, Below));
	EXPECT(!Reaches(Start, Upstairs));
	Ground.bDoorOpen = true;
	Run(200);
	EXPECT(Reaches(Start, Upstairs));
	Ground.bUpperFloor = false;
	Run(100);
	EXPECT_EQ(Map.Nearest(Upstairs, 100.0), NoId);

	Sampler.SetSeeds({{std::nan(""), 0.0, 0.0}});
	Run(100);
	EXPECT_EQ(Map.All().Num(), 0); // nobody is near any of it
}
