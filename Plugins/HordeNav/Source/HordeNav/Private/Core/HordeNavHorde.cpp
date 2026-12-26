#include "Core/HordeNavHorde.h"

#include <array>

namespace reuse::hordenav
{
namespace
{
constexpr float Huge = 1e30f;
constexpr double SampleEvery = 0.5;
constexpr double PlacesEvery = 0.15;
/** Agents that come closer to where they are heading at less than this share of their speed do not get on. */
constexpr float Stuck = 0.1f;
/** Seconds. Agents that wedge each other step back for twice as long each time, up to this. */
constexpr float LongestBack = 5;
/** Agents further than this from walkable surface are not steered. */
constexpr float LostDistance = 300;
/** Goals may be further off: on furniture, in the air, on a ledge. */
constexpr float GoalDistance = 400, GoalDrop = 260;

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
		A.Special = NoIndex;
		A.NextLook = A.NextChoice = 0;
		A.bEngaged = false;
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
	constexpr float Step = 10;
	const FieldSpec Spec{A.Radius <= Inset + 2 ? 0 : Inset + std::ceil((A.Radius - Inset) / Step) * Step,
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
	N.GoalCell.resize(Goals.SlotCount(), NoIndex);
	for (std::int32_t I = 0; I < Goals.SlotCount(); ++I)
	{
		if (Goals.InUse(I))
		{
			// Someone in the air or on a crate stays where they last stood.
			const std::int32_t Cell = N.Map->Locate(Goals[I].Position, GoalDistance, GoalDrop);
			N.GoalCell[I] = Cell == NoIndex ? N.GoalCell[I] : Cell;
		}
		else
		{
			N.GoalCell[I] = NoIndex;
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
	Chain.clear();
	for (std::int32_t I = 0; I < Goals.SlotCount(); ++I)
	{
		if (Goals.InUse(I) && Goals[I].bEnabled && N.GoalCell[I] != NoIndex)
		{
			Chain.push_back(N.GoalCell[I]);
		}
	}
	for (std::size_t Profile = 0; Profile < Profiles.size(); ++Profile)
	{
		for (std::size_t Slot = 0; Slot < Stride; ++Slot)
		{
			const std::int32_t GoalSlot = std::int32_t(Slot) - 1;
			const bool bShared = Slot == 0;
			const bool bWanted = ProfileUsers[Profile] > 0 && bShared == Config.bSharedField
				&& (bShared ? !Chain.empty() : Goals.InUse(GoalSlot) && Goals[GoalSlot].bEnabled && N.GoalCell[GoalSlot] != NoIndex);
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
				N.Fields->SetGoals(Field, bShared ? std::span<const std::int32_t>(Chain) : std::span<const std::int32_t>(&N.GoalCell[GoalSlot], 1));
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

Id Horde::AddGoal(Vec3 Position)
{
	Goal G;
	G.Position = G.Anchor = Position;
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
	return Goals.Remove(Handle);
}

std::int32_t Horde::Pursuers(Id Handle) const
{
	const Goal* G = Goals.Find(Handle);
	return G ? G->Assigned : 0;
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

bool Horde::SetSpeed(Id Handle, float MaxSpeed)
{
	Agent* A = Agents.Find(Handle);
	if (!A || !std::isfinite(MaxSpeed))
	{
		return false;
	}
	A->MaxSpeed = std::clamp(MaxSpeed, 0.f, 1e4f);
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
	A.bEngaged = false;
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
		if (Goals.InUse(I) && Now.GoalCell[I] != NoIndex)
		{
			Goals[I].Anchor = Now.Map->PullInside(Goals[I].Position, Now.GoalCell[I]);
		}
	}
	for (std::int32_t I = 0; I < Agents.SlotCount(); ++I)
	{
		if (Agents.InUse(I))
		{
			Agent& A = Agents[I];
			LocateAgent(A);
			if (A.State != AgentState::Crossing && A.Cell != NoIndex)
			{
				if (Time >= A.NextChoice)
				{
					ChooseGoal(I);
				}
				if (Time >= A.NextLook)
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
			if (Goals.InUse(I) && Goals[I].bEnabled && Now.GoalCell[I] != NoIndex)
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
			Agents[I].Wish = Steer(I, Dt);
			TryCrossing(I);
		}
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
		if (!Agents.InUse(I) || A.State != AgentState::Travelling || A.bHeld || A.Cell == NoIndex || A.MaxSpeed < 1)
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
			if (Field != NoIndex && Goals.InUse(I) && Goals[I].bEnabled && Now.GoalCell[I] == Cell && Now.Fields->Cost(Field, A.Cell) != Unreachable)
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
	A.bArriving = false;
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
	A.bEngaged = Distance < Config.EngageDistance && std::fabs(A.Position.Z - G.Anchor.Z) < Now.Map->Config().FloorHeight && Cost != Unreachable
		&& (Sees(A, G.Anchor, Now.Map->WallDistance(G.Anchor, A.Radius + Config.WallMargin + 1))
			|| (Distance < Config.SurroundDistance && !Now.Map->Blocked(A.Inside, G.Anchor)));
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
	while (Length < Config.LookAhead && Chain.size() < 64)
	{
		const std::int32_t L = Now.Fields->NextLink(Field, Chain.back());
		if (L == NoIndex || Map.GetLink(L).Cost == Unreachable)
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
			const float Away = Config.SurroundDistance + float(Ring) * Config.PlaceSpacing;
			const std::int32_t Count = std::max(1, std::int32_t(6.2831853f * Away / Config.PlaceSpacing));
			for (std::int32_t I = 0; I < Count; ++I)
			{
				const float Angle = 6.2831853f * (float(I) + 0.5f * float(Ring % 2)) / float(Count);
				G.Places.push_back({{std::cos(Angle) * Away, std::sin(Angle) * Away}, Ring});
			}
		}
		G.PlacesAt.X = Huge;
	}
	if (!((G.PlacesAt.Flat() - G.Anchor.Flat()).LengthSq() < 20 * 20) || std::fabs(G.PlacesAt.Z - G.Anchor.Z) > 20)
	{
		G.PlacesAt = G.Anchor;
		G.bTight = true;
		for (Place& P : G.Places)
		{
			const Vec3 At{G.Anchor.X + P.Offset.X, G.Anchor.Y + P.Offset.Y, G.Anchor.Z};
			const float Room = std::max(Map.Config().Inset, 35.f);
			P.bUsable = Map.WallDistance(At, Room + 1) > Room && !Map.Blocked(G.Anchor, At);
			G.bTight = G.bTight && !(P.bUsable && P.Ring == 0);
		}
		for (Place& P : G.Places)
		{
			P.bUsable = P.bUsable && !G.bTight;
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
		if (Had && Had->Ring == 0 && Had->bUsable && (G.Anchor.Flat() + Had->Offset - A.Position.Flat()).Length() < Config.PlaceSpacing)
		{
			Had->Owner = I;
			continue;
		}
		Queue.emplace_back(FlatDistance(A.Position, G.Anchor), I);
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
			const float Score = (G.Anchor.Flat() + P.Offset - A.Position.Flat()).Length() + 4 * Config.PlaceSpacing * float(P.Ring)
				- (std::int32_t(K) == Had ? 0.7f * Config.PlaceSpacing : 0.f);
			if (P.bUsable && P.Owner == NoIndex && Score < Best)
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

/** The agent's place, or a point on the way round the goal when its place is on the far side. */
Vec2 Horde::PlaceTarget(const Agent& A) const
{
	const Goal& G = Goals[A.Goal];
	const Vec2 Centre = G.Anchor.Flat(), Out = A.Position.Flat() - Centre;
	const float Away = Out.Length();
	if (A.Place == NoIndex)
	{
		// Everything is taken: come close and wait behind the others.
		const float Edge = Config.SurroundDistance + (G.bTight ? 0 : float(Config.Rings) * Config.PlaceSpacing);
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
	const float Round = std::max(Offset.Length(), std::min(Away, Config.SurroundDistance + Config.PlaceSpacing));
	return Centre + Rotate(Out.Unit(), {std::cos(Way), std::sin(Way)}) * Round;
}

void Horde::TryCrossing(std::int32_t Index)
{
	Agent& A = Agents[Index];
	if (A.State == AgentState::Crossing)
	{
		const bool bThere = A.Kind == LinkKind::Bridge && FlatDistance(A.Position, A.Landing) < 25;
		if (bThere || Time > A.GiveUp)
		{
			EndCrossing(A);
		}
		return;
	}
	if (A.Special == NoIndex || A.bHeld || Now.Map->GetLink(A.Special).Cost == Unreachable)
	{
		return;
	}
	const SpecialLink& Way = Now.Map->Special(A.Special);
	const float Distance = FlatDistance(A.Position, Way.From);
	CrossingItem* Item = Way.Owner == NoIndex ? nullptr : &Crossings[Way.Owner];
	if (Distance > (Item ? 30.f : 60.f) || (Item && Item->Users >= std::max(Item->Shape.MaxUsers, 1)))
	{
		return;
	}
	A.State = AgentState::Crossing;
	A.Landing = Way.To;
	A.Kind = Now.Map->GetLink(A.Special).Kind;
	A.GiveUp = Time + Config.CrossingTimeout;
	A.Special = NoIndex;
	A.bEngaged = false;
	A.Aim = Way.To;
	if (Item)
	{
		++Item->Users;
		A.Using = Crossings.IdOf(Way.Owner);
		Starts.push_back({Agents.IdOf(Index), A.Using, A.Kind, A.Position, A.Landing});
	}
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
				A.Remaining = FlatDistance(A.Position, Goals[A.Goal].Anchor);
			}
			else if (Left != Unreachable)
			{
				A.Remaining = float(Left) / CostPerCm;
				const std::int32_t L = Now.Fields->NextLink(Field, A.Cell);
				if (L != NoIndex && !Map.IsSpecial(L) && Map.GetLink(L).Cost != Unreachable)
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
		if (A.bHeld)
		{
			A.Rank = -2000;
		}
		else if (A.State == AgentState::InReach || A.State == AgentState::Crossing)
		{
			A.Rank = -1000;
		}
		const std::int32_t Bucket = BodyGrid.Index(BodyGrid.Column(A.Position.X), BodyGrid.Row(A.Position.Y));
		A.Room = A.Cell == NoIndex ? 0 : Map.WallDistance(A.Inside, 150);
		Bodies[--BodyStart[Bucket]] = {A.Position, A.bHeld ? Vec2{} : A.Moving, A.bHeld ? Vec2{} : A.Want, A.Radius, A.Rank, A.Room, I,
			A.Progress > Stuck || A.bQueues || A.bHeld || A.State == AgentState::InReach};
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
		return A.Kind == LinkKind::Bridge && !A.bHeld ? (A.Landing.Flat() - P).Unit() * std::min(A.MaxSpeed, FlatDistance(A.Position, A.Landing) / Dt) : Vec2{};
	}
	if (A.bEngaged)
	{
		const Vec2 Spot = PlaceTarget(A);
		A.Aim = {Spot.X, Spot.Y, A.Position.Z};
		const float Enough = Config.SurroundDistance + (A.State == AgentState::InReach ? 60.f : 25.f);
		const bool bInFront = A.Place == NoIndex || Goals[A.Goal].Places[A.Place].Ring == 0;
		A.State = bInFront && FlatDistance(A.Position, Goals[A.Goal].Anchor) < Enough ? AgentState::InReach : AgentState::Engaging;
	}
	if (A.bHeld)
	{
		return {};
	}

	// Too far off the surface to know where the walls are, it goes back first.
	const float Off = FlatDistance(A.Position, A.Inside);
	const bool bOutside = Off > Map.EdgeTolerance();
	const Vec2 Target = bOutside ? Map.Position(A.Cell).Flat() : A.Aim.Flat();
	const bool bStop = bOutside || A.bArriving || A.bEngaged;
	const bool bMoves = bOutside || A.State == AgentState::Travelling || A.State == AgentState::Engaging || A.State == AgentState::InReach;
	const float Distance = (Target - P).Length();
	const float Speed = !bMoves || Distance < 1 ? 0 : bStop ? std::min(A.MaxSpeed, Distance / std::max(0.2f, Dt)) : A.MaxSpeed;
	const Vec2 Ahead = (Target - P).Unit() * (Time < A.BackUntil && !bOutside ? -1.f : 1.f);

	// Walls. No velocity within these limits reaches one before the next tick, and none is run into at speed.
	const float WallTime = std::max(0.12f, Dt);
	WallLimits.clear();
	Map.VisitObstacles(A.Position, A.Radius, A.MaxSpeed * WallTime, Off, [&](Vec2 Normal, float ToWall, bool bCorner)
	{
		const float Gap = ToWall - A.Radius;
		WallLimits.push_back({Normal, Gap / (Gap < 0 ? 0.3f : bCorner ? Dt : WallTime)});
	});

	// Other agents. Those with right of way are followed, passed or made room for; the rest will do the same for us.
	BodyLimits.clear();
	bool bQueue = false;
	const float SettleTime = std::max(0.3f, 2 * Dt);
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
			if (B.Index == Index || LengthSq > Reach * Reach || std::fabs(B.P.Z - A.Position.Z) > 150)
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
				BodyLimits.push_back({Normal, std::max(0.f, Moving) + std::max(0.f, Gap) / 0.1f});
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

	// Several can wedge each other so that none can go first. Then some step back, further each time it did not help.
	A.bQueues = bQueue;
	A.Waiting = bQueue || A.Progress > Stuck || Speed < 0.3f * A.MaxSpeed ? 0 : A.Waiting + Dt;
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
	V = bOutside ? V : A.Wish + (V - A.Wish) * (1 - std::exp(-Dt / 0.08f));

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
