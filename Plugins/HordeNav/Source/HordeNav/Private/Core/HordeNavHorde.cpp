#include "Core/HordeNavHorde.h"

namespace reuse::hordenav
{
namespace
{
constexpr float Huge = 1e30f;
constexpr double SampleEvery = 0.5;
constexpr double PlacesEvery = 0.15;
constexpr double LeadEvery = 0.25;
/** Agents that come closer to where they are heading at less than this share of their speed do not get on. */
constexpr float Stuck = 0.1f;
/** Agents told to approach it slower than this share of their speed are waiting. */
constexpr float Waits = 0.2f;
/** Seconds. Agents that wedge each other step back for twice as long each time, up to this. */
constexpr float LongestBack = 5;
/** Agents further than this from walkable surface are not steered. */
constexpr float LostDistance = 300;
/** Goals may be further off: on furniture, in the air, on a ledge. */
constexpr float GoalDistance = 400, GoalDrop = 260;
/** Cost of ending beside a goal instead of at it. More than any route, so it only counts where there is none. */
constexpr std::uint32_t LastResort = std::uint32_t(1e6f * CostPerCm);
/** And of each centimetre that is left to the goal then. */
constexpr float BesideCost = 20 * CostPerCm;
/** Agents up to this much wider than the navigation mesh was made for use all of it, because it keeps further from walls than it has to. */
constexpr float SpareWidth = 10;
/** Seconds a goal may be too high, as in a jump, and still count as in reach. */
constexpr double JumpTime = 2;
constexpr float BodyHeight = 150;
/** An agent may be this much further from its goal than the first ring of places and still be in reach. */
constexpr float ReachSlack = 25;

struct Turn
{
	float Cos, Sin;
};

/** Straight ahead first, then ever further to either side. */
const std::array<Turn, 11>& Turns()
{
	static const std::array<Turn, 11> All = []
	{
		std::array<Turn, 11> Result;
		for (int I = 0; I < 11; ++I)
		{
			const float Angle = float((I + 1) / 2) * 0.35f * (I % 2 ? 1.f : -1.f);
			Result[I] = {std::cos(Angle), std::sin(Angle)};
		}
		return Result;
	}();
	return All;
}

/** A number from 0 to 1 for an agent, another one each second. */
float Chance(std::int32_t Index, float Seconds)
{
	const std::uint32_t Mixed = (std::uint32_t(Seconds) + 1) * 2654435769u ^ std::uint32_t(Index) * 2246822519u;
	return float((Mixed ^ Mixed >> 15) * 2654435769u >> 16) / 65536;
}

Vec2 Rotate(Vec2 V, Turn By) { return {V.X * By.Cos - V.Y * By.Sin, V.X * By.Sin + V.Y * By.Cos}; }
float FlatDistance(Vec3 A, Vec3 B) { return (B.Flat() - A.Flat()).Length(); }
}

void Horde::Configure(const HordeConfig& Wanted)
{
	const HordeConfig Default;
	const auto Sane = [](float V, float Low, float High, float Otherwise) { return std::isfinite(V) ? std::clamp(V, Low, High) : Otherwise; };
	Config.LookAhead = Sane(Wanted.LookAhead, 100, 3000, Default.LookAhead);
	Config.WallMargin = Sane(Wanted.WallMargin, 0, 100, Default.WallMargin);
	Config.AgentGap = Sane(Wanted.AgentGap, 0, 100, Default.AgentGap);
	Config.LaneSpread = Sane(Wanted.LaneSpread, 0, 1000, Default.LaneSpread);
	Config.EngageDistance = Sane(Wanted.EngageDistance, 0, 5000, Default.EngageDistance);
	Config.SurroundDistance = Sane(Wanted.SurroundDistance, 20, 2000, Default.SurroundDistance);
	Config.PlaceSpacing = Sane(Wanted.PlaceSpacing, 20, 1000, Default.PlaceSpacing);
	Config.Rings = std::clamp(Wanted.Rings, 1, 8);
	Config.SwitchAdvantage = Sane(Wanted.SwitchAdvantage, 0, 1e5f, Default.SwitchAdvantage);
	Config.SwitchDelay = Sane(Wanted.SwitchDelay, 0, 1000, Default.SwitchDelay);
	Config.Sharing = Sane(Wanted.Sharing, 0, 1e5f, Default.Sharing);
	Config.Congestion = Sane(Wanted.Congestion, 0, 10, Default.Congestion);
	Config.CongestionMemory = Sane(Wanted.CongestionMemory, 0.1f, 60, Default.CongestionMemory);
	Config.bSharedField = Wanted.bSharedField;
	Config.ReachHeight = Sane(Wanted.ReachHeight, 0, 1e5f, Default.ReachHeight);
	Config.CrossingTimeout = Sane(Wanted.CrossingTimeout, 0.1f, 1e6f, Default.CrossingTimeout);
	for (std::int32_t I = 0; I < Goals.SlotCount(); ++I)
	{
		Goals[I].Places.clear();
	}
	for (std::int32_t I = 0; I < Agents.SlotCount(); ++I)
	{
		Agents[I].Place = NoIndex;
	}
}

// ---------------------------------------------------------------- graph, gates and crossings

void Horde::SetGraph(std::unique_ptr<Graph> Map)
{
	Nav& Target = Now.Map && Map ? Next : Now;
	Next = {};
	Target = {};
	Target.Map = std::move(Map);
	if (Target.Map)
	{
		Prepare(Target);
	}
	if (&Target == &Now)
	{
		SwitchGraph();
	}
}

void Horde::Prepare(Nav& N)
{
	N.Fields = std::make_unique<FieldSet>(*N.Map);
	for (std::int32_t I = 0; I < Gates.SlotCount(); ++I)
	{
		if (Gates.InUse(I))
		{
			Gates[I].bConnected = N.Map->AttachGate(I, Gates[I].Shape);
		}
	}
	for (std::int32_t I = 0; I < Crossings.SlotCount(); ++I)
	{
		if (Crossings.InUse(I))
		{
			Crossings[I].bConnected = N.Map->AttachCrossing(I, Crossings[I].Shape);
		}
	}
}

/** Everything that refers to cells or links of the old graph starts again. */
void Horde::SwitchGraph()
{
	ZoneSamples.assign(Now.Map ? Now.Map->ZoneCount() : 0, {});
	BusyZones.clear();
	Profiles.clear();
	ProfileUsers.clear();
	for (std::int32_t I = 0; I < Goals.SlotCount(); ++I)
	{
		Goals[I].PlacesAt.X = Huge;
	}
	for (std::int32_t I = 0; I < Agents.SlotCount(); ++I)
	{
		Agent& A = Agents[I];
		A.Cell = NoIndex;
		A.Special = A.Bridge = NoIndex;
		A.NextLook = A.NextChoice = 0;
		A.bEngaged = A.bAtEnd = false;
		if (Agents.InUse(I))
		{
			A.Profile = FindProfile(A);
			++ProfileUsers[A.Profile];
		}
	}
	if (Now.Map)
	{
		Vec2 Low{Huge, Huge}, High{-Huge, -Huge};
		for (std::int32_t I = 0; I < Now.Map->CellCount(); ++I)
		{
			const Vec3 P = Now.Map->Position(I);
			Low = {std::min(Low.X, P.X), std::min(Low.Y, P.Y)};
			High = {std::max(High.X, P.X), std::max(High.Y, P.Y)};
		}
		BodyGrid.Init(Low, High, 120);
	}
}

/** Agents of nearly the same size share fields. Those the navigation mesh was made for all share one. */
std::int32_t Horde::FindProfile(const Agent& A)
{
	const float Inset = Now.Map ? Now.Map->Config().Inset : 0;
	constexpr float Step = 5;
	const FieldSpec Spec{A.Radius <= Inset + SpareWidth ? 0 : Inset + std::ceil((A.Radius - Inset) / Step) * Step, std::ceil(A.Radius / Step) * Step,
		LinkKinds(A.Kinds | KindBit(LinkKind::Walk) | KindBit(LinkKind::Stairs) | KindBit(LinkKind::Bridge))};
	for (std::size_t I = 0; I < Profiles.size(); ++I)
	{
		if (Profiles[I] == Spec)
		{
			return std::int32_t(I);
		}
	}
	Profiles.push_back(Spec);
	ProfileUsers.push_back(0);
	return std::int32_t(Profiles.size()) - 1;
}

std::int32_t Horde::FieldFor(const Nav& N, std::int32_t GoalSlot, std::int32_t Profile) const
{
	const std::size_t At = std::size_t(Profile) * std::size_t(Goals.SlotCount() + 1) + std::size_t(Config.bSharedField ? 0 : GoalSlot + 1);
	return At < N.FieldOf.size() ? N.FieldOf[At] : NoIndex;
}

void Horde::PlaceGoals(Nav& N)
{
	N.Spots.resize(Goals.SlotCount());
	for (std::int32_t I = 0; I < Goals.SlotCount(); ++I)
	{
		if (!Goals.InUse(I))
		{
			continue;
		}
		Spot& S = N.Spots[I];
		const Vec3 P = Goals[I].Position;
		std::int32_t Cell = N.Map->Locate(P, GoalDistance, GoalDrop);
		if (Cell == NoIndex && S.Cell == NoIndex && Time >= S.Retry)
		{
			S.Retry = Time + 0.5;
			Cell = N.Map->Locate(P, 3000, 2000);
		}
		// Someone who leaves the surface stays where they were last.
		S.Cell = Cell == NoIndex ? S.Cell : Cell;
		const bool bMoved = S.Cell != S.Lead || !(FlatDistance(P, S.At) < 50);
		if (S.Cell != NoIndex && bMoved && (Time >= S.NextLead || !(FlatDistance(P, S.At) < 200)))
		{
			S.Lead = S.Cell;
			S.At = P;
			S.NextLead = Time + LeadEvery;
			N.Map->LocateOnOtherIslands(P, S.Cell, 500, 300, 600, S.Beside);
		}
	}
}

/** Keeps exactly the fields that some agent can follow to an enabled goal. */
void Horde::SyncFields(Nav& N)
{
	const std::size_t Stride = std::size_t(Goals.SlotCount()) + 1;
	if (N.FieldOf.size() != Stride * Profiles.size())
	{
		// Rare: a new kind of agent, or more goals than ever before.
		for (const std::int32_t Field : N.FieldOf)
		{
			if (Field != NoIndex)
			{
				N.Fields->Remove(Field);
			}
		}
		N.FieldOf.assign(Stride * Profiles.size(), NoIndex);
	}
	const auto AddGoals = [&](std::int32_t Slot)
	{
		const Spot& S = N.Spots[Slot];
		FieldGoals.push_back({S.Lead});
		for (const std::int32_t Beside : S.Beside)
		{
			if (Beside != NoIndex)
			{
				const Vec3 P = N.Map->Position(Beside);
				FieldGoals.push_back({Beside, LastResort + std::uint32_t((FlatDistance(P, S.At) + std::fabs(P.Z - S.At.Z)) * BesideCost)});
			}
		}
	};
	const auto IsWanted = [&](std::int32_t Slot) { return Goals.InUse(Slot) && Goals[Slot].bEnabled && N.Spots[Slot].Lead != NoIndex; };
	FieldGoals.clear();
	for (std::int32_t I = 0; Config.bSharedField && I < Goals.SlotCount(); ++I)
	{
		if (IsWanted(I))
		{
			AddGoals(I);
		}
	}
	for (std::size_t Profile = 0; Profile < Profiles.size(); ++Profile)
	{
		for (std::size_t Slot = 0; Slot < Stride; ++Slot)
		{
			const std::int32_t GoalSlot = std::int32_t(Slot) - 1;
			const bool bShared = Slot == 0;
			const bool bWanted = ProfileUsers[Profile] > 0 && bShared == Config.bSharedField
				&& (bShared ? !FieldGoals.empty() : IsWanted(GoalSlot));
			std::int32_t& Field = N.FieldOf[Profile * Stride + Slot];
			if (bWanted && Field == NoIndex)
			{
				Field = N.Fields->Add(Profiles[Profile]);
			}
			else if (!bWanted && Field != NoIndex)
			{
				N.Fields->Remove(Field);
				Field = NoIndex;
			}
			if (bWanted)
			{
				if (!bShared)
				{
					FieldGoals.clear();
					AddGoals(GoalSlot);
				}
				N.Fields->SetGoals(Field, FieldGoals);
			}
		}
	}
}

Id Horde::AddGate(const Gate& Shape)
{
	const Id Handle = Gates.Add({Shape});
	if (Handle)
	{
		const std::int32_t Slot = Gates.SlotOf(Handle);
		for (Nav* N : {&Now, &Next})
		{
			Gates[Slot].bConnected = N->Map ? N->Map->AttachGate(Slot, Shape) : Gates[Slot].bConnected;
		}
	}
	return Handle;
}

bool Horde::UpdateGate(Id Handle, bool bOpen, float Penalty)
{
	GateItem* Item = Gates.Find(Handle);
	if (Item)
	{
		Item->Shape.Open = bOpen;
		Item->Shape.Penalty = Penalty;
		for (Nav* N : {&Now, &Next})
		{
			if (N->Map)
			{
				N->Map->UpdateGate(Gates.SlotOf(Handle), bOpen, Penalty);
			}
		}
	}
	return Item != nullptr;
}

bool Horde::RemoveGate(Id Handle)
{
	const std::int32_t Slot = Gates.SlotOf(Handle);
	for (Nav* N : {&Now, &Next})
	{
		if (N->Map)
		{
			N->Map->DetachGate(Slot);
		}
	}
	return Gates.Remove(Handle);
}

bool Horde::IsGateConnected(Id Handle) const
{
	const GateItem* Item = Gates.Find(Handle);
	return Item && Item->bConnected;
}

Id Horde::AddCrossing(const Crossing& Shape)
{
	const Id Handle = Crossings.Add({Shape});
	if (Handle)
	{
		const std::int32_t Slot = Crossings.SlotOf(Handle);
		for (Nav* N : {&Now, &Next})
		{
			Crossings[Slot].bConnected = N->Map ? N->Map->AttachCrossing(Slot, Shape) : Crossings[Slot].bConnected;
		}
	}
	return Handle;
}

bool Horde::UpdateCrossing(Id Handle, bool bOpen, float Penalty)
{
	CrossingItem* Item = Crossings.Find(Handle);
	if (Item)
	{
		Item->Shape.Open = bOpen;
		Item->Shape.Penalty = Penalty;
		for (Nav* N : {&Now, &Next})
		{
			if (N->Map)
			{
				N->Map->UpdateCrossing(Crossings.SlotOf(Handle), bOpen, Penalty);
			}
		}
	}
	return Item != nullptr;
}

bool Horde::RemoveCrossing(Id Handle)
{
	const std::int32_t Slot = Crossings.SlotOf(Handle);
	for (Nav* N : {&Now, &Next})
	{
		if (N->Map)
		{
			N->Map->DetachCrossing(Slot);
		}
	}
	return Crossings.Remove(Handle);
}

bool Horde::IsCrossingConnected(Id Handle) const
{
	const CrossingItem* Item = Crossings.Find(Handle);
	return Item && Item->bConnected;
}

// ---------------------------------------------------------------- goals and agents

Id Horde::AddGoal(Vec3 Position, float Radius)
{
	Goal G;
	G.Position = G.Anchor = G.Centre = Position;
	G.Radius = std::isfinite(Radius) ? std::clamp(Radius, 0.f, 1000.f) : 0;
	return Position.IsFinite() ? Goals.Add(std::move(G)) : 0;
}

bool Horde::MoveGoal(Id Handle, Vec3 Position)
{
	Goal* G = Goals.Find(Handle);
	if (!G || !Position.IsFinite())
	{
		return false;
	}
	G->Position = Position;
	return true;
}

bool Horde::SetGoal(Id Handle, bool bEnabled, float Appeal)
{
	Goal* G = Goals.Find(Handle);
	if (G)
	{
		G->bEnabled = bEnabled;
		G->Appeal = std::isfinite(Appeal) ? std::clamp(Appeal, -1e6f, 1e6f) : 0;
	}
	return G != nullptr;
}

bool Horde::SetSolid(Id Handle, bool bSolid)
{
	Goal* G = Goals.Find(Handle);
	if (G)
	{
		G->bSolid = bSolid;
	}
	return G != nullptr;
}

bool Horde::RemoveGoal(Id Handle)
{
	const std::int32_t Slot = Goals.SlotOf(Handle);
	if (Slot == NoIndex)
	{
		return false;
	}
	for (std::int32_t I = 0; I < Agents.SlotCount(); ++I)
	{
		if (Agents[I].Goal == Slot)
		{
			SetAgentGoal(Agents[I], NoIndex);
		}
	}
	for (Nav* N : {&Now, &Next})
	{
		if (Slot < std::int32_t(N->Spots.size()))
		{
			N->Spots[Slot] = {}; // The next goal in this slot has nothing to do with where this one was.
		}
	}
	return Goals.Remove(Handle);
}

std::int32_t Horde::Pursuers(Id Handle) const
{
	const Goal* G = Goals.Find(Handle);
	return G ? G->Assigned : 0;
}

float Horde::SafeFor(Id Handle) const
{
	const Goal* G = Goals.Find(Handle);
	return G ? G->Safe : 0;
}

Id Horde::AddAgent(const AgentSetup& Setup)
{
	if (!Setup.Position.IsFinite() || !(Setup.Radius > 0) || !(Setup.Radius < 2000) || !std::isfinite(Setup.MaxSpeed))
	{
		return 0;
	}
	Agent A;
	A.Position = A.Inside = Setup.Position;
	A.Radius = Setup.Radius;
	A.MaxSpeed = std::clamp(Setup.MaxSpeed, 0.f, 1e4f);
	A.Kinds = Setup.Kinds;
	// Consecutive agents land far apart, and any run of them is spread evenly.
	const float Golden = float(++Order) * 0.618034f;
	A.Lane = 2 * (Golden - std::floor(Golden)) - 1;
	A.Profile = FindProfile(A);
	const Id Handle = Agents.Add(A);
	ProfileUsers[A.Profile] += Handle != 0;
	return Handle;
}

bool Horde::MoveAgent(Id Handle, Vec3 Position, Vec2 Moving)
{
	Agent* A = Agents.Find(Handle);
	if (!A || !Position.IsFinite())
	{
		return false;
	}
	A->Position = Position;
	A->Moving = std::isfinite(Moving.X) && std::isfinite(Moving.Y) ? Moving : Vec2{};
	return true;
}

bool Horde::SetSpeed(Id Handle, float MaxSpeed, float Interval)
{
	Agent* A = Agents.Find(Handle);
	if (!A || !std::isfinite(MaxSpeed))
	{
		return false;
	}
	A->MaxSpeed = std::clamp(MaxSpeed, 0.f, 1e4f);
	A->Interval = std::isfinite(Interval) ? std::clamp(Interval, 0.f, 0.5f) : 0;
	return true;
}

bool Horde::HoldAgent(Id Handle, bool bHold)
{
	Agent* A = Agents.Find(Handle);
	if (A)
	{
		A->bHeld = bHold;
	}
	return A != nullptr;
}

bool Horde::LendAgent(Id Handle, bool bLend)
{
	Agent* A = Agents.Find(Handle);
	if (A)
	{
		A->bLent = bLend;
	}
	return A != nullptr;
}

bool Horde::AssignGoal(Id Handle, Id GoalHandle)
{
	Agent* A = Agents.Find(Handle);
	if (!A || (GoalHandle && !Goals.Find(GoalHandle)))
	{
		return false;
	}
	A->Assigned = GoalHandle;
	A->NextChoice = 0;
	return true;
}

bool Horde::FinishCrossing(Id Handle)
{
	Agent* A = Agents.Find(Handle);
	if (!A || A->State != AgentState::Crossing)
	{
		return false;
	}
	EndCrossing(*A);
	return true;
}

Vec3 Horde::Landing(Id Handle) const
{
	const Agent* A = Agents.Find(Handle);
	return !A ? Vec3{} : A->State == AgentState::Crossing ? A->Landing : A->Position;
}

bool Horde::Overlaps(Id Handle) const
{
	const Agent* A = Agents.Find(Handle);
	if (!A)
	{
		return false;
	}
	const auto Touches = [&](Vec3 P, float Radius)
	{
		return FlatDistance(P, A->Position) < Radius + A->Radius && std::fabs(P.Z - A->Position.Z) < BodyHeight;
	};
	for (std::int32_t I = 0; I < Goals.SlotCount(); ++I)
	{
		if (Goals.InUse(I) && Goals[I].bSolid && Touches(Goals[I].Position, Goals[I].Radius))
		{
			return true;
		}
	}
	for (std::int32_t I = 0; I < Agents.SlotCount(); ++I)
	{
		if (Agents.InUse(I) && &Agents[I] != A && Agents[I].State != AgentState::Crossing && Touches(Agents[I].Position, Agents[I].Radius))
		{
			return true;
		}
	}
	return false;
}

bool Horde::IsLost(Id Handle) const
{
	const Agent* A = Agents.Find(Handle);
	return A && Now.Map && Time > 0 && A->Cell == NoIndex && A->State == AgentState::NoRoute;
}

bool Horde::RemoveAgent(Id Handle)
{
	Agent* A = Agents.Find(Handle);
	if (!A)
	{
		return false;
	}
	if (A->State == AgentState::Crossing)
	{
		EndCrossing(*A);
	}
	SetAgentGoal(*A, NoIndex);
	--ProfileUsers[A->Profile];
	return Agents.Remove(Handle);
}

void Horde::SetAgentGoal(Agent& A, std::int32_t GoalSlot)
{
	if (A.Goal == GoalSlot)
	{
		return;
	}
	if (A.Goal != NoIndex)
	{
		--Goals[A.Goal].Assigned;
	}
	if (GoalSlot != NoIndex)
	{
		++Goals[GoalSlot].Assigned;
	}
	A.Goal = GoalSlot;
	A.Place = NoIndex;
	A.bEngaged = A.bAtEnd = false;
	A.NextLook = 0;
	A.LastSwitch = Time;
}

AgentState Horde::State(Id Handle) const
{
	const Agent* A = Agents.Find(Handle);
	return A ? A->State : AgentState::Idle;
}

Vec2 Horde::Velocity(Id Handle) const
{
	const Agent* A = Agents.Find(Handle);
	return A ? A->Wish : Vec2{};
}

bool Horde::WantedMove(Id Handle, Vec2& OutVelocity, Vec3& OutNext, float& OutRemaining) const
{
	const Agent* A = Agents.Find(Handle);
	OutRemaining = !A || (A->State == AgentState::NoRoute && !A->bHeld) ? -1 : A->Remaining;
	if (!A || A->bHeld || (A->State != AgentState::Travelling && A->State != AgentState::Engaging))
	{
		return false;
	}
	const Vec2 Ahead = (A->Aim.Flat() - A->Position.Flat()).Unit() * A->MaxSpeed;
	const bool bWaits = Time < A->BackUntil || A->Wish.Dot(Ahead) <= Waits * A->MaxSpeed * A->MaxSpeed;
	if (bWaits && !A->bLent)
	{
		return false;
	}
	// Whoever moves it now decides about waiting, and only needs to know where to.
	OutVelocity = bWaits ? Ahead : A->Wish;
	OutNext = A->Aim;
	return true;
}

Id Horde::GoalOf(Id Handle) const
{
	const Agent* A = Agents.Find(Handle);
	return A && A->Goal != NoIndex ? Goals.IdOf(A->Goal) : 0;
}

Vec3 Horde::Heading(Id Handle) const
{
	const Agent* A = Agents.Find(Handle);
	return A ? A->Aim : Vec3{};
}

float Horde::Remaining(Id Handle) const
{
	const Agent* A = Agents.Find(Handle);
	return A ? A->Remaining : 0;
}

// ---------------------------------------------------------------- each tick

void Horde::Tick(float Dt, std::int32_t Budget)
{
	Starts.clear();
	if (!Now.Map || !(Dt > 0) || !std::isfinite(Dt))
	{
		return;
	}
	Dt = std::min(Dt, 0.5f);
	Time += Dt;

	MeasureCongestion(Dt);
	PlaceGoals(Now);
	SyncFields(Now);
	std::int32_t Spent = 0;
	if (Next.Map)
	{
		// The graph in use is out of date, so the new one comes first. Its fields can only be prepared here, after its goals.
		PlaceGoals(Next);
		SyncFields(Next);
		Spent = Next.Fields->Update(Budget - Budget / 4);
		if (Next.Fields->IsCurrent())
		{
			std::swap(Now, Next);
			Next = {};
			SwitchGraph();
			SyncFields(Now);
		}
	}
	Now.Fields->Update(Budget - Spent);

	for (std::int32_t I = 0; I < Goals.SlotCount(); ++I)
	{
		if (Goals.InUse(I) && Now.Spots[I].Cell != NoIndex)
		{
			Goal& G = Goals[I];
			const float Ground = Now.Map->Position(Now.Spots[I].Cell).Z;
			const bool bOnGround = std::fabs(G.Position.Z - Ground) < Now.Map->Config().MaxStep;
			G.Anchor = Now.Map->PullInside({G.Position.X, G.Position.Y, bOnGround ? G.Position.Z : Ground}, Now.Spots[I].Cell);
			G.Centre = FlatDistance(G.Anchor, G.Position) < FirstRing(G) + 50 ? Vec3{G.Position.X, G.Position.Y, G.Anchor.Z} : G.Anchor;
			G.LowUntil = std::fabs(G.Position.Z - Ground) <= Config.ReachHeight ? Time + JumpTime : G.LowUntil;
			G.GroundUntil = bOnGround ? Time + JumpTime : G.GroundUntil;
		}
	}
	for (std::int32_t I = 0; I < Agents.SlotCount(); ++I)
	{
		if (Agents.InUse(I))
		{
			Agent& A = Agents[I];
			if (A.Bridge != NoIndex)
			{
				A.Inside = A.Position;
				continue;
			}
			LocateAgent(A);
			if (A.State != AgentState::Crossing && A.Cell != NoIndex)
			{
				if (Time >= A.NextChoice)
				{
					ChooseGoal(I);
				}
				// Where it is too tight to see far, it is there long before it would look again.
				if (Time >= A.NextLook || (A.State == AgentState::Travelling && !A.bArriving
					&& FlatDistance(A.Position, A.Aim) < 2 * A.MaxSpeed * std::max(Dt, A.Interval)))
				{
					Look(I);
				}
			}
		}
	}
	if (Time >= NextPlaces)
	{
		NextPlaces = Time + PlacesEvery;
		for (std::int32_t I = 0; I < Goals.SlotCount(); ++I)
		{
			if (Goals.InUse(I) && Goals[I].bEnabled && Now.Spots[I].Cell != NoIndex)
			{
				ArrangePlaces(I);
			}
		}
	}
	SortBodies(Dt);
	for (std::int32_t I = 0; I < Agents.SlotCount(); ++I)
	{
		if (Agents.InUse(I))
		{
			Agent& A = Agents[I];
			A.Wish = Steer(I, Dt);
			TryCrossing(I);
			if (A.Goal != NoIndex)
			{
				Goals[A.Goal].Reaching += A.State == AgentState::InReach;
				Goals[A.Goal].StandingBy += A.State == AgentState::OutOfReach;
			}
		}
	}
	for (std::int32_t I = 0; I < Goals.SlotCount(); ++I)
	{
		Goal& G = Goals[I];
		G.Safe = G.Reaching == 0 && G.StandingBy > 0 ? G.Safe + Dt : 0;
		G.Reaching = G.StandingBy = 0;
	}
}

/**
 * Slow going where agents queue becomes extra route cost, spread over the ground the queue covers. So
 * the cost of joining a queue is about the time it takes, those at its tail are the first to find
 * another way shorter, and those at its head stay.
 */
void Horde::MeasureCongestion(float Dt)
{
	const Graph& Map = *Now.Map;
	for (std::int32_t I = 0; I < Agents.SlotCount(); ++I)
	{
		const Agent& A = Agents[I];
		if (!Agents.InUse(I) || A.State != AgentState::Travelling || A.bHeld || A.bLent || A.Cell == NoIndex || A.MaxSpeed < 1)
		{
			continue;
		}
		ZoneSample& Zone = ZoneSamples[Map.Zone(A.Cell)];
		if (Zone.Seconds == 0 && Zone.Pace == 1)
		{
			BusyZones.push_back(Map.Zone(A.Cell));
		}
		Zone.Progress += Dt * A.Moving.Dot((A.Aim.Flat() - A.Position.Flat()).Unit()) / A.MaxSpeed;
		Zone.Seconds += Dt;
	}
	if (Time < NextPace)
	{
		return;
	}
	NextPace = Time + SampleEvery;
	constexpr float Slowest = 60, Normal = 0.85f;
	const float Blend = 1 - std::exp(-float(SampleEvery) / Config.CongestionMemory);
	std::size_t Kept = 0;
	for (const std::int32_t Index : BusyZones)
	{
		ZoneSample& Zone = ZoneSamples[Index];
		const float Speed = Zone.Seconds > 0 ? Zone.Progress / Zone.Seconds : 1;
		// One hesitant agent is not a queue.
		const float Trust = std::min(1.f, Zone.Seconds / float(SampleEvery) / 2);
		const float Slowness = std::clamp(Normal / std::max(Speed, 1 / Slowest), 1.f, Slowest) - 1;
		Zone.Pace += (1 + Slowness * Trust * Config.Congestion - Zone.Pace) * Blend;
		Zone.Progress = Zone.Seconds = 0;
		if (Zone.Pace < 1.05f)
		{
			Zone.Pace = 1;
		}
		const float Used = Now.Map->Pace(Index);
		if (std::fabs(Zone.Pace - Used) > 0.1f * Used || (Zone.Pace == 1 && Used != 1))
		{
			Now.Map->SetPace(Index, Zone.Pace);
		}
		if (Zone.Pace != 1)
		{
			BusyZones[Kept++] = Index;
		}
	}
	BusyZones.resize(Kept);
}

void Horde::LocateAgent(Agent& A)
{
	const Graph& Map = *Now.Map;
	const std::int32_t Before = A.Cell;
	if (A.Cell != NoIndex)
	{
		const Vec3 At = Map.Position(A.Cell);
		if (FlatDistance(At, A.Position) > 0.3f * Map.Config().CellSize || std::fabs(At.Z - A.Position.Z) > Map.Config().MaxStep
			|| Map.Blocked(A.Position, At))
		{
			A.Cell = NoIndex;
		}
	}
	if (A.Cell == NoIndex)
	{
		A.Cell = Map.Locate(A.Position, LostDistance);
	}
	if (A.Cell == NoIndex)
	{
		A.Cell = A.State == AgentState::Crossing ? Before : NoIndex;
		A.State = A.State == AgentState::Crossing ? A.State : AgentState::NoRoute;
		A.Inside = A.Position;
		return;
	}
	A.Inside = Map.PullInside(A.Position, A.Cell);
	if (A.Cell != Before)
	{
		A.NextLook = 0;
	}
}

/** Takes the goal that is cheapest to reach, counting pursuers it already has, unless the present one is nearly as good. */
void Horde::ChooseGoal(std::int32_t Index)
{
	Agent& A = Agents[Index];
	A.NextChoice = Time + 0.4 + 0.2 * std::fabs(A.Lane);
	const Goal* Only = Goals.Find(A.Assigned);
	const std::int32_t Forced = Only && Only->bEnabled ? Goals.SlotOf(A.Assigned) : NoIndex;
	std::int32_t Best = NoIndex;
	if (Config.bSharedField)
	{
		// Whichever goal the route ends at.
		const std::int32_t Field = FieldFor(Now, NoIndex, A.Profile);
		std::int32_t Cell = A.Cell;
		for (std::int32_t L = NoIndex; Field != NoIndex && (L = Now.Fields->NextLink(Field, Cell)) != NoIndex;)
		{
			Cell = Now.Map->GetLink(L).To;
		}
		for (std::int32_t I = 0; I < Goals.SlotCount(); ++I)
		{
			const auto EndsAt = [&](const Spot& S) { return S.Lead == Cell || std::find(S.Beside.begin(), S.Beside.end(), Cell) != S.Beside.end(); };
			if (Field != NoIndex && Goals.InUse(I) && Goals[I].bEnabled && EndsAt(Now.Spots[I]) && Now.Fields->Cost(Field, A.Cell) != Unreachable)
			{
				Best = I;
				break;
			}
		}
		SetAgentGoal(A, Best);
		return;
	}
	float BestScore = Huge, Present = Huge;
	std::int32_t Enabled = 0, Total = 0;
	for (std::int32_t I = 0; I < Goals.SlotCount(); ++I)
	{
		Enabled += Goals.InUse(I) && Goals[I].bEnabled;
		Total += Goals[I].Assigned;
	}
	const float Average = std::max(1.f, float(Total) / float(std::max(Enabled, 1)));
	for (std::int32_t I = 0; I < Goals.SlotCount(); ++I)
	{
		const std::int32_t Field = Goals.InUse(I) && Goals[I].bEnabled ? FieldFor(Now, I, A.Profile) : NoIndex;
		if (Field == NoIndex || (Forced != NoIndex && I != Forced))
		{
			continue;
		}
		if (A.Goal == NoIndex && !Now.Fields->IsReady(Field))
		{
			A.NextChoice = Time; // Or everyone would run to whichever goal is worked out first.
			return;
		}
		std::uint32_t Cost = Now.Fields->Cost(Field, A.Cell);
		if (Cost == Unreachable)
		{
			// A wide agent pushed against a wall stands where its route would not go. Its neighbours will do.
			Now.Map->VisitFrom(A.Cell, [&](std::int32_t L) { Cost = std::min(Cost, Now.Fields->Cost(Field, Now.Map->GetLink(L).To)); });
		}
		if (Cost == Unreachable)
		{
			continue;
		}
		const float Others = float(Goals[I].Assigned - (A.Goal == I));
		const float Score = float(Cost) / CostPerCm - Goals[I].Appeal + Config.Sharing * Others / Average;
		if (I == A.Goal)
		{
			Present = Score;
		}
		if (Score < BestScore)
		{
			BestScore = Score;
			Best = I;
		}
	}
	const bool bMaySwitch = Present == Huge || (Time - A.LastSwitch >= Config.SwitchDelay && BestScore < Present - Config.SwitchAdvantage);
	if (bMaySwitch)
	{
		SetAgentGoal(A, Best);
	}
}

/** Whether A can walk straight to a point that has this much room around it, without brushing anything on the way. */
bool Horde::Sees(const Agent& A, Vec3 To, float ToRoom) const
{
	const float Wanted = A.Radius + Config.WallMargin;
	const float FromRoom = Now.Map->WallDistance(A.Inside, Wanted + 1);
	// In a passage barely wide enough there is less room to ask for.
	return Now.Map->ClearLine(A.Inside, To, std::min({Wanted, FromRoom - 1, ToRoom - 1}));
}

void Horde::Look(std::int32_t Index)
{
	Agent& A = Agents[Index];
	A.NextLook = Time + 0.15 + 0.1 * std::fabs(A.Lane);
	A.Special = NoIndex;
	A.bArriving = A.bStranded = A.bAtEnd = false;
	const std::int32_t Field = A.Goal == NoIndex ? NoIndex : FieldFor(Now, A.Goal, A.Profile);
	if (Field == NoIndex)
	{
		bool bTargets = false, bComputing = false;
		for (std::int32_t I = 0; I < Goals.SlotCount(); ++I)
		{
			bTargets = bTargets || (Goals.InUse(I) && Goals[I].bEnabled);
		}
		for (const std::int32_t F : Now.FieldOf)
		{
			bComputing = bComputing || (F != NoIndex && !Now.Fields->IsReady(F));
		}
		A.State = bTargets && !bComputing ? AgentState::NoRoute : AgentState::Idle;
		A.Aim = A.Position;
		return;
	}
	const Goal& G = Goals[A.Goal];
	const std::uint32_t Cost = Now.Fields->Cost(Field, A.Cell);
	const float Distance = FlatDistance(A.Inside, G.Anchor);
	A.bStranded = Cost != Unreachable && Cost >= LastResort;
	A.bEngaged = Distance < Config.EngageDistance && std::fabs(A.Position.Z - G.Anchor.Z) < Now.Map->Config().FloorHeight && Cost < LastResort
		&& (Sees(A, G.Anchor, Now.Map->WallDistance(G.Anchor, A.Radius + Config.WallMargin + 1))
			|| (Distance < FirstRing(G) && !Now.Map->Blocked(A.Inside, G.Anchor))
			|| IsBeside(A.Inside, G));
	if (!A.bEngaged)
	{
		A.Place = NoIndex;
		LookAlongRoute(A, Field);
	}
}

/** Aims at the furthest point of the route that can be walked to in a straight line, a little to the agent's own side. */
void Horde::LookAlongRoute(Agent& A, std::int32_t Field)
{
	const Graph& Map = *Now.Map;
	std::int32_t Cell = A.Cell;
	if (Now.Fields->Cost(Field, Cell) == Unreachable)
	{
		std::uint32_t Best = Unreachable;
		Map.VisitFrom(A.Cell, [&](std::int32_t L)
		{
			const std::uint32_t Cost = Now.Fields->Cost(Field, Map.GetLink(L).To);
			if (Cost < Best)
			{
				Best = Cost;
				Cell = Map.GetLink(L).To;
			}
		});
		if (Best == Unreachable)
		{
			A.State = AgentState::NoRoute;
			A.Aim = A.Position;
			A.NextChoice = std::min(A.NextChoice, Time + 0.1);
			return;
		}
	}
	A.State = AgentState::Travelling;
	for (std::int32_t L; (L = Now.Fields->NextLink(Field, Cell)) != NoIndex && Map.GetLink(L).Cost != Unreachable && !Map.IsSpecial(L);)
	{
		// Cells can be so close together that it stands on several, or on the way from the next one already.
		const std::int32_t Ahead = Map.GetLink(L).To, Then = Now.Fields->NextLink(Field, Ahead);
		const Vec3 From = Map.Position(Ahead), To = Then == NoIndex || Map.IsSpecial(Then) ? From : Map.Position(Map.GetLink(Then).To);
		const Vec3 On = Mix(From, To, NearestOnSegment(A.Inside.Flat(), From.Flat(), To.Flat()));
		if (FlatDistance(A.Inside, On) > 10 || Map.Blocked(A.Inside, On))
		{
			break;
		}
		Cell = Ahead;
	}
	Chain.assign(1, Cell);
	float Length = 0;
	std::int32_t End = NoIndex;
	bool bGoal = false;
	while (Length < Config.LookAhead && Chain.size() < 64)
	{
		const std::int32_t L = Now.Fields->NextLink(Field, Chain.back());
		bGoal = L == NoIndex;
		if (bGoal || Map.GetLink(L).Cost == Unreachable)
		{
			break; // At the goal, or in front of something that has just closed.
		}
		if (Map.IsSpecial(L))
		{
			End = L;
			break;
		}
		// In passages look less far. Cutting straight to the far end would press everyone into one file along the inside.
		const std::int32_t To = Map.GetLink(L).To;
		const float Narrow = Graph::MaxClearance / std::max(Map.Clearance(To), 1.f);
		Length += FlatDistance(Map.Position(Chain.back()), Map.Position(To)) * std::min(Narrow * Narrow, 3.f);
		Chain.push_back(To);
	}
	const std::int32_t Last = std::int32_t(Chain.size()) - 1;
	if (End != NoIndex)
	{
		const Vec3 Entry = Map.Special(End).From;
		if (Last == 0 || Sees(A, Entry, Map.WallDistance(Entry, A.Radius + Config.WallMargin + 1)))
		{
			A.Special = End;
			A.Aim = Entry;
			A.bArriving = true;
			return;
		}
	}
	const auto Visible = [&](std::int32_t K) { return Sees(A, Map.Position(Chain[K]), Map.Clearance(Chain[K])); };
	std::int32_t Seen = Last;
	if (Last > 0 && !Visible(Last))
	{
		Seen = 0;
		std::int32_t Hidden = Last;
		for (std::int32_t K = 1; K < Last; K *= 2)
		{
			if (!Visible(K))
			{
				Hidden = K;
				break;
			}
			Seen = K;
		}
		while (Hidden - Seen > 1)
		{
			const std::int32_t K = (Seen + Hidden) / 2;
			(Visible(K) ? Seen : Hidden) = K;
		}
	}
	A.Aim = Map.Position(Chain[Seen]);
	if (A.bStranded && bGoal && Seen == Last)
	{
		A.bArriving = A.bAtEnd = true;
		return;
	}
	float Room = Map.Clearance(Chain[Seen]);
	if (Seen < Last)
	{
		// The next cell is round a corner. Part of the way to it may not be.
		const Vec3 Hidden = Map.Position(Chain[Seen + 1]);
		bool bSeen = Seen > 0;
		const float Reached = Seen > 0 ? 0 : NearestOnSegment(A.Inside.Flat(), A.Aim.Flat(), Hidden.Flat());
		const float Link = std::max(FlatDistance(A.Aim, Hidden), 1.f);
		for (const float T : {0.75f, 0.5f, 0.25f})
		{
			if (T < Reached + 20 / Link)
			{
				break; // It is there already.
			}
			const Vec3 Part = Mix(Map.Position(Chain[Seen]), Hidden, T);
			const float PartRoom = Map.WallDistance(Part, Graph::MaxClearance);
			if (Sees(A, Part, PartRoom))
			{
				A.Aim = Part;
				Room = PartRoom;
				bSeen = true;
				break;
			}
		}
		if (!bSeen)
		{
			// Too tight to look ahead. The link itself is walkable: get onto it, then along it.
			const bool bOnLink = FlatDistance(A.Inside, Mix(A.Aim, Hidden, Reached)) < 3;
			for (const float T : {std::min(Reached + 40 / Link, 1.f), Reached})
			{
				const Vec3 Part = Mix(Map.Position(Chain[0]), Hidden, T);
				if (bOnLink || !Map.Blocked(A.Inside, Part))
				{
					A.Aim = Part;
					break;
				}
			}
			Room = 0;
		}
	}
	const Vec3 Before = Seen > 0 ? Map.Position(Chain[Seen - 1]) : A.Position;
	const Vec3 After = Map.Position(Chain[std::min(Seen + 1, Last)]);
	const Vec2 Side = (After.Flat() - Before.Flat()).Unit().Left() * A.Lane;
	for (float Shift = std::min(Config.LaneSpread, Room - A.Radius - Config.WallMargin); Shift > 5; Shift /= 2)
	{
		const Vec3 Beside{A.Aim.X + Side.X * Shift, A.Aim.Y + Side.Y * Shift, A.Aim.Z};
		if (Sees(A, Beside, A.Radius + Config.WallMargin))
		{
			A.Aim = Beside;
			break;
		}
	}
}

/** Hands out places around a goal, nearest agents first. Agents in the first ring keep theirs. */
void Horde::ArrangePlaces(std::int32_t GoalSlot)
{
	Goal& G = Goals[GoalSlot];
	const Graph& Map = *Now.Map;
	if (G.Places.empty())
	{
		for (std::int32_t Ring = 0; Ring < Config.Rings; ++Ring)
		{
			const float Away = FirstRing(G) + float(Ring) * Config.PlaceSpacing;
			const std::int32_t Count = std::max(1, std::int32_t(6.2831853f * Away / Config.PlaceSpacing));
			for (std::int32_t I = 0; I < Count; ++I)
			{
				const float Angle = 6.2831853f * (float(I) + 0.5f * float(Ring % 2)) / float(Count);
				G.Places.push_back({{std::cos(Angle) * Away, std::sin(Angle) * Away}, Ring});
			}
		}
		G.PlacesAt.X = Huge;
	}
	const bool bOnTop = Time > G.GroundUntil;
	if (!((G.PlacesAt.Flat() - G.Centre.Flat()).LengthSq() < 20 * 20) || std::fabs(G.PlacesAt.Z - G.Centre.Z) > 20 || G.bOnTop != bOnTop)
	{
		G.PlacesAt = G.Centre;
		G.bOnTop = bOnTop;
		std::int32_t First = 0;
		for (Place& P : G.Places)
		{
			const float Room = std::max(Map.Config().Inset, 35.f), Away = FirstRing(G) + float(P.Ring) * Config.PlaceSpacing;
			// Beside something wide, such as a car, there is only room a little further out.
			for (const float Further : {0.f, 0.4f, 0.8f})
			{
				P.Offset = P.Offset.Unit() * (Away + Further * ReachSlack);
				const Vec3 At{G.Centre.X + P.Offset.X, G.Centre.Y + P.Offset.Y, G.Centre.Z};
				P.bUsable = Map.WallDistance(At, Room + 1) > Room && (!Map.Blocked(G.Anchor, At) || IsBeside(At, G));
				if (P.bUsable || !bOnTop || P.Ring > 0)
				{
					break;
				}
			}
			First += P.bUsable && P.Ring == 0;
		}
		// With one or two places left at the sides of a car, more get to it by pushing.
		G.bTight = First < (bOnTop ? 3 : 1);
		for (Place& P : G.Places)
		{
			P.bUsable = P.bUsable && !G.bTight;
		}
		G.bLong = false;
		for (int I = 0; bOnTop && I < 12 && !G.bLong; ++I)
		{
			const Vec2 Round = Rotate({FirstRing(G) + Config.PlaceSpacing, 0}, {std::cos(float(I) * 0.5235988f), std::sin(float(I) * 0.5235988f)});
			G.bLong = Map.WallDistance({G.Centre.X + Round.X, G.Centre.Y + Round.Y, G.Centre.Z}, 36) < 35;
		}
	}
	for (Place& P : G.Places)
	{
		P.Owner = NoIndex;
	}
	Queue.clear();
	for (std::int32_t I = 0; I < Agents.SlotCount(); ++I)
	{
		Agent& A = Agents[I];
		if (!Agents.InUse(I) || A.Goal != GoalSlot || !A.bEngaged || A.State == AgentState::Crossing)
		{
			continue;
		}
		Place* Had = A.Place == NoIndex ? nullptr : &G.Places[A.Place];
		if (Had && Had->Ring == 0 && Had->bUsable && (G.Centre.Flat() + Had->Offset - A.Position.Flat()).Length() < Config.PlaceSpacing)
		{
			Had->Owner = I;
			continue;
		}
		Queue.emplace_back(FlatDistance(A.Position, G.Centre), I);
	}
	std::sort(Queue.begin(), Queue.end());
	for (const auto& [Distance, I] : Queue)
	{
		Agent& A = Agents[I];
		const std::int32_t Had = A.Place;
		A.Place = NoIndex;
		float Best = Huge;
		for (std::size_t K = 0; K < G.Places.size(); ++K)
		{
			const Place& P = G.Places[K];
			const float Score = (G.Centre.Flat() + P.Offset - A.Position.Flat()).Length() + 4 * Config.PlaceSpacing * float(P.Ring)
				- (std::int32_t(K) == Had ? 0.7f * Config.PlaceSpacing : 0.f);
			const Vec2 At = G.Centre.Flat() + P.Offset;
			if (P.bUsable && P.Owner == NoIndex && Score < Best && !(G.bLong && Map.Blocked(A.Inside, {At.X, At.Y, G.Centre.Z})))
			{
				Best = Score;
				A.Place = std::int32_t(K);
			}
		}
		if (A.Place != NoIndex)
		{
			G.Places[A.Place].Owner = I;
		}
	}
}

/** Whether nothing is between P and a goal but what the goal stands on, a hole in the surface, and that ends within reach of the goal. */
bool Horde::IsBeside(Vec3 P, const Goal& G) const
{
	const Vec3 Near = Mix(G.Centre, P, std::min(1.f, (FirstRing(G) + ReachSlack) / std::max(FlatDistance(P, G.Centre), 1.f)));
	return G.bOnTop && Now.Map->WallsBetween(P, G.Centre) == 1 && Now.Map->WallsBetween(P, Near) == 0;
}

/** The agent's place, or a point on the way round the goal when its place is on the far side. */
Vec2 Horde::PlaceTarget(const Agent& A) const
{
	const Goal& G = Goals[A.Goal];
	const Vec2 Centre = G.Centre.Flat(), Out = A.Position.Flat() - Centre;
	const float Away = Out.Length();
	if (A.Place == NoIndex)
	{
		// Everything is taken: come close and wait behind the others.
		const float Edge = FirstRing(G) + (G.bTight ? 0 : float(Config.Rings) * Config.PlaceSpacing);
		return Away < Edge ? A.Position.Flat() : Centre;
	}
	const Vec2 Offset = G.Places[A.Place].Offset;
	const float Cos = Out.Unit().Dot(Offset.Unit());
	if (Cos > 0.6f || Away < 20)
	{
		return Centre + Offset;
	}
	constexpr float Ahead = 0.7f;
	const float Way = Out.Cross(Offset) >= 0 ? Ahead : -Ahead;
	const float Round = std::max(Offset.Length(), std::min(Away, FirstRing(G) + Config.PlaceSpacing));
	return Centre + Rotate(Out.Unit(), {std::cos(Way), std::sin(Way)}) * Round;
}

bool Horde::CanReach(const Agent& A, const Goal& G, float Enough) const
{
	const bool bJumps = !A.bStranded && Time < G.LowUntil;
	return FlatDistance(A.Position, G.Position) < Enough && (bJumps || std::fabs(G.Position.Z - A.Position.Z) <= Config.ReachHeight);
}

/** The wanted place, or the nearest one beside it where no goal stands and nobody stays. */
bool Horde::FindLanding(const Agent& A, Vec3 Wanted, std::int32_t Cell, Vec3& Found) const
{
	const Graph& Map = *Now.Map;
	const auto IsFree = [&](Vec3 P)
	{
		const auto Hits = [&](Vec3 Other, float Radius) { return FlatDistance(P, Other) < A.Radius + Radius + Config.AgentGap && std::fabs(P.Z - Other.Z) < BodyHeight; };
		for (std::int32_t I = 0; I < Goals.SlotCount(); ++I)
		{
			if (Goals.InUse(I) && Goals[I].bSolid && Hits(Goals[I].Position, Goals[I].Radius))
			{
				return false;
			}
		}
		for (std::int32_t I = 0; I < Agents.SlotCount(); ++I)
		{
			const Agent& B = Agents[I];
			const bool bStays = B.bHeld || B.State == AgentState::InReach || B.State == AgentState::OutOfReach;
			if (Agents.InUse(I) && &B != &A && B.State != AgentState::Crossing && bStays && Hits(B.Position, B.Radius))
			{
				return false;
			}
		}
		return true;
	};
	Found = Wanted;
	if (IsFree(Wanted))
	{
		return true;
	}
	const Vec3 Inside = Map.PullInside(Wanted, Cell);
	const float Room = std::min(A.Radius, Map.WallDistance(Inside, A.Radius + 1)) - 1;
	for (const float Away : {50.f, 90.f, 130.f, 170.f})
	{
		for (int I = 0; I < 12; ++I)
		{
			const float Angle = float(I) * 0.5235988f;
			const Vec3 P{Inside.X + std::cos(Angle) * Away, Inside.Y + std::sin(Angle) * Away, Wanted.Z};
			if (Map.WallDistance(P, A.Radius + 1) > Room && !Map.Blocked(Inside, P) && IsFree(P))
			{
				Found = P;
				return true;
			}
		}
	}
	return false;
}

void Horde::TryCrossing(std::int32_t Index)
{
	Agent& A = Agents[Index];
	if (A.Bridge != NoIndex)
	{
		// Over it, back where it came from, shut out, or caught on something for far too long.
		const SpecialLink& Way = Now.Map->Special(A.Bridge);
		const Vec2 Over = Way.To.Flat() - Way.From.Flat();
		const float Along = (A.Position.Flat() - Way.From.Flat()).Dot(Over.Unit());
		if (Along > Over.Length() - 5 || Along < -50 || Now.Map->GetLink(A.Bridge).Cost == Unreachable || Time > A.GiveUp)
		{
			A.Bridge = NoIndex;
			A.Cell = NoIndex;
			A.NextLook = 0;
		}
		return;
	}
	if (A.State == AgentState::Crossing)
	{
		const CrossingItem* Item = Crossings.Find(A.Using);
		const std::int32_t Cell = Item ? Now.Map->Locate(A.Landing, 150, 250) : NoIndex;
		if (Cell != NoIndex)
		{
			FindLanding(A, A.Landing, Cell, A.Landing); // Someone may have stepped there meanwhile.
		}
		if (Time > A.GiveUp)
		{
			EndCrossing(A);
		}
		return;
	}
	if (A.Special == NoIndex || A.Cell == NoIndex || A.Goal == NoIndex || A.bHeld || A.bLent || Now.Map->GetLink(A.Special).Cost == Unreachable)
	{
		return;
	}
	const SpecialLink& Way = Now.Map->Special(A.Special);
	if (Way.Owner == NoIndex)
	{
		TryBridge(Index);
		return;
	}
	CrossingItem& Item = Crossings[Way.Owner];
	if (FlatDistance(A.Position, Way.From) > 30)
	{
		A.WaitsSince = -1;
		return;
	}
	if (Item.Users >= std::max(Item.Shape.MaxUsers, 1))
	{
		return;
	}
	Vec3 Landing;
	if (!FindLanding(A, Way.To, Now.Map->GetLink(A.Special).To, Landing))
	{
		const Goal& G = Goals[A.Goal];
		const float Enough = FirstRing(G) + 60;
		if (FlatDistance(Way.To, G.Position) < Enough && CanReach(A, G, Enough))
		{
			A.State = AgentState::InReach; // Its goal blocks the only place to land, right in front of it.
			return;
		}
		A.WaitsSince = A.WaitsSince < 0 ? Time : A.WaitsSince;
		const bool bGoal = [&]
		{
			for (std::int32_t I = 0; I < Goals.SlotCount(); ++I)
			{
				if (Goals.InUse(I) && Goals[I].bSolid && FlatDistance(Goals[I].Position, Way.To) < Goals[I].Radius + A.Radius && std::fabs(Goals[I].Position.Z - Way.To.Z) < BodyHeight)
				{
					return true;
				}
			}
			return false;
		}();
		if (bGoal || Time - A.WaitsSince < 2)
		{
			return;
		}
	}
	A.State = AgentState::Crossing;
	A.Landing = Landing;
	A.GiveUp = Time + Config.CrossingTimeout;
	A.Special = NoIndex;
	A.WaitsSince = -1;
	A.bEngaged = false;
	A.Aim = Landing;
	++Item.Users;
	A.Using = Crossings.IdOf(Way.Owner);
	Starts.push_back({Agents.IdOf(Index), A.Using, Item.Shape.Kind, A.Position, Landing});
}

/** Steps onto a bridge once it stands right in front of it. */
void Horde::TryBridge(std::int32_t Index)
{
	Agent& A = Agents[Index];
	const SpecialLink& Way = Now.Map->Special(A.Special);
	const Vec2 Along = (Way.To.Flat() - Way.From.Flat()).Unit(), Off = A.Position.Flat() - Way.From.Flat();
	if (Off.Dot(Along) < -40 || std::fabs(Off.Cross(Along)) > std::max(3.f, Way.Width / 2 - A.Radius))
	{
		return;
	}
	A.Bridge = A.Special;
	A.Special = NoIndex;
	A.bEngaged = false;
	A.bArriving = false;
	A.State = AgentState::Travelling;
	A.GiveUp = Time + Config.CrossingTimeout;
	A.Cell = Now.Map->GetLink(A.Bridge).To;
	A.Aim = {Way.To.X + Along.X * 60, Way.To.Y + Along.Y * 60, Way.To.Z};
}

void Horde::EndCrossing(Agent& A)
{
	if (CrossingItem* Item = Crossings.Find(A.Using))
	{
		--Item->Users;
	}
	A.Using = 0;
	A.State = AgentState::Travelling;
	A.Cell = NoIndex;
	A.NextLook = 0;
}

void Horde::SortBodies(float Dt)
{
	const Graph& Map = *Now.Map;
	BodyStart.assign(BodyGrid.Num() + 1, 0);
	for (std::int32_t I = 0; I < Agents.SlotCount(); ++I)
	{
		if (Agents.InUse(I))
		{
			++BodyStart[BodyGrid.Index(BodyGrid.Column(Agents[I].Position.X), BodyGrid.Row(Agents[I].Position.Y))];
		}
	}
	for (std::int32_t I = 1; I <= BodyGrid.Num(); ++I)
	{
		BodyStart[I] += BodyStart[I - 1];
	}
	Bodies.resize(Agents.Num());
	for (std::int32_t I = Agents.SlotCount(); I-- > 0;)
	{
		if (!Agents.InUse(I))
		{
			continue;
		}
		Agent& A = Agents[I];
		// Rank decides who gives way: the one with less of its route left goes first.
		A.Rank = Huge;
		if (A.Goal != NoIndex && A.Cell != NoIndex)
		{
			const std::int32_t Field = FieldFor(Now, A.Goal, A.Profile);
			const std::uint32_t Left = Field == NoIndex ? Unreachable : Now.Fields->Length(Field, A.Cell);
			if (A.bEngaged)
			{
				A.Remaining = FlatDistance(A.Position, Goals[A.Goal].Centre);
			}
			else if (Left != Unreachable)
			{
				A.Remaining = float(Left) / CostPerCm + (A.Bridge != NoIndex ? FlatDistance(A.Position, Map.Special(A.Bridge).To) : 0);
				const std::int32_t L = Now.Fields->NextLink(Field, A.Cell);
				if (A.Bridge == NoIndex && L != NoIndex && !Map.IsSpecial(L) && Map.GetLink(L).Cost != Unreachable)
				{
					// How far it is along the link, so that agents in the same cell are ordered too.
					const Vec2 Step = Map.Position(Map.GetLink(L).To).Flat() - Map.Position(A.Cell).Flat();
					const float Along = (A.Position.Flat() - Map.Position(A.Cell).Flat()).Dot(Step) / std::max(Step.LengthSq(), 1.f);
					A.Remaining = std::max(0.f, A.Remaining - Along * float(Map.Length(L)) / CostPerCm);
				}
			}
			A.Rank = A.Remaining;
		}
		const float Headway = A.Moving.Dot((A.Aim.Flat() - A.Position.Flat()).Unit()) / std::max(A.MaxSpeed, 1.f);
		A.Progress += (Headway - A.Progress) * (1 - std::exp(-Dt));
		if (A.bHeld || A.bLent)
		{
			A.Rank = -2000;
		}
		else if (A.State == AgentState::InReach || A.State == AgentState::Crossing)
		{
			A.Rank = -1000;
		}
		const std::int32_t Bucket = BodyGrid.Index(BodyGrid.Column(A.Position.X), BodyGrid.Row(A.Position.Y));
		const bool bStill = A.bHeld && !A.bLent;
		A.Room = A.Bridge != NoIndex ? Huge : A.Cell == NoIndex ? 0 : Map.WallDistance(A.Inside, 150);
		Bodies[--BodyStart[Bucket]] = {A.Position, bStill ? Vec2{} : A.Moving, A.bHeld ? Vec2{} : A.Want, A.Radius, A.Rank, A.Room, I,
			A.Progress > Stuck || A.bQueues || A.bHeld || A.bLent || A.State == AgentState::InReach || A.State == AgentState::OutOfReach};
	}
}

Vec2 Horde::Steer(std::int32_t Index, float Dt)
{
	Agent& A = Agents[Index];
	const Graph& Map = *Now.Map;
	const Vec2 P = A.Position.Flat();
	A.Want = {};
	if (A.Cell == NoIndex)
	{
		return {};
	}
	if (A.State == AgentState::Crossing)
	{
		return {};
	}
	if (A.bEngaged || A.bAtEnd)
	{
		const Goal& G = Goals[A.Goal];
		const float Enough = FirstRing(G) + (A.State == AgentState::InReach ? 60.f : ReachSlack);
		if (A.bEngaged)
		{
			const Vec2 To = PlaceTarget(A);
			A.Aim = {To.X, To.Y, A.Position.Z};
			const bool bInFront = A.Place == NoIndex || G.Places[A.Place].Ring == 0;
			// Under the middle of something wide nobody gets that close, however long they push.
			const float Near = G.bOnTop && G.bTight ? FirstRing(G) + 60 : Enough;
			A.State = !bInFront || FlatDistance(A.Position, G.Centre) >= Near ? AgentState::Engaging
				: CanReach(A, G, Enough) ? AgentState::InReach : AgentState::OutOfReach;
		}
		else
		{
			// The edge between them may be a wall or that of a crate. A goal that stands higher or lower is not behind a wall.
			const bool bLedge = std::fabs(G.Position.Z - A.Position.Z) > 40;
			A.State = A.Remaining >= 250 ? AgentState::Travelling : bLedge && CanReach(A, G, Enough) ? AgentState::InReach : AgentState::OutOfReach;
		}
	}
	if (A.bHeld)
	{
		return {};
	}

	// Too far off the surface to know where the walls are, it goes back first.
	const float StepTime = std::max(Dt, A.Interval);
	const float Off = FlatDistance(A.Position, A.Inside);
	const bool bOutside = Off > Map.EdgeTolerance();
	const Vec2 Target = bOutside ? Map.Position(A.Cell).Flat() : A.Aim.Flat();
	const bool bStop = bOutside || A.bArriving || A.bEngaged;
	const bool bMoves = bOutside || (A.State != AgentState::Idle && A.State != AgentState::NoRoute);
	const float Distance = (Target - P).Length();
	const float Speed = !bMoves || Distance < 1 ? 0 : std::min(A.MaxSpeed, Distance / (bStop ? std::max(0.2f, StepTime) : StepTime));
	const Vec2 Ahead = (Target - P).Unit() * (Time < A.BackUntil && !bOutside ? -1.f : 1.f);

	// Walls. No velocity within these limits reaches one before the next tick, and none is run into at speed.
	const float WallTime = std::max(0.12f, StepTime);
	const auto AddWall = [&](Vec2 Normal, float ToWall, bool bCorner)
	{
		const float Gap = ToWall - A.Radius;
		WallLimits.push_back({Normal, Gap / (Gap < 0 ? 0.3f : bCorner ? StepTime : WallTime)});
	};
	WallLimits.clear();
	if (A.Bridge != NoIndex)
	{
		// There is no surface here, only as much room as the gate is wide.
		const SpecialLink& Way = Map.Special(A.Bridge);
		const Vec2 Left = (Way.To.Flat() - Way.From.Flat()).Unit().Left();
		const float Aside = (P - Way.From.Flat()).Dot(Left);
		AddWall(Left, Way.Width / 2 - Aside, false);
		AddWall(Left * -1, Way.Width / 2 + Aside, false);
	}
	else
	{
		Map.VisitObstacles(A.Position, A.Radius, A.MaxSpeed * WallTime, Off, AddWall);
	}

	// Other agents. Those with right of way are followed, passed or made room for; the rest will do the same for us.
	BodyLimits.clear();
	bool bQueue = false;
	const float SettleTime = std::max(0.3f, 2 * StepTime);
	const float Reach = A.Radius * 2 + 0.3f * A.MaxSpeed;
	for (std::int32_t R = BodyGrid.Row(P.Y - Reach); R <= BodyGrid.Row(P.Y + Reach); ++R)
	{
		const std::int32_t From = BodyStart[BodyGrid.Index(BodyGrid.Column(P.X - Reach), R)];
		const std::int32_t To = BodyStart[BodyGrid.Index(BodyGrid.Column(P.X + Reach), R) + 1];
		for (std::int32_t I = From; I < To; ++I)
		{
			const Body& B = Bodies[I];
			const Vec2 D = B.P.Flat() - P;
			const float LengthSq = D.LengthSq();
			if (B.Index == Index || LengthSq > Reach * Reach || std::fabs(B.P.Z - A.Position.Z) > BodyHeight)
			{
				continue;
			}
			const float Length = std::sqrt(LengthSq);
			// A wall between them would have to be further from one of them than the wall nearest to it.
			if (Length > A.Room + B.Room && Map.Blocked(A.Position, B.P))
			{
				continue;
			}
			// Two agents in the same spot still have to choose different ways out.
			const Vec2 Normal = Length > 0.1f ? D * (1 / Length) : Vec2{Index < B.Index ? 1.f : -1.f, 0};
			const float Gap = Length - A.Radius - B.Radius;
			const float Moving = B.V.Dot(Normal), Wanted = B.Want.Dot(Normal);
			if (B.Rank < A.Rank || (B.Rank == A.Rank && B.Index < Index))
			{
				bQueue = bQueue || B.bGetsOn;
				// It may be standing still only because we are in its way.
				BodyLimits.push_back({Normal, std::min(Moving, Wanted < 0 ? Wanted / 2 : Moving) + (Gap - Config.AgentGap) / SettleTime});
			}
			else
			{
				BodyLimits.push_back({Normal, std::max(0.f, Moving) + std::max(0.f, Gap) / std::max(0.1f, StepTime)});
			}
		}
	}

	const auto Slide = [&](Vec2 V)
	{
		for (const Limit& L : WallLimits)
		{
			V = V - L.Normal * std::max(0.f, V.Dot(L.Normal) - std::max(L.Most, 0.f));
		}
		return V;
	};

	A.Want = Slide(Ahead * Speed);
	// Made to give way, it needs those behind it to do the same.
	Vec2 Retreat;
	for (const Limit& L : BodyLimits)
	{
		Retreat = Retreat - L.Normal * std::max(0.f, Retreat.Dot(L.Normal) - std::min(L.Most, 0.f));
	}
	A.Want = Retreat.Length() > 20 ? Slide(Retreat) : A.Want;

	// Several can wedge each other so that none can go first. Then some step back, further each time it did not help.
	A.bQueues = bQueue;
	A.Waiting = bQueue || A.bLent || A.Progress > Stuck || Speed < 0.3f * A.MaxSpeed ? 0 : A.Waiting + Dt;
	A.Back = A.Waiting == 0 ? 0.3f : A.Back;
	if (A.Waiting > 3 && Chance(Index, A.Waiting) < 0.3f)
	{
		A.Back = std::min(2 * A.Back, LongestBack);
		A.BackUntil = Time + A.Back;
		A.Waiting = 1 - A.Back;
	}
	if (A.Back == LongestBack)
	{
		BodyLimits.clear(); // Not even that helps. Whoever is in the way gets pushed.
	}
	// Goals are players: never walked into, let alone pushed.
	for (std::int32_t I = 0; I < Goals.SlotCount(); ++I)
	{
		const Goal& G = Goals[I];
		const Vec2 D = G.Position.Flat() - P;
		const float Near = A.Radius + G.Radius, LengthSq = D.LengthSq();
		if (Goals.InUse(I) && G.bSolid && G.Radius > 0 && LengthSq < (Near + Reach) * (Near + Reach) && std::fabs(G.Position.Z - A.Position.Z) < BodyHeight)
		{
			const float Length = std::sqrt(LengthSq);
			BodyLimits.push_back({Length > 0.1f ? D * (1 / Length) : Vec2{1, 0}, (Length - Near - Config.AgentGap) / SettleTime});
		}
	}

	// Of several directions, the one that makes most headway without running into someone with right of way.
	const Vec2 Before = A.Wish.Unit();
	Vec2 V;
	float BestScore = 0;
	for (const Turn& By : Turns())
	{
		Vec2 Option = Slide(Rotate(Ahead, By) * Speed);
		float Scale = 1;
		for (const Limit& L : BodyLimits)
		{
			const float Into = Option.Dot(L.Normal), Most = std::max(L.Most, 0.f);
			Scale = Into * Scale > Most ? Most / Into : Scale;
		}
		Option = Option * Scale;
		const float Score = Option.Dot(Ahead) + 0.1f * Option.Length() + 0.1f * Option.Dot(Before);
		if (Score > BestScore)
		{
			BestScore = Score;
			V = Option;
		}
	}
	for (const Limit& L : BodyLimits)
	{
		V = V - L.Normal * (0.7f * std::max(0.f, V.Dot(L.Normal) - L.Most));
	}
	V = bOutside ? V : A.Wish + (V - A.Wish) * (1 - std::exp(-Dt / 0.04f));

	// Away from walls that are too close, then never into any.
	for (const Limit& L : WallLimits)
	{
		V = L.Most < 0 ? V - L.Normal * std::max(0.f, V.Dot(L.Normal) - L.Most) : V;
	}
	const float Length = V.Length();
	V = Length > A.MaxSpeed ? V * (A.MaxSpeed / Length) : V;
	float Excess = 1;
	for (int Pass = 0; Pass < 8 && Excess > 0.01f; ++Pass)
	{
		V = Slide(V);
		Excess = 0;
		for (const Limit& L : WallLimits)
		{
			Excess = std::max(Excess, V.Dot(L.Normal) - std::max(L.Most, 0.f));
		}
	}
	return Excess > 0.01f ? Vec2{} : V;
}
}
