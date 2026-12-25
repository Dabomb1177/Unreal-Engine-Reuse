#pragma once

#include "Core/MapSearch.h"
#include "Core/Measure.h"

namespace reuse::mapdoctor
{
/** Worst first, with an id for every finding. */
void Arrange(std::vector<Finding>& Findings);

std::string Format(const char* Pattern, ...)
#if defined(__GNUC__) || defined(__clang__)
	__attribute__((format(printf, 1, 2)))
#endif
	;

/** How to change "Radius" or "Height" of the navmesh agent. The fields for them on the RecastNavMesh actor are
 *  overwritten from the project settings, and the actor keeps the size it was made with. */
std::string SetAgentSize(const char* What, double Value);

/** One examination of one map. The steps run in the order in which they are declared. */
class Examiner
{
public:
	Examiner(const WorldProbe& InWorld, const MapInput& InInput, const Settings& InOptions)
		: World(InWorld), Input(InInput), Options(InOptions)
	{
	}
	Survey Run();

private:
	/** What the examination knows about a finding beyond what it reports. */
	struct Lead
	{
		Finding Found;
		/** The connection it breaks, as samples on either side, or -1. */
		std::int32_t U = -1, V = -1;
		std::int32_t Cost = 0;
		enum class Kind : std::uint8_t { Other, Blocks, Missing } Is = Kind::Other;
		/** The spawn it concerns, or -1. */
		std::int32_t Spawn = -1;
		double RegionArea = 0;
		/** Found by looking for a way out of an island. */
		bool bWayOut = false;
	};
	struct Door
	{
		std::int32_t Center = -1, RoomA = -1, RoomB = -1;
		double NavWidth = 0, Width = 0, Rate = 0, Share = 0;
		bool bOnlyWay = false;
		/** A piece of a route through it, and its narrowest place. */
		std::vector<std::int32_t> Line;
		Vec Narrowest;
	};
	struct Room
	{
		std::int32_t Peak = -1;
		double Area = 0;
	};
	struct Trip
	{
		/** Spawn is -1 for a trip that begins at a player start. */
		std::int32_t Spawn, From, Goal, Cost;
		/** Rooms, then doors, then blocking findings that it passes. */
		std::vector<std::int32_t> Passes;
	};

	void PlaceSpawns();
	void FindReachable();
	bool IsBrush(const std::vector<std::int32_t>& Path) const;
	void FindBlockedWays();
	void FindMissingWays();
	void FindClosedOpenings();
	void FindIslands();
	void FindTraps();
	std::vector<std::uint8_t> Spread(std::vector<std::uint8_t> Reached, bool bExplain);
	bool AddWayOut(const std::vector<std::int32_t>& Region, const std::vector<std::uint8_t>& Goal);
	std::int32_t FindDoor(const std::vector<std::int32_t>& Region, const std::vector<std::uint8_t>& Reached, Vec& Where) const;
	void AddIsland(const std::vector<std::int32_t>& Region, const std::vector<std::uint8_t>& Goal, std::int32_t Obstacle, const Vec& Where, bool bCanEnter);
	void AddSolidRoom(const std::vector<std::int32_t>& Region);
	void ListUnreached(const std::vector<std::vector<std::int32_t>>& Islands);
	void DropLeads(const std::vector<std::uint8_t>& Reached);
	bool Holds(const std::vector<std::int32_t>& Places, const std::vector<std::int32_t>& Region) const;
	bool OnLedge(std::int32_t Index);
	std::vector<std::int32_t> WayOut(const Body& Who, const std::vector<std::int32_t>& Region, const std::vector<std::uint8_t>& Goal) const;
	void FindSpawnsInView();
	void FindRooms();
	void MeasureTraffic();
	void FindChokePoints();
	void CompareAgent();
	void PlanRoutes();
	void Finish();

	template <class G, class P, class Q>
	std::vector<Crossing> FindCrossings(G IsGround, P Believes, Q Passes, bool bJumps, std::int32_t MaxCost, std::int32_t Slack);
	std::vector<std::vector<std::int32_t>> Regions(const std::vector<std::uint8_t>& Member) const;
	void FindBlockedPockets(const std::vector<std::uint8_t>& Handled);

	Lead& AddLead(Cause Why, const Vec& Position, const std::vector<std::int32_t>& Where);
	void AddCrossing(const Crossing& Way, Lead::Kind Is);
	void ExplainBlocked(Finding& Found, const std::vector<std::int32_t>& Path);
	void ExplainMissing(Finding& Found, const std::vector<std::int32_t>& Path);
	void ExplainClosed(Finding& Found, const std::vector<std::int32_t>& Path);
	void ExplainRise(Finding& Found, const std::vector<std::int32_t>& Path);
	const Opening* DoorAlong(const std::vector<std::int32_t>& Path) const;
	double NeededWidth(double CellSize) const;
	std::vector<Vec> LineOf(const std::vector<std::int32_t>& Path) const;
	Steps StepsAlong(const std::vector<std::int32_t>& Path, double Beyond) const;
	bool IsRise(const std::vector<std::int32_t>& Path) const;
	std::int32_t UnseenObject(const std::vector<Vec>& Line) const;
	std::int32_t MainObject(const std::vector<std::int32_t>& Path, bool& bHidden) const;
	std::string NameOf(std::int32_t Object) const;
	void CheckPlace(const Place& Where, std::int32_t Spawn, std::vector<std::int32_t>& Grounds);
	double AreaOf(const std::vector<std::int32_t>& Region) const;
	std::int32_t CenterOf(const std::vector<std::int32_t>& Region) const;
	Vec AlongTread(const Vec& OnFloor) const;
	template <class F> double WidthAcross(const Vec& Center, const Vec& Sideways, double Radius, F Holds) const;
	bool IsOnlyWay(std::size_t Which) const;

	const WorldProbe& World;
	const MapInput& Input;
	const Settings& Options;
	MapSamples Map;
	Survey Result;
	std::vector<Lead> Leads;

	/** Nav samples of every spawn and player start, -1 when it is not on the navmesh. */
	std::vector<std::int32_t> SpawnGround, StartGround;
	std::vector<std::int32_t> Home;
	/** Per sample: the piece of navmesh it is on, ignoring the direction of links, and the piece without nav links. */
	std::vector<std::int32_t> Piece, Patch;
	/** Per sample: whether it is a narrow ledge, or -1 if nobody asked yet. */
	std::vector<std::int8_t> Ledge;
	std::vector<std::uint8_t> bFromSpawn, bToHome;
	/** Per sample: on navmesh that somebody can get to or should be able to. */
	std::vector<std::uint8_t> bMatters;
	/** Per sample: the blocking lead whose crossing it is part of, or -1. */
	std::vector<std::int32_t> Blocker;
	std::vector<std::int32_t> RoomOf, DoorOf;
	/** Per sample: distance to the edge of the navmesh in cm. */
	std::vector<float> FreeRadius;
	std::vector<Room> Rooms;
	std::vector<Door> Doors;
	std::vector<Trip> Trips;
};
}
