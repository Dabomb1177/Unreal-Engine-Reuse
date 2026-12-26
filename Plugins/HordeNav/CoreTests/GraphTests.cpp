#include "TestLevel.h"

#include <set>

namespace
{
int Find(std::vector<int>& Parent, int I)
{
	while (Parent[I] != I)
	{
		I = Parent[I] = Parent[Parent[I]];
	}
	return I;
}

std::vector<int> Islands(const Graph& G)
{
	std::vector<int> Parent(G.CellCount());
	for (int I = 0; I < G.CellCount(); ++I)
	{
		Parent[I] = I;
	}
	for (int I = 0; I < G.CellCount(); ++I)
	{
		G.VisitFrom(I, [&](int L) { Parent[Find(Parent, I)] = Find(Parent, G.GetLink(L).To); });
	}
	for (int I = 0; I < G.CellCount(); ++I)
	{
		Parent[I] = Find(Parent, I);
	}
	return Parent;
}

std::vector<Polygon> Turned(std::vector<Polygon> Polygons, float Angle, Vec2 Shift)
{
	for (Polygon& P : Polygons)
	{
		for (Vec3& V : P.Points)
		{
			V = {V.X * std::cos(Angle) - V.Y * std::sin(Angle) + Shift.X, V.X * std::sin(Angle) + V.Y * std::cos(Angle) + Shift.Y, V.Z};
		}
	}
	return Polygons;
}
}

/** The graph connects two places exactly when the surface does, at any angle to the grid and however narrow the gaps. */
TEST(GraphKeepsEveryConnectionOfTheSurface)
{
	int Openings = 0, Islets = 0;
	for (int Seed = 0; Seed < (Slow ? 8 : 40); ++Seed)
	{
		Dice D(Seed);
		const Level L = RandomRooms(D, 3, 3, 400);
		const Baked B(L, 35);
		// What is connected, by flooding the voxels.
		const Baked::Sheet& S = B.Sheets[0];
		std::vector<int> Label(S.Rect.size());
		for (int I = 0; I < int(Label.size()); ++I)
		{
			Label[I] = I;
		}
		for (int Y = 0; Y < S.H; ++Y)
		{
			for (int X = 0; X < S.W; ++X)
			{
				if (B.At(0, X, Y) >= 0)
				{
					B.Around(0, X, Y, [&](std::size_t, int Nx, int Ny) { Label[Find(Label, Y * S.W + X)] = Find(Label, Ny * S.W + Nx); });
				}
			}
		}
		std::map<int, int> SizeOf;
		for (int I = 0; I < S.W * S.H; ++I)
		{
			SizeOf[Find(Label, I)] += B.At(0, I % S.W, I / S.W) >= 0;
		}
		const auto IsIslet = [&](int Size) { return float(Size) * 100 < Graph::SmallestIsland; };
		const float Angle = Seed % 3 == 0 ? 0 : D.Real(0, 6.28f);
		const Vec2 Shift = Seed % 3 == 0 ? Vec2{} : Vec2{D.Real(-9000, 9000), D.Real(-9000, 9000)};
		GraphConfig Config;
		Config.Inset = 35;
		Config.CellSize = Seed % 2 ? 50.f : 80.f;
		BuildStats Stats;
		const std::unique_ptr<Graph> G = Graph::Build(Turned(B.Polygons, Angle, Shift), Config, &Stats);
		REQUIRE(G);
		EXPECT_EQ(Stats.PolygonsRejected, 0);
		EXPECT_EQ(Stats.PairsWithoutEdge, 0);
		const std::vector<int> Island = Islands(*G);
		const auto Expected = std::count_if(SizeOf.begin(), SizeOf.end(), [&](const auto& Entry) { return !IsIslet(Entry.second); });
		EXPECT_EQ(std::set<int>(Island.begin(), Island.end()).size(), std::size_t(Expected));
		Islets += Stats.PolygonsIgnored;

		std::map<int, int> IslandOf, LabelOf;
		int Missing = 0, Mixed = 0;
		for (int Y = 0; Y < S.H; ++Y)
		{
			for (int X = 0; X < S.W; ++X)
			{
				if (B.At(0, X, Y) < 0 || IsIslet(SizeOf[Find(Label, Y * S.W + X)]))
				{
					continue;
				}
				const Vec2 V{(float(X) + 0.5f) * 10, (float(Y) + 0.5f) * 10};
				const Vec3 P{V.X * std::cos(Angle) - V.Y * std::sin(Angle) + Shift.X, V.X * std::sin(Angle) + V.Y * std::cos(Angle) + Shift.Y, 0};
				const int Cell = G->Locate(P, 150);
				if (Cell == NoIndex)
				{
					++Missing;
					continue;
				}
				if (G->Blocked(P, G->Position(Cell)))
				{
					continue; // Round a corner from every cell; its label cannot be compared.
				}
				const int Voxels = Find(Label, Y * S.W + X), Cells = Island[Cell];
				Mixed += IslandOf.emplace(Voxels, Cells).first->second != Cells;
				Mixed += LabelOf.emplace(Cells, Voxels).first->second != Voxels;
			}
		}
		EXPECT_EQ(Missing, 0);
		EXPECT_EQ(Mixed, 0);
		Openings += int(IslandOf.size());

		// No link leaves the surface or claims more room than there is.
		for (int I = 0; I < G->CellCount(); ++I)
		{
			G->VisitFrom(I, [&](int Index)
			{
				const Link& Out = G->GetLink(Index);
				for (float T = 0; T <= 1; T += 0.25f)
				{
					const Vec3 P = Mix(G->Position(I), G->Position(Out.To), T);
					const Vec2 V = P.Flat() - Shift;
					const Vec3 Local{V.X * std::cos(Angle) + V.Y * std::sin(Angle), V.Y * std::cos(Angle) - V.X * std::sin(Angle), 0};
					const float Real = L.Gap(Local);
					if (Real < 34.8f || Out.Clearance > Real + 1)
					{
						++Mixed;
					}
				}
			});
		}
		EXPECT_EQ(Mixed, 0);
	}
	EXPECT(Openings > 0);
	EXPECT(Slow || Islets > 0);
}

