#pragma once

#include "Core/HordeNavFields.h"

namespace reuse::hordenav
{
struct HordeConfig
{
	/** How far along its route an agent looks for the furthest point it can walk straight to. */
	float LookAhead = 800;
	/** Space agents like to leave between themselves and walls, and between each other. */
	float WallMargin = 8;
	float AgentGap = 5;
	/** How far to the side of the best line agents spread, where there is room. */
	float LaneSpread = 150;

	/** Within this distance and in plain view, agents take a place around their goal instead of following the field. */
	float EngageDistance = 700;
	/** Distance from the goal to the first ring of places, and between places. */
	float SurroundDistance = 110;
	float PlaceSpacing = 85;
	std::int32_t Rings = 3;

	/** An agent changes goal only for one closer by this much, and not again within the delay. */
	float SwitchAdvantage = 400;
	float SwitchDelay = 2;
	/** Extra distance a goal seems to be at when it has the average number of agents. Spreads the horde over goals. */
	float Sharing = 500;

	/** How much of the measured delay counts in route costs. 0 sends everyone the shortest way. */
	float Congestion = 1;
	/** Seconds of history in the measured delay. */
	float CongestionMemory = 2;

	/** One field to the nearest goal instead of one per goal. Cheaper; agents are not shared out. */
	bool bSharedField = false;
	/** A crossing nobody finished is given up after this many seconds. */
	float CrossingTimeout = 30;
};

struct AgentSetup
{
	/** The feet. */
	Vec3 Position;
	float Radius = 35;
	float MaxSpeed = 300;
	/** Which links it can use. Walk, Stairs and Bridge are always allowed. */
	LinkKinds Kinds = AllKinds;
};

enum class AgentState : std::uint8_t
{
	/** Nothing to do: held, no goals, or routes not computed yet. */
	Idle,
	Travelling,
	/** Close to its goal and moving to a place around it. */
	Engaging,
	/** In the first ring around its goal. */
	InReach,
	/** Between the two ends of a crossing. The caller moves it. */
	Crossing,
	/** No goal can be reached. */
	NoRoute
};

/** An agent has reached a crossing and is allowed through. Move it to To, then call FinishCrossing. */
struct CrossingStart
{
	Id Agent = 0, Crossing = 0;
	LinkKind Kind = LinkKind::Vault;
	Vec3 From, To;
};

/**
 * Steers any number of agents to moving goals.
 *
 * Each tick the caller reports where agents and goals are, calls Tick, and moves each agent with the
 * velocity it asks for. The velocity never points through a wall: moving by velocity times the time
 * step keeps every agent at least its radius from the walls it was clear of before.
 *
 * Agents closer to their goal have right of way. That is a total order, so in most crowds someone can
 * always move. Where nobody gets on, because the one in the way is cornered or several are wedged,
 * some step back, further each time, until somebody gets out. As a last resort they push.
 */
class Horde
{
public:
	explicit Horde(const HordeConfig& InConfig = {}) { Configure(InConfig); }
	void Configure(const HordeConfig& Wanted);

	/** With a graph in place already, the new one takes over once its routes are ready. */
	void SetGraph(std::unique_ptr<Graph> Map);
	const Graph* Map() const { return Now.Map.get(); }
	bool IsChangingGraph() const { return Next.Map != nullptr; }

	Id AddGoal(Vec3 Position);
	bool MoveGoal(Id Goal, Vec3 Position);
	/** A disabled goal attracts nobody. Appeal makes a goal seem that many centimetres closer. */
	bool SetGoal(Id Goal, bool bEnabled, float Appeal);
	bool RemoveGoal(Id Goal);
	/** How many agents are after it. */
	std::int32_t Pursuers(Id Goal) const;

	Id AddGate(const Gate& Shape);
	bool UpdateGate(Id Handle, bool bOpen, float Penalty = 0);
	bool RemoveGate(Id Handle);
	Id AddCrossing(const Crossing& Shape);
	bool UpdateCrossing(Id Handle, bool bOpen, float Penalty = 0);
	bool RemoveCrossing(Id Handle);
	/** Whether the graph has surface close to it on both sides. */
	bool IsGateConnected(Id Handle) const;
	bool IsCrossingConnected(Id Handle) const;

	Id AddAgent(const AgentSetup& Setup);
	bool MoveAgent(Id Agent, Vec3 Position, Vec2 Velocity);
	bool SetSpeed(Id Agent, float MaxSpeed);
	/** A held agent stands still and others go round it. */
	bool HoldAgent(Id Agent, bool bHold);
	/** The only goal it goes for, as long as that is enabled. Zero lets the agent choose for itself. Ignored with a shared field. */
	bool AssignGoal(Id Agent, Id Goal);
	bool FinishCrossing(Id Agent);
	bool RemoveAgent(Id Agent);

	/** Advances by Dt seconds, spending at most about Budget cells of work on routes. */
	void Tick(float Dt, std::int32_t Budget);

