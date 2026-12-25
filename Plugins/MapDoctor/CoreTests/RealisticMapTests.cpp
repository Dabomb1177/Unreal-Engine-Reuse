// Maps as they are built in practice, with a navmesh that has the flaws of the one Unreal builds with the
// settings of a new project: houses with railings and furniture, spiral stairs, landscape, debris, crude collision.
#include "TestLevel.h"

#include <functional>
#include <random>

using namespace reuse::mapdoctor;
using namespace testworld;

namespace
{
void Ground(Level& L, double Width, double Depth, double Fence = 300)
{
	World& M = L.Map;
	M.Box(0, 0, -50, Width, Depth, 0, "Ground");
	M.Box(-20, -20, -50, Width + 20, 0, Fence, "Fence");
	M.Box(-20, Depth, -50, Width + 20, Depth + 20, Fence, "Fence");
	M.Box(-20, 0, -50, 0, Depth, Fence, "Fence");
	M.Box(Width, 0, -50, Width + 20, Depth, Fence, "Fence");
}

/** 8 x 7 m with two storeys, a stair that turns on a landing, railings, furniture and a flat roof. */
void House(Level& L, double X, double Y)
{
	World& M = L.Map;
	constexpr double W = 800, D = 700, Storey = 300, Wide = 110, Tread = 28, Rise = Storey / 18, Rail = 6;
	const auto Wall = [&](double X0, double Y0, double X1, double Y1, double Z0, double Z1) { M.Box(X + X0, Y + Y0, Z0, X + X1, Y + Y1, Z1, "HouseWall"); };
	Wall(0, 0, 340, 20, 0, Storey);
	Wall(460, 0, W, 20, 0, Storey);
	Wall(340, 0, 460, 20, 220, Storey);
	Wall(0, 0, 300, 20, Storey, 2 * Storey);
	Wall(500, 0, W, 20, Storey, 2 * Storey);
	Wall(300, 0, 500, 20, Storey, Storey + 100);
	Wall(300, 0, 500, 20, Storey + 220, 2 * Storey);
	Wall(0, 20, 20, D, 0, 2 * Storey);
	Wall(W - 20, 20, W, D, 0, 2 * Storey);
	Wall(20, D - 20, W - 20, D, 0, 2 * Storey);
	const double Left = X + 200, Right = Left + 9 * Tread, Back = Y + D - 20, Front = Back - 2 * Wide - 10;
	for (int I = 0; I < 9; ++I)
	{
		M.Box(Left + I * Tread, Back - Wide, 0, Left + (I + 1) * Tread, Back, (I + 1) * Rise, "Stairs");
		M.Box(Right - (I + 1) * Tread, Front, 0, Right - I * Tread, Front + Wide, (10 + I) * Rise, "Stairs");
	}
	M.Box(Right, Front, 0, Right + 120, Back, 9 * Rise, "Landing");
	M.Box(Left, Front + Wide, 0, Right, Back - Wide, Storey + 100, "StairWall");
	M.Box(X + 20, Y + 20, Storey - 20, X + W - 20, Front, Storey, "UpperFloor");
	M.Box(X + 20, Front, Storey - 20, Left, Back, Storey, "UpperFloor");
	M.Box(Right + 120, Front, Storey - 20, X + W - 20, Back, Storey, "UpperFloor");
	M.Box(Left, Front - Rail, Storey, Right + 120, Front, Storey + 100, "Railing");
	M.Box(Left - Rail, Back - Wide - 10, Storey, Left, Back, Storey + 100, "Railing");
	M.Box(Right + 120, Front, Storey, Right + 120 + Rail, Back, Storey + 100, "Railing");
	M.Box(X, Y, 2 * Storey, X + W, Y + D, 2 * Storey + 20, "Roof");
	M.Box(X + 550, Y + 150, 70, X + 710, Y + 240, 75, "Table");
	for (int Leg = 0; Leg < 4; ++Leg)
	{
		const double LX = X + 552 + Leg % 2 * 150, LY = Y + 152 + Leg / 2 * 80;
		M.Box(LX, LY, 0, LX + 6, LY + 6, 70, "Table");
	}
	M.Box(X + 30, Y + 60, 0, X + 120, Y + 260, 45, "Sofa");
	M.Box(X + 20, Y + 60, 0, X + 45, Y + 260, 90, "Sofa");
	M.Box(X + 300, Y + 150, 0, X + 480, Y + 300, 1.5, "Rug");
	M.Box(X + 600, Y + 60, Storey, X + 770, Y + 260, Storey + 55, "Bed");
}

/** Wedge steps round a pole, each 25 cm thick, with posts along the outside, up to a deck. */
void SpiralStairs(Level& L, double Rise, bool bRailing)
{
	constexpr double CX = 800, CY = 800, Inner = 30, Outer = 190, Turn = 15 * Degrees;
	Ground(L, 1600, 1600, 700);
	const int Count = static_cast<int>(std::round(340 / Rise));
	const double Deep = 2 * Outer * std::tan(Turn / 2);
	const auto Around = [&](double Radius, double Wide, int I, double High, const char* Name) {
		const double Angle = (I + 0.5) * Turn, X = CX + Radius * std::cos(Angle), Y = CY + Radius * std::sin(Angle);
		L.Map.Box(X - Wide / 2, Y - Deep / 2, std::max(0.0, (I + 1) * Rise - 25), X + Wide / 2, Y + Deep / 2, (I + 1) * Rise + High, Name).Yaw = Angle;
	};
	for (int I = 0; I < Count; ++I)
	{
		Around((Inner + Outer) / 2, Outer - Inner, I, 0, "SpiralStep");
		if (bRailing)
		{
			Around(Outer + 3, 6, I, 95, "SpiralRailing");
		}
	}
	L.Map.Box(CX - 20, CY - 20, 0, CX + 20, CY + 20, 440, "Pole");
	// The deck begins where the last step ends.
	const double End = Count * Turn / Degrees;
	if (std::fabs(End - 300) < 1)
	{
		L.Map.Box(610, 400, 320, 990, 660, 340, "Deck");
	}
	L.Spawn(200, 200);
	L.Start(1400, 1400);
}

double Hills(double X, double Y) { return 60 * std::sin(X / 310) + 45 * std::cos(Y / 270) + 25 * std::sin((X + Y) / 130); }

void Landscape(Level& L)
{
	L.Map.Surface(0, 0, 3000, 3000, 100, "Landscape", Hills);
	L.Spawn(120, 120, Hills(120, 120));
	L.Start(2880, 2880, Hills(2880, 2880));
}

/** Containers, cars and a closed building on open ground: solid objects with navmesh on top and inside. */
void Street(Level& L)
{
	World& M = L.Map;
	Ground(L, 4000, 2000);
	for (int I = 0; I < 4; ++I)
	{
		const double X = 500 + 800 * I, Y = 300 + 200 * (I % 2);
		M.Box(X, Y, 0, X + 610, Y + 245, 260, "Container").Yaw = 0.4 * I;
	}
	for (int I = 0; I < 3; ++I)
	{
		const double X = 600 + 1000 * I;
		M.Box(X, 1300, 25, X + 450, 1480, 85, "Car").Yaw = 0.2 * I;
		M.Box(X + 110, 1315, 85, X + 330, 1465, 145, "Car");
	}
	M.Box(3000, 1500, 0, 3700, 1980, 400, "Building");
	L.Spawn(100, 100);
	L.Start(3900, 1000);
}

/** Two decks with stairs, joined by the top of a thin wall that nobody should have to walk along. */
void Parapet(Level& L, bool bSteepRamp)
{
	World& M = L.Map;
	Ground(L, 2400, 1000);
	M.Box(0, 700, 0, 600, 1000, 280, "DeckA");
	M.Stairs(600 + 480, 760, 960, 0, 16, 17.5, -30, 0, "Stairs");
	M.Box(1600, 700, 0, 2400, 1000, 280, "DeckB");
	if (bSteepRamp)
	{
		Solid& Ramp = M.Box(1800, 500, 0, 2000, 700, 0, "Ramp");
		Ramp.bAlongY = true;
		Ramp.TopHigh = 280;
	}
	else
	{
		M.Stairs(1600 - 480, 760, 960, 0, 16, 17.5, 30, 0, "Stairs");
	}
	M.Box(550, 980, 0, 1650, 1000, 300, "Parapet");
	L.Spawn(150, 100);
	L.Start(2200, 100);
}

struct Expected
{
	Cause Why;
	const char* Object;
	Vec At;
	double Within;
};

struct Scene
{
	const char* Name;
	std::function<void(Level&)> Build;
	std::vector<Expected> Findings;
	/** Pieces of navmesh that the one minor finding about unneeded navmesh lists. */
	int Islands = 0;
	/** What the fix says, and what doing it changes. Afterwards no finding is left. */
	const char* Fix = nullptr;
	std::function<void(Level&)> Follow{};
};

/** How far the scenes are turned against the grids of the navmesh and of the core. */
#if defined(__SANITIZE_ADDRESS__)
constexpr double Turns[] = {17};
#else
constexpr double Turns[] = {0, 17, 45};
#endif

Survey Examined(Level& L, const std::function<void(Level&)>& Build, double Turn)
{
	L.bLikeUnreal = true;
	// The default character on the navmesh of a new project.
	L.Input.Character = {34, 176, 45, 44.7, 600};
	L.Input.NavAgent = {34, 176, 35, 44, 600};
	L.Options.ViewDistance = 0;
	L.Options.HordeSize = 1;
	L.Map.Angle = Turn * Degrees;
	L.Map.Offset = {Turn * 71.3, -Turn * 39.1, Turn * 3};
	Build(L);
	L.Prepare();
	return L.Run();
}

void ExpectScene(const Scene& One, double Turn)
{
	Level L;
	const Survey Result = Examined(L, One.Build, Turn);
	std::vector<Finding> Left;
	int Islands = 0;
	for (const Finding& Found : Result.Findings)
	{
		if (Found.Why == Cause::NavmeshIsland && Found.Level == Severity::Minor)
		{
			Islands += static_cast<int>(Found.Spots.size());
			continue;
		}
		Left.push_back(Found);
	}
	bool bRight = Result.bComplete && Left.size() == One.Findings.size() && Islands == One.Islands;
	for (const Expected& Want : One.Findings)
	{
		bRight &= std::any_of(Left.begin(), Left.end(), [&](const Finding& Found) {
			const Vec At = L.Map.ToLocal(Found.Position);
			return Found.Why == Want.Why && Found.Object == Want.Object && std::hypot(At.X - Want.At.X, At.Y - Want.At.Y, At.Z - Want.At.Z) <= Want.Within
				&& (!One.Fix || Found.Fix.find(One.Fix) != std::string::npos);
		});
	}
	if (!bRight)
	{
		coretest::Fail(__FILE__, __LINE__, std::string(One.Name) + " turned by " + std::to_string(Turn) + List(Result, L.Map));
	}
	if (One.Follow)
	{
		Level Repaired;
		const Survey After = Examined(Repaired, [&](Level& M) { One.Build(M); One.Follow(M); }, Turn);
		if (!After.bComplete || std::any_of(After.Findings.begin(), After.Findings.end(), [](const Finding& Found) { return Found.Level != Severity::Minor; }))
		{
			coretest::Fail(__FILE__, __LINE__, std::string(One.Name) + " after its fix, turned by " + std::to_string(Turn) + List(After, Repaired.Map));
		}
	}
}
}