TEST(StackedFloorsStayApart)
{
	Level L;
	L.Room(0, 0, 800, 800, 0);
	L.Room(0, 0, 800, 800, 300);
	L.Wall(200, 250, 200, 550, 300, 500);
	const std::unique_ptr<Graph> G = MakeGraph(L);
	REQUIRE(G);
	// The wall is only upstairs.
	EXPECT_NEAR(G->WallDistance({260, 400, 300}, 150), 60, 6);
	EXPECT_EQ(G->WallDistance({260, 400, 0}, 150), 150.f);
	EXPECT(G->Blocked({150, 400, 300}, {260, 400, 300}));
	EXPECT(!G->Blocked({150, 400, 0}, {260, 400, 0}));
	const std::vector<int> Island = Islands(*G);
	const int Lower = G->Locate({400, 400, 5}, 100), Upper = G->Locate({400, 400, 310}, 100);
	REQUIRE(Lower != NoIndex && Upper != NoIndex);
	EXPECT_NEAR(G->Position(Lower).Z, 0, 1);
	EXPECT_NEAR(G->Position(Upper).Z, 300, 1);
	EXPECT(Island[Lower] != Island[Upper]);
	// Someone in mid jump belongs to the floor below them.
	EXPECT_NEAR(G->Position(G->Locate({400, 400, 170}, 100, 250)).Z, 0, 1);
	EXPECT_EQ(G->Locate({400, 400, 5000}, 100), NoIndex);
}

