#include "Core/TacticalMap.h"

#include <cstddef>

namespace reuse::tacticalai
{
namespace
{
constexpr int Sectors = 8;
constexpr double SectorAngle = 0.78539816339744831; // 45 degrees
constexpr std::size_t SightWays = 4;
constexpr std::size_t SightSets = 1u << 14;
constexpr int ForgottenPerUpdate = 128; // all of them in 512 updates
constexpr int CheckedPerUpdate = 2;
constexpr int MaxNodesPerSearch = 4000;
constexpr std::size_t MaxChanges = 16;
constexpr std::size_t ChecksPerChange = 16384; // for each update: done in four of them
constexpr double GateRadius = 1.6; // in units of spacing: a passage up to three nodes wide

int SlotOf(NodeId Id) { return Pool<MapNode>::SlotOf(Id); }

Vec3 SectorDirection(int Sector) { return {std::cos(Sector * SectorAngle), std::sin(Sector * SectorAngle), 0.0}; }

MapLink* FindLink(MapNode& Node, int Slot)
{
	for (int I = 0; I < Node.LinkCount; ++I)
	{
		if (Node.Links[I].Slot == Slot)
		{
			return &Node.Links[I];
		}
	}
	return nullptr;
}

void DropLink(MapNode& Node, int Slot)
{
	if (MapLink* Link = FindLink(Node, Slot))
	{
		*Link = Node.Links[--Node.LinkCount];
		Node.Links[Node.LinkCount] = {};
	}
}

double DistanceToSegment(const Vec3& Point, const Vec3& A, const Vec3& B)
{
	const Vec3 Along = B - A;
	const double Size = Dot(Along, Along);
	const double T = Size > 0.0 ? Bound01(Dot(Point - A, Along) / Size) : 0.0;
	return Distance(Point, A + Along * T);
}

/** How well a set of sector bits shields from Direction, blending the two nearest sectors. */
double Shield(std::uint8_t Bits, const Vec3& Direction)
{
	double Turn = std::atan2(Direction.Y, Direction.X) / SectorAngle;
	Turn = Turn < 0.0 ? Turn + Sectors : Turn;
	const int First = int(Turn) % Sectors;
	const double Blend = Turn - std::floor(Turn);
	return ((Bits >> First) & 1) * (1.0 - Blend) + ((Bits >> ((First + 1) % Sectors)) & 1) * Blend;
}

double Positive(double Value, double Fallback) { return Value > 0.0 && std::isfinite(Value) ? Value : Fallback; }
}

TacticalMap::TacticalMap(const MapSettings& InSettings) : Settings(InSettings)
{
	const MapSettings Defaults;
	Settings.Spacing = std::max(1.0, Positive(Settings.Spacing, Defaults.Spacing));
	Settings.EyeHeight = Positive(Settings.EyeHeight, Defaults.EyeHeight);
	Settings.CrouchHeight = Positive(Settings.CrouchHeight, Defaults.CrouchHeight);
	Settings.CoverReach = Positive(Settings.CoverReach, Defaults.CoverReach);
	Settings.ChokeRadius = Bound(Positive(Settings.ChokeRadius, Defaults.ChokeRadius), Settings.Spacing, Settings.Spacing * 12.0);
	Settings.SightRange = Positive(Settings.SightRange, Defaults.SightRange);
	Sights.resize(SightSets * SightWays);
}

// ---------------------------------------------------------------- the graph

NodeId TacticalMap::AddNode(const Vec3& Position)
{
	if (!IsUsable(Position))
	{
		return NoId;
	}
	MapNode Node;
	Node.Position = Position;
	const NodeId Id = Nodes.Add(Node);
	if (Id != NoId)
	{
		const auto [Entry, bNew] = Columns.try_emplace(ColumnKey(ColumnOf(Position.X), ColumnOf(Position.Y)), SlotOf(Id));
		if (!bNew)
		{
			Nodes.Get(Id)->NextInColumn = Entry->second;
			Entry->second = SlotOf(Id);
		}
		QueueCover(SlotOf(Id));
		++ChokesSettled;
		QueueChokesAround(Position);
	}
	return Id;
}

bool TacticalMap::RemoveNode(NodeId Id)
{
	const MapNode* Node = Nodes.Get(Id);
	if (!Node)
	{
		return false;
	}
	const int Slot = SlotOf(Id);
	const Vec3 Position = Node->Position;
	ChokesSettled -= !Node->bChokePending;
	for (int I = 0; I < Node->LinkCount; ++I)
	{
		DropLink(*Nodes.At(Node->Links[I].Slot), Slot);
		QueueCover(Node->Links[I].Slot);
	}
	const auto Entry = Columns.find(ColumnKey(ColumnOf(Position.X), ColumnOf(Position.Y)));
	std::int32_t* Next = &Entry->second;
	while (*Next != Slot)
	{
		Next = &Nodes.At(*Next)->NextInColumn;
	}
	*Next = Node->NextInColumn;
	if (Entry->second == NoId)
	{
		Columns.erase(Entry);
	}
	Nodes.Remove(Id);
	QueueChokesAround(Position);
	return true;
}

bool TacticalMap::Link(NodeId A, NodeId B, double LengthAB, double LengthBA)
{
	MapNode* From = Nodes.Get(A);
	MapNode* To = Nodes.Get(B);
	LengthAB = LengthAB >= 0.0 ? LengthAB : Infinite; // also turns NaN into closed
	LengthBA = LengthBA >= 0.0 ? LengthBA : Infinite;
	if (!From || !To || A == B || (LengthAB == Infinite && LengthBA == Infinite))
	{
		return false;
	}
	MapLink* Forth = FindLink(*From, SlotOf(B));
	MapLink* Back = FindLink(*To, SlotOf(A));
	if (!Forth)
	{
		if (From->LinkCount == From->Links.size() || To->LinkCount == To->Links.size())
		{
			return false;
		}
		Forth = &From->Links[From->LinkCount++];
		Back = &To->Links[To->LinkCount++];
		QueueCover(SlotOf(A));
		QueueCover(SlotOf(B));
		QueueChokesAround((From->Position + To->Position) * 0.5);
	}
	*Forth = {SlotOf(B), LengthAB};
	*Back = {SlotOf(A), LengthBA};
	return true;
}

bool TacticalMap::Unlink(NodeId A, NodeId B)
{
	if (!IsLinked(A, B))
	{
		return false;
	}
	DropLink(*Nodes.Get(A), SlotOf(B));
	DropLink(*Nodes.Get(B), SlotOf(A));
	QueueCover(SlotOf(A));
	QueueCover(SlotOf(B));
	QueueChokesAround((Nodes.Get(A)->Position + Nodes.Get(B)->Position) * 0.5);
	return true;
}

bool TacticalMap::IsLinked(NodeId A, NodeId B) const
{
	const MapNode* Node = Nodes.Get(A);
	return Node && Nodes.Get(B) && FindLink(const_cast<MapNode&>(*Node), SlotOf(B));
}

NodeId TacticalMap::InColumn(int X, int Y, double Z, double Tolerance) const
{
	const auto Entry = Columns.find(ColumnKey(X, Y));
	NodeId Best = NoId;
	for (std::int32_t Slot = Entry == Columns.end() ? NoId : Entry->second; Slot != NoId; Slot = Nodes.At(Slot)->NextInColumn)
	{
		const double Off = std::fabs(Nodes.At(Slot)->Position.Z - Z);
		if (Off <= Tolerance)
		{
			Tolerance = Off;
			Best = Nodes.IdAt(Slot);
		}
	}
	return Best;
}

template <class Fn>
void TacticalMap::ForEachWithin(const Vec3& Center, double Radius, Fn&& Do) const
{
	const int Reach = int(std::ceil(std::min(Radius / Settings.Spacing, 100.0)));
	const int X = ColumnOf(Center.X);
	const int Y = ColumnOf(Center.Y);
	for (int DX = -Reach; DX <= Reach; ++DX)
	{
		for (int DY = -Reach; DY <= Reach; ++DY)
		{
			const auto Entry = Columns.find(ColumnKey(X + DX, Y + DY));
			for (std::int32_t Slot = Entry == Columns.end() ? NoId : Entry->second; Slot != NoId;)
			{
				const std::int32_t Next = Nodes.At(Slot)->NextInColumn;
				if (Distance(Nodes.At(Slot)->Position, Center) <= Radius)
				{
					Do(Slot);
				}
				Slot = Next;
			}
		}
	}
}

NodeId TacticalMap::Nearest(const Vec3& Position, double MaxDistance) const
{
	if (!IsUsable(Position))
	{
		return NoId;
	}
	NodeId Best = NoId;
	double BestDistance = Bound(MaxDistance, 0.0, Settings.Spacing * 100.0);
	// Look close by first: nearly every query is about someone standing on the graph.
	for (double Radius = Settings.Spacing; Best == NoId; Radius *= 3.0)
	{
		const double Reach = std::min(Radius, BestDistance);
		ForEachWithin(Position, Reach, [&](int Slot)
		{
			const double Off = Distance(Nodes.At(Slot)->Position, Position);
			if (Off <= BestDistance)
			{
				BestDistance = Off;
				Best = Nodes.IdAt(Slot);
			}
		});
		if (Reach < Radius)
		{
			break;
		}
	}
	return Best;
}

// ---------------------------------------------------------------- reading the ground

void TacticalMap::QueueCover(int Slot)
{
	MapNode& Node = *Nodes.At(Slot);
	if (!Node.bCoverPending)
	{
		Node.bCoverPending = true;
		CoverWork.push_back(Nodes.IdAt(Slot));
	}
	if (!Node.bVantagePending)
	{
		Node.bVantagePending = true;
		VantageWork.push_back(Nodes.IdAt(Slot));
	}
}

void TacticalMap::QueueChokesAround(const Vec3& Position)
{
	if (!ChokesSettled)
	{
		return; // typical while a map is being loaded
	}
	ForEachWithin(Position, Settings.ChokeRadius + Settings.Spacing, [&](int Slot)
	{
		MapNode& Node = *Nodes.At(Slot);
		if (!Node.bChokePending)
		{
			Node.bChokePending = true;
			--ChokesSettled;
			ChokeWork.push_back(Nodes.IdAt(Slot));
		}
	});
}

void TacticalMap::MarkChanged(const Vec3& Center, double Radius)
{
	if (!IsUsable(Center) || !(Radius >= 0.0))
	{
		return;
	}
	const double Reach = std::min(Radius, Settings.SightRange);
	ForEachWithin(Center, Reach + Settings.CoverReach + Settings.EyeHeight, [&](int Slot) { QueueCover(Slot); });
	if (Changes.size() < MaxChanges)
	{
		Changes.push_back({Center, Reach + Settings.EyeHeight, 0});
		return;
	}
	Changes.clear(); // half the building came down: start afresh
	std::fill(Sights.begin(), Sights.end(), SightEntry());
}

void TacticalMap::ForgetChanged()
{
	for (Change& Each : Changes)
	{
		for (const std::size_t End = std::min(Sights.size(), Each.Checked + ChecksPerChange); Each.Checked < End; ++Each.Checked)
		{
			SightEntry& Entry = Sights[Each.Checked];
			if (Entry.Key)
			{
				const MapNode* A = Nodes.Get(NodeId(Entry.Key >> 32));
				const MapNode* B = Nodes.Get(NodeId((Entry.Key >> 1) & 0x7FFFFFFF));
				if (!A || !B || DistanceToSegment(Each.Center, Raised(A->Position, Settings.CrouchHeight),
					Raised(B->Position, Settings.CrouchHeight)) <= Each.Reach)
				{
					Entry = {};
				}
			}
		}
	}
	std::erase_if(Changes, [&](const Change& Each) { return Each.Checked >= Sights.size(); });
}

void TacticalMap::Update(Tracer& Trace, int MaxNodes)
{
	ForgetChanged();
	for (int I = 0; I < MaxNodes && !ChokeWork.empty(); ++I)
	{
		const NodeId Id = ChokeWork.front();
		ChokeWork.pop_front();
		if (Nodes.Get(Id))
		{
			ReadChoke(Id);
		}
	}
	while (Trace.HasBudget() && !CoverWork.empty())
	{
		MapNode* Node = Nodes.Get(CoverWork.front());
		CoverWork.pop_front();
		if (Node)
		{
			ReadCover(*Node, Trace);
		}
	}
	while (Trace.HasBudget() && CoverWork.empty() && !VantageWork.empty())
	{
		const NodeId Id = VantageWork.front();
		VantageWork.pop_front();
		if (Nodes.Get(Id))
		{
			ReadVantage(Id, Trace);
		}
	}
	// Nobody says so when a barricade falls, so ask old questions again, a few at a time.
	for (int I = 0; I < ForgottenPerUpdate; ++I)
	{
		Sights[NextForgotten] = {};
		NextForgotten = (NextForgotten + 1) % Sights.size();
	}
	for (int I = 0; I < CheckedPerUpdate && Trace.HasBudget() && !Pending() && Nodes.Slots(); ++I)
	{
		NextChecked = (NextChecked + 1) % Nodes.Slots();
		if (MapNode* Node = Nodes.At(NextChecked))
		{
			ReadCover(*Node, Trace);
		}
	}
}

void TacticalMap::ReadCover(MapNode& Node, Tracer& Trace)
{
	Node.bCoverPending = false;
	Node.LowCover = Node.HighCover = 0;
	for (int Sector = 0; Sector < Sectors; ++Sector)
	{
		const Vec3 Direction = SectorDirection(Sector);
		bool bWalkable = false; // whoever can walk that way has nothing there to hide behind
		for (int I = 0; I < Node.LinkCount && !bWalkable; ++I)
		{
			const Vec3 Along = Flat(Nodes.At(Node.Links[I].Slot)->Position - Node.Position);
			bWalkable = Node.Links[I].Length < Length(Along) * 1.2 && Length(Along) >= Settings.CoverReach
				&& Dot(FlatDirection(Along), Direction) > 0.95;
		}
		if (bWalkable)
		{
			continue;
		}
		const Vec3 Low = Raised(Node.Position, Settings.CrouchHeight);
		const Vec3 High = Raised(Node.Position, Settings.EyeHeight);
		if (!Trace.IsClear(Low, Low + Direction * Settings.CoverReach))
		{
			Node.LowCover |= std::uint8_t(1u << Sector);
			if (!Trace.IsClear(High, High + Direction * Settings.CoverReach))
			{
				Node.HighCover |= std::uint8_t(1u << Sector);
			}
		}
	}
}

void TacticalMap::ReadChoke(NodeId Id)
{
	// A passage is worth holding when blocking it splits its surroundings into large parts.
	MapNode& Node = *Nodes.Get(Id);
	Node.bChokePending = false;
	++ChokesSettled;
	Node.Choke = 0.0f;
	Ball.clear();
	Flood(Id, Settings.ChokeRadius, [](int, const MapLink& Way) { return Way.Length; },
		[&](int Slot, double) { Ball.push_back(Slot); return false; });

	Part.Begin(Nodes.Slots());
	int GateSize = 0;
	int Outside = 0;
	for (const int Slot : Ball)
	{
		const bool bGate = Distance(Nodes.At(Slot)->Position, Node.Position) <= GateRadius * Settings.Spacing;
		Part.Set(Slot, bGate ? 1 : 0);
		GateSize += bGate;
		Outside += !bGate;
	}
	int Largest = 0;
	int Second = 0;
	for (const int First : Ball)
	{
		if (Part[First])
		{
			continue;
		}
		int Size = 0;
		Stack.assign(1, First);
		Part[First] = 1;
		while (!Stack.empty())
		{
			const MapNode& Here = *Nodes.At(Stack.back());
			Stack.pop_back();
			++Size;
			for (int I = 0; I < Here.LinkCount; ++I)
			{
				const int To = Here.Links[I].Slot;
				if (Part.Has(To) && !Part[To])
				{
					Part[To] = 1;
					Stack.push_back(To);
				}
			}
		}
		Second = std::max(Second, std::min(Largest, Size));
		Largest = std::max(Largest, Size);
	}
	if (Second >= 4)
	{
		const double Balance = 2.0 * Second / Outside;
		const double Narrow = Bound01((11.0 - GateSize) / 8.0); // one node wide: 3 in the gate; three wide: 9
		Node.Choke = float(Bound01(Balance) * (0.4 + 0.6 * Narrow));
	}
}

void TacticalMap::ReadVantage(NodeId Id, Tracer& Trace)
{
	MapNode& Node = *Nodes.Get(Id);
	Node.bVantagePending = false;
	Random Picks(std::uint64_t(ColumnOf(Node.Position.X)) * 7919u + std::uint64_t(ColumnOf(Node.Position.Y)));
	const double Reach = std::min(2500.0, Settings.SightRange);
	int Samples = 0;
	int Watched = 0;
	double Above = 0.0;
	for (int Try = 0; Try < 24 && Samples < 12; ++Try)
	{
		const double Angle = (Try + Picks.Unit()) * 2.3999632; // golden angle: spreads evenly for any count
		const double Range = Reach * std::sqrt(Picks.Range(0.03, 1.0));
		const Vec3 Spot = Node.Position + Vec3{std::cos(Angle), std::sin(Angle), 0.0} * Range;
		const NodeId Other = InColumn(ColumnOf(Spot.X), ColumnOf(Spot.Y), Node.Position.Z, 1000.0);
		if (Other != NoId && Other != Id)
		{
			++Samples;
			Above += Node.Position.Z - Nodes.Get(Other)->Position.Z;
			Watched += Sees(Id, Other, Stance::Stand, Trace) == Seen::Visible;
		}
	}
	if (Samples)
	{
		const double Trust = std::min(1.0, Samples / 6.0);
		Node.Vantage = float(0.75 * Trust * Watched / Samples + 0.25 * Bound01(Above / Samples / 300.0));
	}
}

double TacticalMap::CoverFrom(const MapNode& Node, const Vec3& Position) const
{
	const Vec3 Direction = Position - Node.Position;
	return 0.7 * Shield(Node.LowCover, Direction) + 0.3 * Shield(Node.HighCover, Direction);
}

std::vector<NodeId> TacticalMap::ChokePoints(const Vec3& Center, double Radius, int MaxCount) const
{
	std::vector<NodeId> Found;
	if (IsUsable(Center) && Radius > 0.0)
	{
		ForEachWithin(Center, Radius, [&](int Slot)
		{
			if (Nodes.At(Slot)->Choke >= 0.3f)
			{
				Found.push_back(Nodes.IdAt(Slot));
			}
		});
	}
	std::sort(Found.begin(), Found.end(), [&](NodeId A, NodeId B)
	{ return Nodes.Get(A)->Choke != Nodes.Get(B)->Choke ? Nodes.Get(A)->Choke > Nodes.Get(B)->Choke : A < B; });
	std::vector<NodeId> Best; // a corridor is one choke point, not one for each step along it
	for (const NodeId Id : Found)
	{
		if (int(Best.size()) >= MaxCount)
		{
			break;
		}
		if (std::none_of(Best.begin(), Best.end(), [&](NodeId Other)
			{ return Distance(Nodes.Get(Id)->Position, Nodes.Get(Other)->Position) < 4.0 * Settings.Spacing; }))
		{
			Best.push_back(Id);
		}
	}
	return Best;
}

Seen TacticalMap::Sees(NodeId From, NodeId To, Stance Target, Tracer& Trace)
{
	const MapNode* A = Nodes.Get(From);
	const MapNode* B = Nodes.Get(To);
	if (!A || !B)
	{
		return Seen::Hidden;
	}
	if (From == To)
	{
		return Seen::Visible;
	}
	if (Distance(A->Position, B->Position) > Settings.SightRange)
	{
		return Seen::Hidden;
	}
	if (Target == Stance::Stand && From > To)
	{
		std::swap(From, To); // eye to eye works both ways
		std::swap(A, B);
	}
	const std::uint64_t Key = (std::uint64_t(std::uint32_t(From)) << 32) | (std::uint64_t(std::uint32_t(To)) << 1)
		| std::uint64_t(Target);
	const std::uint64_t Hash = Random(Key).Next();
	SightEntry* Set = &Sights[(Hash & (SightSets - 1)) * SightWays];
	SightEntry* Use = nullptr;
	for (std::size_t Way = 0; Way < SightWays; ++Way)
	{
		if (Set[Way].Key == Key)
		{
			return Seen(Set[Way].Answer);
		}
		if (!Use && !Set[Way].Key)
		{
			Use = &Set[Way];
		}
	}
	if (!Trace.HasBudget())
	{
		return Seen::Unknown;
	}
	const bool bClear = Trace.IsClear(Raised(A->Position, Settings.EyeHeight),
		Raised(B->Position, Target == Stance::Stand ? Settings.EyeHeight : Settings.CrouchHeight));
	Use = Use ? Use : &Set[SightVictim++ % SightWays];
	*Use = {Key, std::uint8_t(bClear ? Seen::Visible : Seen::Hidden)};
	return bClear ? Seen::Visible : Seen::Hidden;
}

bool TacticalMap::Shows(NodeId From, NodeId To, Stance Target, Tracer& Trace, int& Guesses)
{
	const Seen Answer = Sees(From, To, Target, Trace);
	if (Answer != Seen::Unknown)
	{
		return Answer == Seen::Visible;
	}
	++Guesses;
	const MapNode& A = *Nodes.Get(From);
	const MapNode& B = *Nodes.Get(To);
	const std::uint8_t Bits = Target == Stance::Stand ? B.HighCover : B.LowCover;
	return Shield(Bits, A.Position - B.Position) < 0.5 && Shield(A.HighCover, B.Position - A.Position) < 0.5;
}

// ---------------------------------------------------------------- finding places

bool TacticalMap::IsNearTaken(const PlaceQuery& Query, const Vec3& Position) const
{
	return std::any_of(Query.Taken.begin(), Query.Taken.end(), [&](NodeId Id)
	{
		const MapNode* Node = Nodes.Get(Id);
		return Node && Distance(Node->Position, Position) < 0.9 * Settings.Spacing;
	});
}

double TacticalMap::Straying(const PlaceQuery& Query, const Vec3& Position)
{
	return Query.Cohesion > 0.0 ? Query.Cohesion * std::max(0.0, Distance(Position, Query.Rally) - 600.0) : 0.0;
}

/** Score gets a node, its id and the cost to reach it, and returns at least that cost, or Infinite to refuse the node. */
template <class ScoreFn>
Place TacticalMap::FindPlace(const PlaceQuery& Query, Tracer& Trace, ScoreFn&& Score)
{
	Place Best;
	if (!Nodes.Get(Query.From))
	{
		return Best;
	}
	const double Weight = Bound(Query.ExposureWeight, 0.0, 100.0);
	const double MaxCost = Bound(Query.MaxTravel, 0.0, 1.0e6) * (1.0 + 0.5 * Weight);
	Exposure.Begin(Nodes.Slots());
	const auto ExposureAt = [&](int Slot)
	{
		if (!Exposure.Has(Slot))
		{
			double Sum = 0.0;
			for (const Threat& Danger : Query.Threats)
			{
				Sum += Danger.Weight > 0.0 && Shows(Danger.Node, Nodes.IdAt(Slot), Stance::Stand, Trace, Best.Guesses)
					? Danger.Weight : 0.0;
			}
			Exposure.Set(Slot, std::min(Sum, 2.0));
		}
		return Exposure[Slot];
	};
	int Visited = 0;
	Flood(Query.From, MaxCost,
		[&](int, const MapLink& Way) { return Way.Length * (1.0 + (Weight > 0.0 ? Weight * ExposureAt(Way.Slot) : 0.0)); },
		[&](int Slot, double Cost)
		{
			if (Cost >= Best.Score || ++Visited > MaxNodesPerSearch)
			{
				return true;
			}
			const double Value = Score(*Nodes.At(Slot), Nodes.IdAt(Slot), Cost);
			if (Value < Best.Score)
			{
				Best.Score = Value;
				Best.Node = Nodes.IdAt(Slot);
			}
			return false;
		});
	if (Best.Node == NoId)
	{
		return Best;
	}
	for (std::int32_t Slot = SlotOf(Best.Node); Slot != NoId; Slot = Costs[Slot].From)
	{
		Best.Route.push_back(Nodes.IdAt(Slot));
	}
	std::reverse(Best.Route.begin(), Best.Route.end());
	for (std::size_t I = 0; I < Best.Route.size(); ++I)
	{
		const bool bExposed = ExposureAt(SlotOf(Best.Route[I])) >= 0.5;
		Best.LastHidden = bExposed ? Best.LastHidden : int(I);
		if (I > 0)
		{
			const double Step = Distance(Nodes.Get(Best.Route[I - 1])->Position, Nodes.Get(Best.Route[I])->Position);
			Best.Travel += Step;
			Best.Exposed += bExposed ? Step : 0.0;
		}
	}
	Best.Peek = Best.Node;
	return Best;
}

NodeId TacticalMap::PeekFrom(NodeId Id, NodeId Threat, Tracer& Trace, int& Guesses)
{
	const MapNode* Node = Nodes.Get(Id);
	if (!Node || Shows(Threat, Id, Stance::Stand, Trace, Guesses))
	{
		return Node ? Id : NoId;
	}
	for (int I = 0; I < Node->LinkCount; ++I)
	{
		const NodeId Side = Nodes.IdAt(Node->Links[I].Slot);
		if (Node->Links[I].Length < Infinite && Shows(Threat, Side, Stance::Stand, Trace, Guesses))
		{
			return Side;
		}
	}
	return NoId;
}

double TacticalMap::Risk(NodeId Where, std::span<const Threat> Threats, Tracer& Trace, int& Guesses)
{
	double Sum = 0.0;
	for (const Threat& Danger : Threats)
	{
		if (Shows(Danger.Node, Where, Stance::Stand, Trace, Guesses))
		{
			Sum += Bound01(Danger.Weight) * (Shows(Danger.Node, Where, Stance::Crouch, Trace, Guesses) ? 1.0 : 0.33);
		}
	}
	return Sum;
}

Place TacticalMap::FindCover(const PlaceQuery& Query, Tracer& Trace)
{
	if (Query.Threats.empty())
	{
		return {};
	}
	const Threat& Main = Query.Threats.front();
	int Guesses = 0;
	double Best = Infinite;
	Place Found = FindPlace(Query, Trace, [&](const MapNode& Node, NodeId Id, double Cost)
	{
		const double Range = Distance(Node.Position, Main.Position);
		const double Quality = CoverFrom(Node, Main.Position);
		if (Range < Query.MinRange || Range > Query.MaxRange || Quality < 0.35 || IsNearTaken(Query, Node.Position)
			|| Shows(Main.Node, Id, Stance::Crouch, Trace, Guesses))
		{
			return Infinite;
		}
		const double Penalty = 0.5 * std::fabs(Range - Query.BestRange) + 300.0 * (1.0 - Quality) + Straying(Query, Node.Position);
		if (Cost + Penalty >= Best)
		{
			return Infinite; // spares the traces below
		}
		const NodeId Peek = PeekFrom(Id, Main.Node, Trace, Guesses);
		const double Value = Peek == NoId ? Infinite : Cost + Penalty + 1000.0 * Risk(Peek, Query.Threats, Trace, Guesses);
		Best = std::min(Best, Value);
		return Value;
	});
	if (Found.IsFound())
	{
		Found.Peek = PeekFrom(Found.Node, Main.Node, Trace, Guesses);
	}
	Found.Guesses += Guesses;
	return Found;
}

Place TacticalMap::FindAttack(const PlaceQuery& Query, Tracer& Trace)
{
	if (Query.Threats.empty())
	{
		return {};
	}
	const Threat& Main = Query.Threats.front();
	int Guesses = 0;
	Place Found = FindPlace(Query, Trace, [&](const MapNode& Node, NodeId Id, double Cost)
	{
		const double Range = Distance(Node.Position, Main.Position);
		if (Range < Query.MinRange || Range > Query.MaxRange || IsNearTaken(Query, Node.Position)
			|| !Shows(Main.Node, Id, Stance::Stand, Trace, Guesses))
		{
			return Infinite;
		}
		return Cost + 0.5 * std::fabs(Range - Query.BestRange) + 400.0 * Risk(Id, Query.Threats, Trace, Guesses) + Straying(Query, Node.Position);
	});
	Found.Guesses += Guesses;
	return Found;
}

Place TacticalMap::FindFlank(const PlaceQuery& Query, const Vec3& Axis, int Side, Tracer& Trace)
{
	const Vec3 Front = FlatDirection(Axis);
	if (Query.Threats.empty() || Front == Vec3{})
	{
		return {};
	}
	const Threat& Main = Query.Threats.front();
	const MapNode* Target = Nodes.Get(Main.Node);
	int Guesses = 0;
	Place Found = FindPlace(Query, Trace, [&](const MapNode& Node, NodeId Id, double Cost)
	{
		const Vec3 Offset = Node.Position - Main.Position;
		const double Range = Length(Offset);
		const Vec3 Bearing = FlatDirection(Offset);
		if (Range < Query.MinRange || Range > Query.MaxRange || Dot(Bearing, Front) > 0.5
			|| (Side && CrossZ(Front, Bearing) * Side < 0.0) || IsNearTaken(Query, Node.Position)
			|| !Shows(Main.Node, Id, Stance::Stand, Trace, Guesses))
		{
			return Infinite;
		}
		// The point of a flank is that the target's cover does not help against it.
		const double TargetCover = Target ? CoverFrom(*Target, Node.Position) : 0.0;
		return Cost + 0.5 * std::fabs(Range - Query.BestRange) + 800.0 * TargetCover;
	});
	Found.Guesses += Guesses;
	return Found;
}

Place TacticalMap::FindRetreat(const PlaceQuery& Query, Tracer& Trace)
{
	int Guesses = 0;
	Place Found = FindPlace(Query, Trace, [&](const MapNode& Node, NodeId Id, double Cost)
	{
		double Penalty = Straying(Query, Node.Position);
		for (const Threat& Danger : Query.Threats)
		{
			Penalty += 2.0 * std::max(0.0, Query.BestRange - Distance(Node.Position, Danger.Position)) * Bound01(Danger.Weight);
			Penalty += Shows(Danger.Node, Id, Stance::Crouch, Trace, Guesses) ? 2500.0 * Bound01(Danger.Weight) : 0.0;
		}
		return IsNearTaken(Query, Node.Position) ? Infinite : Cost + Penalty;
	});
	Found.Guesses += Guesses;
	return Found;
}

Place TacticalMap::FindVantage(const PlaceQuery& Query, Tracer& Trace)
{
	int Guesses = 0;
	Place Found = FindPlace(Query, Trace, [&](const MapNode& Node, NodeId Id, double Cost)
	{
		double Penalty = 2000.0 * (1.0 - Node.Vantage) + Straying(Query, Node.Position);
		if (!Query.Threats.empty())
		{
			const Threat& Main = Query.Threats.front();
			const double Range = Distance(Node.Position, Main.Position);
			if (Range < Query.MinRange || Range > Query.MaxRange || !Shows(Main.Node, Id, Stance::Stand, Trace, Guesses))
			{
				return Infinite;
			}
			Penalty += 0.3 * std::fabs(Range - Query.BestRange) + 800.0 * (1.0 - CoverFrom(Node, Main.Position));
		}
		return IsNearTaken(Query, Node.Position) ? Infinite : Cost + Penalty;
	});
	Found.Guesses += Guesses;
	return Found;
}

Place TacticalMap::FindRing(const PlaceQuery& Query, Tracer& Trace)
{
	if (Query.Threats.empty())
	{
		return {};
	}
	const Threat& Main = Query.Threats.front();
	return FindPlace(Query, Trace, [&](const MapNode& Node, NodeId, double Cost)
	{
		const double Off = std::fabs(Distance(Node.Position, Main.Position) - Query.BestRange);
		if (Off > 0.35 * Query.BestRange + Settings.Spacing || IsNearTaken(Query, Node.Position))
		{
			return Infinite;
		}
		double Penalty = Off;
		const Vec3 Bearing = FlatDirection(Node.Position - Main.Position);
		for (const NodeId Id : Query.Taken)
		{
			if (const MapNode* Other = Nodes.Get(Id))
			{
				Penalty += 600.0 * std::max(0.0, Dot(Bearing, FlatDirection(Other->Position - Main.Position)));
			}
		}
		return Cost + Penalty;
	});
}

Place TacticalMap::FindRoute(const PlaceQuery& Query, NodeId To, Tracer& Trace)
{
	return FindPlace(Query, Trace, [&](const MapNode&, NodeId Id, double Cost) { return Id == To ? Cost : Infinite; });
}

Ambush TacticalMap::FindAmbush(const PlaceQuery& Query, int Count, Tracer& Trace)
{
	Ambush Best;
	const MapNode* Start = Nodes.Get(Query.From);
	if (!Start || Query.Threats.empty() || Count <= 0)
	{
		return Best;
	}
	PlaceQuery Way;
	Way.From = Query.From;
	Way.ExposureWeight = 0.0;
	Way.MaxTravel = 12000.0;
	const Place Coming = FindRoute(Way, Query.Threats.front().Node, Trace);
	struct Candidate { NodeId Id; double Cost; };
	std::vector<Candidate> Near;
	Flood(Query.From, Query.MaxTravel, [](int, const MapLink& Link) { return Link.Length; }, [&](int Slot, double Cost)
	{
		if (Nodes.At(Slot)->LowCover)
		{
			Near.push_back({Nodes.IdAt(Slot), Cost});
		}
		return int(Near.size()) >= 1000;
	});
	const auto Better = [](const Candidate& A, const Candidate& B) { return A.Cost != B.Cost ? A.Cost > B.Cost : A.Id < B.Id; };
	std::vector<Candidate> Ranked;
	std::vector<Threat> Watched(Query.Threats.begin(), Query.Threats.end());
	Watched.insert(Watched.begin(), Threat());
	std::vector<NodeId> Posts;
	double Walked = 0.0;
	double NextZone = 0.6 * Query.BestRange;
	for (std::size_t I = 1; I < Coming.Route.size() && NextZone < 2.5 * Query.BestRange; ++I)
	{
		const MapNode& Zone = *Nodes.Get(Coming.Route[I]);
		Walked += Distance(Nodes.Get(Coming.Route[I - 1])->Position, Zone.Position);
		if (Walked < NextZone && I + 1 < Coming.Route.size())
		{
			continue;
		}
		NextZone += 0.35 * Query.BestRange;
		const Vec3 Back = FlatDirection(Start->Position - Zone.Position);
		// A post is only of use to those who can be there before the enemy is.
		Ranked.clear();
		for (const Candidate& Each : Near)
		{
			const MapNode& Node = *Nodes.Get(Each.Id);
			const double Range = Distance(Node.Position, Zone.Position);
			const double Quality = CoverFrom(Node, Zone.Position);
			if (Each.Cost + Query.Spread < 0.9 * (Coming.Travel - Walked) && Range >= Query.MinRange && Range <= 1.3 * Query.BestRange && Quality >= 0.35 && Dot(Node.Position - Zone.Position, Back) > 0.0)
			{
				// Closer is better, for the shots and for those who have to walk there; so is cover to shoot over.
				Ranked.push_back({Each.Id, 1.0 + Quality + (Node.HighCover ? 0.0 : 1.0) - 0.4 * Range / Query.BestRange - Each.Cost / std::max(1.0, Query.MaxTravel)});
			}
		}
		std::sort(Ranked.begin(), Ranked.end(), Better);
		// Only the most promising are worth traces.
		std::size_t Good = 0;
		for (std::size_t J = 0; J < Ranked.size() && J < std::size_t(10 + 5 * Count); ++J)
		{
			const NodeId Id = Ranked[J].Id;
			const NodeId Peek = Shows(Coming.Route[I], Id, Stance::Crouch, Trace, Best.Guesses) ? NoId : PeekFrom(Id, Coming.Route[I], Trace, Best.Guesses);
			if (Peek != NoId)
			{
				Watched[0] = {Coming.Route[I], Zone.Position, 1.0};
				Ranked[Good++] = {Id, Ranked[J].Cost + 1.0 - Risk(Peek, Watched, Trace, Best.Guesses)};
			}
		}
		Ranked.resize(Good);
		std::sort(Ranked.begin(), Ranked.end(), Better);
		Posts.clear();
		double Score = 0.0;
		for (const Candidate& Each : Ranked)
		{
			const Vec3& Position = Nodes.Get(Each.Id)->Position;
			if (int(Posts.size()) < Count && std::none_of(Posts.begin(), Posts.end(), [&](NodeId Id)
				{ return Distance(Nodes.Get(Id)->Position, Position) < 0.9 * Settings.Spacing; }))
			{
				Posts.push_back(Each.Id);
				Score += std::max(0.0, Each.Cost);
			}
		}
		if (Score > Best.Score)
		{
			Best.Score = Score;
			Best.Zone = Coming.Route[I];
			Best.Posts = Posts;
		}
	}
	return Best;
}
}