TEST(OrdinaryMapsRaiseNoFalseAlarm)
{
	const std::vector<Scene> Scenes = {
		{"house", [](Level& L) { Ground(L, 2000, 1800); House(L, 500, 600); L.Spawn(200, 200); L.Start(900, 900, 300); }, {}, 1},
		{"spiral stairs", [](Level& L) { SpiralStairs(L, 17, true); }, {}},
		{"landscape", [](Level& L) { Landscape(L); }, {}},
		{"rocks on a landscape", [](Level& L) {
			Landscape(L);
			std::mt19937 Random(3);
			for (int I = 0; I < 25; ++I)
			{
				const double X = 200 + Random() % 2400, Y = 200 + Random() % 2400, High = 20 + Random() % 160, W = 30 + Random() % 200, D = 30 + Random() % 200;
				L.Map.Box(X, Y, Hills(X, Y) - 60, X + W, Y + D, Hills(X, Y) + High, "Rock").Yaw = (Random() % 628) / 100.0;
			}
		}, {}},
		{"street", [](Level& L) { Street(L); }, {}, 5},
		{"rug and debris", [](Level& L) {
			TwoRooms(L, 200);
			L.Map.Box(200, 200, 0, 700, 500, 2, "Rug");
			std::mt19937 Random(5);
			for (int I = 0; I < 100; ++I)
			{
				const double X = 60 + Random() % 1850, Y = 40 + Random() % 700;
				L.Map.Box(X, Y, 0, X + 10 + Random() % 80, Y + 5 + Random() % 60, 1 + Random() % 22, "Debris").Yaw = (Random() % 628) / 100.0;
			}
		}, {}},
		{"ramp that meets steps", [](Level& L) { Hall(L, 200); L.Map.Box(900, 200, 0, 1220, 400, 0, "Ramp").TopHigh = 80; L.Map.Stairs(1220, 200, 400, 80, 6, 20, 30, 0, "Stairs"); }, {}},
		{"stairs between a wall and a railing", [](Level& L) {
			Hall(L, 170);
			L.Map.Stairs(1100, 200, 330, 0, 10, 17, 30, 0, "Stairs");
			L.Map.Box(1090, 180, 0, 1400, 200, 300, "Wall");
			L.Map.Box(1100, 330, 0, 1400, 336, 270, "Railing");
		}, {}},
		{"decks joined by a parapet", [](Level& L) { Parapet(L, false); }, {}},
		{"edge of the map", [](Level& L) {
			Ground(L, 4000, 3000);
			for (const double At : {500.0, 2500.0})
			{
				L.Map.Box(500, At, 0, 3500, At + 20, 500, "BlockingVolume").bHidden = true;
			}
			for (const double At : {500.0, 3480.0})
			{
				L.Map.Box(At, 500, 0, At + 20, 2520, 500, "BlockingVolume").bHidden = true;
			}
			L.Spawn(1000, 1000);
			L.Start(3000, 2000);
		}, {{Cause::InvisibleWall, "BlockingVolume", {2000, 1500, 0}, 1700}}, 1, "Nothing to do"},
		{"player start that is too tight for a giant", [](Level& L) { TwoRooms(L, 400); L.Input.Character = L.Input.NavAgent = {90, 260, 45, 44, 300}; L.Start(1960, 740); }, {}},
	};
	for (const Scene& One : Scenes)
	{
		for (const double Turn : Turns)
		{
			ExpectScene(One, Turn);
		}
	}
}