TEST(GatesCloseEveryWayThroughAndReopen)
{
	Level L;
	L.Room(0, 0, 1000, 600);
	L.WallY(0, 600, 500, {{200, 320}});
	const std::unique_ptr<Graph> G = MakeGraph(L);
	REQUIRE(G);
	const Vec3 Left{300, 260, 0}, Right{700, 260, 0};
	EXPECT(G->ClearLine(Left, Right, 40));
	REQUIRE(G->AttachGate(0, {{500, 200, 0}, {500, 320, 0}}));
	const auto Before = Islands(*G);
	EXPECT_EQ(Before[G->Locate(Left, 100)], Before[G->Locate(Right, 100)]);

	const auto Reach = [&]
	{
		std::vector<int> Queue{G->Locate(Left, 100)};
		std::vector<bool> Seen(G->CellCount());
		Seen[Queue[0]] = true;
		for (std::size_t I = 0; I < Queue.size(); ++I)
		{
			G->VisitFrom(Queue[I], [&](int Index)
			{
				const Link& Out = G->GetLink(Index);
				EXPECT(Out.Twin == NoIndex || G->GetLink(Out.Twin).BackCost == Out.Cost);
				if (Out.Cost != Unreachable && !Seen[Out.To])
				{
					Seen[Out.To] = true;
					Queue.push_back(Out.To);
				}
			});
		}
		return Seen[G->Locate(Right, 100)] ? 1 : 0;
	};
	EXPECT_EQ(Reach(), 1);
	const std::uint32_t Version = G->Version();
	G->UpdateGate(0, false, 0);
	EXPECT(G->Version() != Version);
	EXPECT_EQ(Reach(), 0);
	EXPECT(G->Blocked(Left, Right));
	// A second door in the same place: both must be open.
	REQUIRE(G->AttachGate(1, {{500, 200, 0}, {500, 320, 0}, 220, false}));
	G->UpdateGate(0, true, 0);
	EXPECT_EQ(Reach(), 0);
	G->DetachGate(1);
	EXPECT_EQ(Reach(), 1);
	EXPECT(!G->Blocked(Left, Right));
	// A box around the origin of a door that stands on the floor reaches far below it, and must still close the way.
	REQUIRE(G->AttachGate(1, {{500, 200, -130}, {500, 320, -130}, 260, false}));
	EXPECT_EQ(Reach(), 0);
	EXPECT(G->Blocked(Left, Right));
	G->DetachGate(1);
	EXPECT(!G->AttachGate(2, {{0, 5000, 0}, {100, 5000, 0}}));
	EXPECT(!G->AttachGate(-1, {{0, 0, 0}, {100, 0, 0}}));
	EXPECT(!G->AttachGate(3, {{NAN, 0, 0}, {100, 0, 0}}));
	G->UpdateGate(77, false, 0);
	G->DetachGate(77);
}

/** A door that was closed when the navigation mesh was made leaves a hole. The gate bridges it. */
TEST(GateBridgesAHoleInTheSurface)
{
	Level L;
	L.Room(0, 0, 1000, 600);
	L.Wall(500, 0, 500, 600);
	const std::unique_ptr<Graph> G = MakeGraph(L);
	REQUIRE(G);
	const int A = G->Locate({300, 260, 0}, 100), B = G->Locate({700, 260, 0}, 100);
	EXPECT(Islands(*G)[A] != Islands(*G)[B]);
	EXPECT(G->AttachGate(0, {{500, 200, 0}, {500, 320, 0}}));
	int Bridges = 0;
	for (const Link& Out : G->AllLinks())
	{
		Bridges += Out.Kind == LinkKind::Bridge && Out.Cost != Unreachable;
	}
	EXPECT_EQ(Bridges, 2);
	G->DetachGate(0);
	EXPECT(Islands(*G)[A] != Islands(*G)[B]);
	EXPECT(G->AttachGate(0, {{500, 200, -130}, {500, 320, -130}, 260}));
	G->DetachGate(0);
	EXPECT(!G->AttachGate(0, {{500, 200, 400}, {500, 320, 400}, 260})); // the door of the floor above
}

