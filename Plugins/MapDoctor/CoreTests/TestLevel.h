// Small maps in local coordinates with everything Examine needs.
#pragma once

#include "TestRecast.h"
#include "TestWorld.h"
#include "coretest.h"

#include <memory>

namespace testworld
{
constexpr double Degrees = 3.14159265358979323846 / 180;

/** A map in local coordinates with everything Examine needs. */
struct Level
{
	World Map;
	MapInput Input;
	Settings Options;
	double Voxel = 5;
	/** Builds the navmesh as Unreal does instead of a clean one. */
	bool bLikeUnreal = false;
	RecastSettings Cells;
	struct NavLink
	{
		Vec From, To;
		bool bBothWays;
	};
	std::vector<NavLink> NavLinks;

	Level()
	{
		Input.Character = {42, 180, 45, 45, 300};
		Input.NavAgent = Input.Character;
	}
	void Prepare()
	{
		Map.Prepare();
		if (bLikeUnreal)
		{
			const auto Built = std::make_shared<Recast>(Map, Input.NavAgent, Cells);
			Input.NavCellSize = Cells.CellSize;
			Input.NavCellHeight = Cells.CellHeight;
			Input.Nav = Built->Polys;
			Map.HeightOnNav = [Built](std::int32_t Poly, const Vec& P) { return Built->HeightAt(Poly, P); };
		}
		else
		{
			Input.Nav = BuildNav(Map, Input.NavAgent, Voxel);
		}
		for (const NavLink& One : NavLinks)
		{
			const auto PolyAt = [this](const Vec& P) {
				for (std::size_t I = 0; I < Input.Nav.size(); ++I)
				{
					const std::vector<Vec>& C = Input.Nav[I].Corners;
					const Vec Low = Map.ToLocal(C[0]), High = Map.ToLocal(C[C.size() / 2]);
					if (C.size() == 4 && P.X >= Low.X && P.Y >= Low.Y && P.X <= High.X && P.Y <= High.Y && std::fabs(P.Z - Low.Z) < 50)
					{
						return static_cast<std::int32_t>(I);
					}
				}
				return -1;
			};
			const std::int32_t From = PolyAt(One.From), To = PolyAt(One.To), Link = static_cast<std::int32_t>(Input.Nav.size());
			REQUIRE(From >= 0 && To >= 0);
			Input.Nav.push_back({{Map.ToWorld(One.From), Map.ToWorld(One.To)}, {To}});
			Input.Nav[static_cast<std::size_t>(From)].Neighbors.push_back(Link);
			if (One.bBothWays)
			{
				Input.Nav[static_cast<std::size_t>(To)].Neighbors.push_back(Link);
				Input.Nav.back().Neighbors.push_back(From);
			}
		}
	}
	void Spawn(double X, double Y, double Z = 0) { Input.Spawns.push_back({"Spawn" + std::to_string(Input.Spawns.size()), Map.ToWorld({X, Y, Z})}); }
	void Start(double X, double Y, double Z = 0) { Input.PlayerStarts.push_back({"Start" + std::to_string(Input.PlayerStarts.size()), Map.ToWorld({X, Y, Z})}); }
	Survey Run() { return Examine(Map, Input, Options); }
};

constexpr double Thick = 20;

/** A wall along Y at X with an opening, or none if its width is 0. */
inline void WallAt(World& Map, double X, double Y0, double Y1, double Door, double DoorWidth, double Z = 0)
{
	if (DoorWidth <= 0)
	{
		Map.Box(X, Y0, Z, X + Thick, Y1, Z + 300, "Wall");
		return;
	}
	Map.Box(X, Y0, Z, X + Thick, Door - DoorWidth / 2, Z + 300, "DoorWall");
	Map.Box(X, Door + DoorWidth / 2, Z, X + Thick, Y1, Z + 300, "DoorWall");
}

/** Two rooms of 10 x 8 m joined by a door in the middle. The spawn is in the left one. */
inline void TwoRooms(Level& L, double DoorWidth)
{
	World& M = L.Map;
	M.Box(-Thick, -Thick, -50, 2020 + Thick, 800 + Thick, 0, "Ground");
	M.Box(-Thick, -Thick, 0, 2020 + Thick, 0, 300, "Outer");
	M.Box(-Thick, 800, 0, 2020 + Thick, 800 + Thick, 300, "Outer");
	WallAt(M, -Thick, 0, 800, 0, 0);
	WallAt(M, 2020, 0, 800, 0, 0);
	WallAt(M, 1000, 0, 800, 400, DoorWidth);
	L.Spawn(150, 100);
	L.Start(1900, 100);
}

/** A hall with a platform of the given height at its right end. */
inline void Hall(Level& L, double PlatformHeight)
{
	World& M = L.Map;
	M.Box(-Thick, -Thick, -50, 2000 + Thick, 600 + Thick, 0, "Ground");
	M.Box(-Thick, -Thick, 0, 2000 + Thick, 0, 700, "Outer");
	M.Box(-Thick, 600, 0, 2000 + Thick, 600 + Thick, 700, "Outer");
	M.Box(-Thick, 0, 0, 0, 600, 700, "Outer");
	M.Box(2000, 0, 0, 2000 + Thick, 600, 700, "Outer");
	if (PlatformHeight > 0)
	{
		M.Box(1400, 0, 0, 2000, 600, PlatformHeight, "Platform");
	}
	L.Spawn(150, 100);
	L.Options.ViewDistance = 0;
	L.Start(1850, 300, PlatformHeight);
}

inline std::string List(const Survey& Result, const World& Map)
{
	std::string Text;
	for (const Finding& One : Result.Findings)
	{
		const Vec At = Map.ToLocal(One.Position);
		Text += "\n    " + One.Id + " at " + std::to_string(static_cast<int>(At.X)) + " " + std::to_string(static_cast<int>(At.Y)) + " "
			+ std::to_string(static_cast<int>(At.Z)) + " " + ToText(One.Level) + " share " + std::to_string(One.RouteShare) + " object " + One.Object + ", measured "
			+ std::to_string(One.Measured);
		for (const std::string& Line : One.Evidence)
		{
			Text += "\n      " + Line;
		}
		Text += "\n      -> " + One.Fix;
	}
	for (const Passage& One : Result.Passages)
	{
		const Vec At = Map.ToLocal(One.Position);
		Text += "\n    passage at " + std::to_string(static_cast<int>(At.X)) + " " + std::to_string(static_cast<int>(At.Y)) + " " + std::to_string(static_cast<int>(At.Z)) + " width "
			+ std::to_string(One.Width) + " share " + std::to_string(One.RouteShare);
	}
	for (const std::string& Note : Result.Notes)
	{
		Text += "\n    note: " + Note;
	}
	return Text;
}
}