TEST(DefectsAreFoundOnTheNavmeshOfUnrealAndTheirFixWorks)
{
	const std::vector<Scene> Scenes = {
		{"stairs that Recast filters out", [](Level& L) { Hall(L, 240); L.Map.Stairs(1160, 200, 400, 0, 8, 30, 30, 0, "Stairs"); },
			{{Cause::StairsNavmeshBroken, "Stairs", {1280, 300, 120}, 160}}, 0, "Ledge Slope Filter Mode to None or Cell Size to 1", [](Level& L) { L.Cells.bFilterSlopes = false; }},
		{"the same stairs with finer cells", [](Level& L) { Hall(L, 240); L.Map.Stairs(1160, 200, 400, 0, 8, 30, 30, 0, "Stairs"); },
			{{Cause::StairsNavmeshBroken, "Stairs", {1280, 300, 120}, 160}}, 0, nullptr, [](Level& L) { L.Cells.CellSize = 14; }},
		{"door too narrow for the cells", [](Level& L) { TwoRooms(L, 100); },
			{{Cause::NavmeshGap, "Ground", {1010, 400, 0}, 80}}, 0, "Cell Size of the map's RecastNavMesh actor to 12 cm", [](Level& L) { L.Cells.CellSize = 12; }},
		{"door that was closed when the navmesh was built", [](Level& L) {
			TwoRooms(L, 160);
			Solid& Door = L.Map.Box(1000, 320, 0, 1008, 480, 220, "Door");
			Door.bCollides = Door.bLooks = false;
			const Vec A = L.Map.ToWorld({1000, 320, 0}), B = L.Map.ToWorld({1008, 480, 220});
			L.Input.Opened.push_back({"Door", {std::min(A.X, B.X), std::min(A.Y, B.Y), std::min(A.Z, B.Z)}, {std::max(A.X, B.X), std::max(A.Y, B.Y), std::max(A.Z, B.Z)}});
		}, {{Cause::NavmeshGap, "Door", {1010, 400, 0}, 80}}, 0, "turn off 'Can Ever Affect Navigation'", [](Level& L) { L.Map.Solids.back().bNav = false; }},
		{"closed door", [](Level& L) { TwoRooms(L, 160); L.Map.Box(1000, 320, 0, 1008, 480, 220, "Door").bMovable = true; },
			{{Cause::NavmeshIsland, "Door", {1000, 400, 0}, 80}}, 0, "OpensInPlay", [](Level& L) { L.Map.Solids.pop_back(); }},
		{"house in one solid shape", [](Level& L) {
			Ground(L, 2000, 1800);
			const std::size_t First = L.Map.Solids.size();
			House(L, 500, 600);
			for (std::size_t I = First; I < L.Map.Solids.size(); ++I)
			{
				L.Map.Solids[I].bCollides = L.Map.Solids[I].bNav = false;
			}
			L.Map.Box(500, 600, 0, 1300, 1300, 620, "HouseMesh").bLooks = false;
			L.Spawn(200, 200);
			L.Start(1500, 200);
		}, {{Cause::CollisionFillsOpening, "HouseMesh", {900, 950, 0}, 200}}, 1, "one box per wall"},
		{"porch with two high steps", [](Level& L) { Hall(L, 165); L.Map.Stairs(1340, 200, 400, 0, 2, 55, 30, 0, "Stairs"); },
			{{Cause::StairStepTooHigh, "Stairs", {1370, 300, 80}, 120}}},
		{"parapet beside a steep ramp", [](Level& L) { Parapet(L, true); },
			{{Cause::SlopeTooSteep, "Ramp", {1900, 600, 140}, 150}}},
		{"ledge that rounded heights hide", [](Level& L) { Hall(L, 50); L.Map.Stairs(1340, 450, 600, 0, 2, 17, 30, 0, "Stairs"); L.Input.NavAgent.StepHeight = 45; },
			{{Cause::LedgeTooHigh, "Platform", {1400, 220, 25}, 230}}, 0, "set it to 30", [](Level& L) { L.Input.NavAgent.StepHeight = 30; }},
		{"spiral stairs with high steps", [](Level& L) { SpiralStairs(L, 48.5714, false); L.Map.Box(380, 780, 320, 750, 1100, 340, "Deck"); L.Start(560, 950, 340); },
			{{Cause::StairStepTooHigh, "SpiralStep", {800, 800, 170}, 300}}},
		{"deck that only an elevator serves", [](Level& L) { Hall(L, 0); L.Map.Box(1400, 0, 280, 2000, 600, 300, "Deck"); L.Map.Box(1200, 200, 0, 1390, 400, 10, "Elevator").bMovable = true; L.Start(1800, 300, 300); },
			{{Cause::NavmeshIsland, "Deck", {1700, 300, 300}, 100}}},
	};
	for (const Scene& One : Scenes)
	{
		for (const double Turn : Turns)
		{
			ExpectScene(One, Turn);
		}
	}
}