TEST(GraphSurvivesHostilePolygons)
{
	const float Nan = NAN, Inf = INFINITY;
	std::vector<Polygon> Input;
	Input.push_back({{{0, 0, 0}, {500, 0, 0}, {500, 500, 0}, {0, 500, 0}}, {1, -7, 9999, 0, 1, 1}});
	Input.push_back({{{500, 0, 0}, {500, 500, 0}, {900, 500, 0}, {900, 0, 0}}, {0, 2, 3, 4, 5, 6, 7}}); // clockwise
	Input.push_back({{{Nan, 0, 0}, {1, 0, 0}, {1, 1, 0}}, {0}});
	Input.push_back({{{0, 0, 0}, {Inf, 0, 0}, {1, 1, 0}}, {0}});
	Input.push_back({{}, {0}});
	Input.push_back({{{0, 0, 0}, {100, 0, 0}, {200, 0, 0}}, {0}});
	Input.push_back({{{0, 0, 0}, {400, 0, 0}, {100, 100, 0}, {0, 400, 0}}, {0}}); // not convex
	Input.push_back({{{-900000, -900000, 0}, {900000, -900000, 0}, {900000, 900000, 0}, {-900000, 900000, 0}}, {0}}); // far too large
	for (int I = 0; I < (Slow ? 40 : 120); ++I)
	{
		Input.push_back({{{0, 0, 0}, {60, 0, 0}, {60, 60, 0}, {0, 60, 0}}, {}}); // all in the same place
	}
	BuildStats Stats;
	const std::unique_ptr<Graph> G = Graph::Build(Input, {}, &Stats);
	REQUIRE(G);
	EXPECT_EQ(Stats.PolygonsRejected, 6);
	const std::vector<int> Island = Islands(*G);
	EXPECT_EQ(Island[G->Locate({250, 250, 0}, 100)], Island[G->Locate({700, 250, 0}, 100)]);
	EXPECT_EQ(G->Locate({Nan, 0, 0}, 100), NoIndex);
	EXPECT_EQ(G->Locate({0, 0, 0}, Nan), NoIndex);
	EXPECT(!Graph::Build({}, {}));
	EXPECT(!Graph::Build(std::span(Input).subspan(2, 3), {}));
	EXPECT(Graph::Build(Input, {Nan, Nan, Inf, -1, Nan, Nan, Nan}));
	G->SetPace(0, Nan);
	G->SetPace(0, -5);
	EXPECT_EQ(G->Pace(0), 1.f);
	Crossing Bad;
	Bad.From = {100, 100, 0};
	Bad.To = {Nan, 0, 0};
	EXPECT(!G->AttachCrossing(0, Bad));
	Bad.To = {100, 100, 9000};
	EXPECT(!G->AttachCrossing(0, Bad));
	G->DetachCrossing(0);
	G->DetachCrossing(12);
}

/** What VisitObstacles promises, for any place, size and step: whatever stays within its limits stays off the walls. */
TEST(LimitsKeepCirclesOffWalls)
{
	int Tried = 0, Kept = 0;
	float Least = 1e9f;
	for (int Seed = 0; Seed < (Slow ? 3 : 25); ++Seed)
	{
		Dice D(Seed + 300);
		const Level L = RandomRooms(D, 3, 3, 500);
		const float Inset = D.Real(25, 45);
		const auto G = MakeGraph(L, Inset);
		for (int I = 0; I < 4000; ++I, ++Tried)
		{
			// Mostly right at the edge of the surface, where it matters.
			const std::int32_t Cell = D.Int(0, G->CellCount() - 1);
			const Vec3 At = G->Position(Cell);
			const Vec3 P = G->PullInside({At.X + D.Real(-60, 60), At.Y + D.Real(-60, 60), 0}, Cell);
			const float Radius = D.Real(0.6f, 1) * Inset, Travel = D.Real(1, 50), Angle = D.Real(0, 6.283f);
			const Vec2 Move{std::cos(Angle) * Travel, std::sin(Angle) * Travel};
			if (L.Gap(P) < Inset)
			{
				continue; // Pulled in through a wall: there is no surface here.
			}
			bool bWithin = true;
			G->VisitObstacles(P, Radius, std::max(Travel, 40.f), 0, [&](Vec2 Normal, float Distance, bool)
			{
				bWithin = bWithin && Move.Dot(Normal) <= std::max(Distance - Radius, 0.f);
			});
			if (bWithin)
			{
				++Kept;
				Least = std::min(Least, L.Gap({P.X + Move.X, P.Y + Move.Y, 0}) - Radius);
			}
		}
	}
	std::printf("     %d of %d moves within the limits, least distance to a wall beyond the radius %.2f cm\n", Kept, Tried, Least);
	EXPECT(Least > -0.05f);
	EXPECT(Kept > Tried / 4 && Kept < Tried * 9 / 10);
}
