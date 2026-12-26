#include "Core/WalkSampler.h"

namespace reuse::tacticalai
{
WalkSampler::WalkSampler(const SamplerSettings& InSettings) : Settings(InSettings)
{
	const SamplerSettings Defaults;
	Settings.Radius = Settings.Radius > 0.0 ? std::min(Settings.Radius, 1.0e6) : Defaults.Radius;
	Settings.MaxRise = Settings.MaxRise > 0.0 ? Settings.MaxRise : Defaults.MaxRise;
	Settings.FloorGap = Settings.FloorGap > 0.0 ? Settings.FloorGap : Defaults.FloorGap;
	Settings.MaxNodes = std::max(1, Settings.MaxNodes);
}

bool WalkSampler::IsWanted(const Vec3& Position) const
{
	return std::any_of(Seeds.begin(), Seeds.end(),
		[&](const Vec3& Seed) { return Distance(Seed, Position) <= Settings.Radius; });
}

WalkSampler::Mark& WalkSampler::MarkOf(NodeId Id)
{
	const std::size_t Slot = std::size_t(Pool<MapNode>::SlotOf(Id));
	if (Marks.size() <= Slot)
	{
		Marks.resize(Slot + 1);
	}
	if (Marks[Slot].Id != Id)
	{
		Marks[Slot] = {Id, 0};
	}
	return Marks[Slot];
}

NodeId WalkSampler::PlaceNode(TacticalMap& Map, GroundQuery& Ground, int X, int Y, double Z)
{
	const double Spacing = Map.GetSettings().Spacing;
	Vec3 Found;
	++Asked;
	// Slightly less than half a cell, so that the point stays in its own column.
	if (!Ground.Project({X * Spacing, Y * Spacing, Z}, 0.49 * Spacing, Settings.MaxRise, Found) || !IsUsable(Found)
		|| Map.ColumnOf(Found.X) != X || Map.ColumnOf(Found.Y) != Y)
	{
		return NoId;
	}
	const NodeId Known = Map.InColumn(X, Y, Found.Z, Settings.FloorGap);
	if (Known != NoId || Map.All().Num() >= Settings.MaxNodes || !IsWanted(Found))
	{
		return Known;
	}
	const NodeId Id = Map.AddNode(Found);
	if (Id != NoId)
	{
		Fresh.push_back(Id);
	}
	return Id;
}

void WalkSampler::Connect(TacticalMap& Map, GroundQuery& Ground, NodeId A, NodeId B)
{
	Asked += 1;
	const Vec3 From = Map.Find(A)->Position;
	const Vec3 To = Map.Find(B)->Position;
	const double Walk = Ground.WalkDistance(From, To);
	if (Walk >= 0.0 && Walk <= 2.0 * Distance(From, To) + Map.GetSettings().Spacing)
	{
		Map.Link(A, B, Walk, Walk);
	}
	else
	{
		Map.Unlink(A, B);
	}
}

void WalkSampler::Visit(TacticalMap& Map, GroundQuery& Ground, NodeId Id)
{
	const Vec3 Position = Map.Find(Id)->Position;
	Vec3 Found;
	++Asked;
	if (!IsWanted(Position) || !Ground.Project(Position, 0.25 * Map.GetSettings().Spacing, 0.5 * Settings.FloorGap, Found))
	{
		Map.RemoveNode(Id); // out of reach, or the ground is gone
		return;
	}
	const std::uint64_t Before = MarkOf(Id).VisitedAt;
	MarkOf(Id).VisitedAt = ++Visits;
	const int X = Map.ColumnOf(Position.X);
	const int Y = Map.ColumnOf(Position.Y);
	for (int DX = -1; DX <= 1; ++DX)
	{
		for (int DY = -1; DY <= 1; ++DY)
		{
			if (DX == 0 && DY == 0)
			{
				continue;
			}
			NodeId Other = Map.InColumn(X + DX, Y + DY, Position.Z, Settings.MaxRise);
			if (Other != NoId && MarkOf(Other).VisitedAt > Before)
			{
				continue; // it has already looked at the way between us since my last visit
			}
			Other = Other != NoId ? Other : PlaceNode(Map, Ground, X + DX, Y + DY, Position.Z);
			if (Other != NoId)
			{
				Connect(Map, Ground, Id, Other);
			}
		}
	}
}

void WalkSampler::Update(TacticalMap& Map, GroundQuery& Ground, int Budget)
{
	Asked = 0;
	if (!Seeds.empty() && Budget > 0)
	{
		const Vec3& Seed = Seeds[std::size_t(NextSeed++) % Seeds.size()];
		if (IsUsable(Seed) && Map.InColumn(Map.ColumnOf(Seed.X), Map.ColumnOf(Seed.Y), Seed.Z, Settings.MaxRise) == NoId)
		{
			PlaceNode(Map, Ground, Map.ColumnOf(Seed.X), Map.ColumnOf(Seed.Y), Seed.Z);
		}
		NextSeed = NextSeed % int(Seeds.size());
	}
	while (Asked < Budget && !Fresh.empty())
	{
		const NodeId Id = Fresh.front();
		Fresh.pop_front();
		if (Map.Find(Id))
		{
			Visit(Map, Ground, Id);
		}
	}
	for (int Looked = 0; Asked < Budget && Looked < Map.All().Slots(); ++Looked)
	{
		NextSlot = NextSlot + 1 < Map.All().Slots() ? NextSlot + 1 : 0;
		if (Map.All().At(NextSlot))
		{
			Visit(Map, Ground, Map.All().IdAt(NextSlot));
		}
	}
}
}