	AgentState State(Id Agent) const;
	Vec2 Velocity(Id Agent) const;
	Id GoalOf(Id Agent) const;
	/** Where the agent is heading for right now. */
	Vec3 Heading(Id Agent) const;
	/** Cost of the route left, in centimetres of undisturbed walking. */
	float Remaining(Id Agent) const;
	/** Crossings that began during the last tick. */
	std::span<const CrossingStart> Started() const { return Starts; }
	std::int32_t AgentCount() const { return Agents.Num(); }

private:
	struct Nav
	{
		std::unique_ptr<Graph> Map;
		std::unique_ptr<FieldSet> Fields;
		/** Field for each goal slot and profile, or NoIndex. A shared field has goal slot 0. */
		std::vector<std::int32_t> FieldOf;
		std::vector<std::int32_t> GoalCell;
	};
	struct Place
	{
		Vec2 Offset;
		std::int32_t Ring = 0;
		std::int32_t Owner = NoIndex;
		bool bUsable = false;
	};
	struct Goal
	{
		Vec3 Position;
		/** Position, moved inside the walkable surface. */
		Vec3 Anchor;
		float Appeal = 0;
		bool bEnabled = true;
		std::int32_t Assigned = 0;
		std::vector<Place> Places;
		Vec3 PlacesAt{1e30f, 0, 0};
		/** In a passage or a corner with no place next to it. Agents queue instead of taking places. */
		bool bTight = false;
	};
	struct GateItem
	{
		Gate Shape;
		bool bConnected = false;
	};
	struct CrossingItem
	{
		Crossing Shape;
		bool bConnected = false;
		std::int32_t Users = 0;
	};
	struct Agent
	{
		Vec3 Position, Inside;
		/** How it moves, how it is told to, and how it would if nobody were in the way. */
		Vec2 Moving, Wish, Want;
		float Radius = 35, MaxSpeed = 300;
		LinkKinds Kinds = AllKinds;
		AgentState State = AgentState::Idle;
		bool bHeld = false, bEngaged = false, bArriving = false;
		std::int32_t Profile = 0, Cell = NoIndex, Goal = NoIndex, Place = NoIndex;
		Id Assigned = 0;
		double NextChoice = 0, NextLook = 0, LastSwitch = -1e9;
		/** Which side of the best line it prefers, -1 to 1. */
		float Lane = 0;
		Vec3 Aim;
		float Remaining = 0;
		/** Agents with a lower rank have right of way. */
		float Rank = 0;
		/** Share of its speed at which it has come closer to where it is heading lately, and seconds without. */
		float Progress = 1, Waiting = 0;
		/** It steps back to make room until BackUntil. Back is how many seconds that took last time. */
		float Back = 0.3f;
		bool bQueues = false;
		double BackUntil = 0;
		/** Distance to the nearest wall. */
		float Room = 0;
		/** The special link its route takes next. */
		std::int32_t Special = NoIndex;
		/** While crossing: where to, how, until when, and which crossing it counts against. */
		Vec3 Landing;
		LinkKind Kind = LinkKind::Walk;
		double GiveUp = 0;
		Id Using = 0;
	};
	/** What an agent needs to know about another, packed for speed and sorted by place. */
	struct Body
	{
		Vec3 P;
		Vec2 V, Want;
		float Radius, Rank, Room;
		std::int32_t Index;
		/** It moves, is where it wants to be, or waits for someone of whom that is true. Behind it is a queue, not a jam. */
		bool bGetsOn;
	};
	/** The velocity along Normal must not exceed Most. */
	struct Limit
	{
		Vec2 Normal;
		float Most;
	};

	void Prepare(Nav& N);
	void SyncFields(Nav& N);
	void PlaceGoals(Nav& N);
	std::int32_t FindProfile(const Agent& A);
	std::int32_t FieldFor(const Nav& N, std::int32_t GoalSlot, std::int32_t Profile) const;
	void SwitchGraph();
	void MeasureCongestion(float Dt);
	void LocateAgent(Agent& A);
	void ChooseGoal(std::int32_t Index);
	void SetAgentGoal(Agent& A, std::int32_t GoalSlot);
	void Look(std::int32_t Index);
	void LookAlongRoute(Agent& A, std::int32_t Field);
	void TryCrossing(std::int32_t Index);
	void EndCrossing(Agent& A);
	void ArrangePlaces(std::int32_t GoalSlot);
	void SortBodies(float Dt);
	Vec2 PlaceTarget(const Agent& A) const;
	Vec2 Steer(std::int32_t Index, float Dt);
	bool Sees(const Agent& A, Vec3 To, float ToRoom) const;

	HordeConfig Config;
	Nav Now, Next;
	Pool<Goal> Goals;
	Pool<Agent> Agents;
	Pool<GateItem> Gates;
	Pool<CrossingItem> Crossings;
	std::vector<FieldSpec> Profiles;
	std::vector<std::int32_t> ProfileUsers;
	std::vector<CrossingStart> Starts;

	double Time = 0, NextPace = 0, NextPlaces = 0;
	std::uint32_t Order = 0;

	struct ZoneSample
	{
		float Progress = 0, Seconds = 0, Pace = 1;
	};
	std::vector<ZoneSample> ZoneSamples;
	std::vector<std::int32_t> BusyZones;

	BucketGrid BodyGrid;
	std::vector<std::int32_t> BodyStart;
	std::vector<Body> Bodies;
	std::vector<Limit> WallLimits, BodyLimits;
	std::vector<std::int32_t> Chain;
	std::vector<std::pair<float, std::int32_t>> Queue;
};
}
