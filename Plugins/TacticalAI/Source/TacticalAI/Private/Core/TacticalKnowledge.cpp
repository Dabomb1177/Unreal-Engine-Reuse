#include "Core/TacticalKnowledge.h"

namespace reuse::tacticalai
{
const Belief* Knowledge::Find(EnemyId Enemy) const
{
	for (const Belief& Known : Beliefs)
	{
		if (Known.Enemy == Enemy)
		{
			return &Known;
		}
	}
	return nullptr;
}

bool Knowledge::Forget(EnemyId Enemy)
{
	return std::erase_if(Beliefs, [&](const Belief& Known) { return Known.Enemy == Enemy; }) > 0;
}

void Knowledge::LoseSight(EnemyId Enemy)
{
	Belief* Known = Find(Enemy);
	if (Known && Known->bVisible)
	{
		Known->bVisible = false;
	}
}

void Knowledge::Observe(const Evidence& News, const TacticalMap& Map, const KnowledgeSettings& Settings, KnowledgeScratch& Scratch)
{
	if (News.Enemy < 0 || !IsUsable(News.Position) || !(News.Confidence > 0.0))
	{
		return;
	}
	Belief* Known = Find(News.Enemy);
	if (Known && (News.Time < Known->ObservedAt || (Known->bVisible && News.How != Source::Sight)))
	{
		return; // old news
	}
	if (!Known)
	{
		if (int(Beliefs.size()) >= std::max(1, Settings.MaxEnemies))
		{
			const auto Weakest = std::min_element(Beliefs.begin(), Beliefs.end(),
				[](const Belief& A, const Belief& B) { return A.Confidence < B.Confidence; });
			if (Weakest->Confidence >= News.Confidence)
			{
				return;
			}
			Beliefs.erase(Weakest);
		}
		Known = &Beliefs.emplace_back();
		Known->Enemy = News.Enemy;
	}
	const double Confidence = Bound01(News.Confidence);
	const double Error = News.Error > 0.0 ? Bound(News.Error, Map.GetSettings().Spacing, 3000.0) : 0.0;
	const Vec3 Velocity = IsUsable(News.Velocity) ? News.Velocity : Vec3{};
	const NodeId Node = Map.Nearest(News.Position, 6.0 * Map.GetSettings().Spacing);
	const bool bSeen = News.How == Source::Sight;

	// Vague news about an enemy whose whereabouts are roughly known: keep the possible places that fit it.
	float Kept = 0.0f;
	if (Error > 0.0 && !Known->Cells.empty())
	{
		for (BeliefCell& Cell : Known->Cells)
		{
			const MapNode* Spot = Map.Find(Cell.Node);
			const double Off = Spot ? Distance(Spot->Position, News.Position) / Error : Infinite;
			Cell.Mass *= float(std::exp(-0.5 * Off * Off));
			Kept += Cell.Mass;
		}
	}
	if (Kept < 0.05f)
	{
		Known->Cells.clear();
		if (Error > 0.0)
		{
			Map.Flood(Node, 2.0 * Error, [](int, const MapLink& Way) { return Way.Length; }, [&](int Slot, double)
			{
				const double Off = Distance(Map.All().At(Slot)->Position, News.Position) / Error;
				Known->Cells.push_back({Map.All().IdAt(Slot), float(std::exp(-0.5 * Off * Off))});
				return int(Known->Cells.size()) >= Settings.MaxCells;
			});
		}
		else if (Node != NoId)
		{
			Known->Cells.push_back({Node, 1.0f});
		}
	}
	float Total = 0.0f;
	const BeliefCell* Likeliest = nullptr;
	for (const BeliefCell& Cell : Known->Cells)
	{
		Total += Cell.Mass;
		Likeliest = !Likeliest || Cell.Mass > Likeliest->Mass ? &Cell : Likeliest;
	}
	for (BeliefCell& Cell : Known->Cells)
	{
		Cell.Mass /= Total;
	}
	// Independent hints add up; a clear sighting is certain.
	Known->Confidence = bSeen ? Confidence : 1.0 - (1.0 - Confidence) * (1.0 - Known->Confidence);
	Known->ObservedAt = News.Time;
	Known->SpreadAt = News.Time;
	Known->How = News.How;
	Known->bVisible = bSeen;
	Known->bUnchecked = true;
	Known->Velocity = Velocity;
	Known->Position = News.Position;
	if (bSeen)
	{
		Known->SeenAt = News.Time;
		Known->Uncertainty = 0.0;
	}
	else
	{
		Known->Uncertainty = Error;
		Known->Position = Likeliest && Map.Find(Likeliest->Node) ? Map.Find(Likeliest->Node)->Position : News.Position;
		Estimate(*Known, Map);
	}
	Scratch.Next.clear();
}

void Knowledge::Update(double Now, double Elapsed, const TacticalMap& Map, const KnowledgeSettings& Settings, KnowledgeScratch& Scratch)
{
	const double Step = Map.GetSettings().Spacing / Bound(Settings.EnemySpeed, 1.0, 1.0e5);
	const double Fade = std::exp(-Bound(Elapsed, 0.0, 10.0) / std::max(0.1, Settings.Memory));
	for (Belief& Known : Beliefs)
	{
		if (Known.bVisible)
		{
			continue;
		}
		Known.Confidence *= Fade;
		int Steps = 0;
		while (Known.SpreadAt + Step <= Now)
		{
			Known.SpreadAt = ++Steps > 6 ? Now : Known.SpreadAt + Step; // after a long pause, do not catch up on all of it
			Spread(Known, Known.SpreadAt - Known.ObservedAt, Map, Settings, Scratch);
		}
		if (Steps)
		{
			Estimate(Known, Map);
		}
	}
	std::erase_if(Beliefs, [&](const Belief& Known) { return Known.Confidence < Settings.Forget; });
}

void Knowledge::Spread(Belief& Known, double Age, const TacticalMap& Map, const KnowledgeSettings& Settings, KnowledgeScratch& Scratch)
{
	const double Speed = Length(Flat(Known.Velocity));
	const Vec3 Heading = FlatDirection(Known.Velocity);
	// Someone last seen running probably kept going, at first.
	const double Momentum = std::min(1.0, Speed / 300.0) * std::exp(-std::max(0.0, Age) / 2.0);
	const double Drive = 8.0 * Momentum;
	const float Stay = float(0.35 * (1.0 - 0.8 * Momentum));

	std::vector<BeliefCell>& Next = Scratch.Next;
	MarkSet<std::int32_t>& Index = Scratch.Index;
	Next.clear();
	Index.Begin(Map.All().Slots());
	const auto Give = [&](int Slot, float Mass)
	{
		if (!Index.Has(Slot))
		{
			Index.Set(Slot, std::int32_t(Next.size()));
			Next.push_back({Map.All().IdAt(Slot), 0.0f});
		}
		Next[std::size_t(Index[Slot])].Mass += Mass;
	};
	for (const BeliefCell& Cell : Known.Cells)
	{
		const MapNode* Node = Map.Find(Cell.Node);
		if (!Node)
		{
			continue; // the ground there is gone
		}
		std::array<float, 10> Share{};
		float Total = 0.0f;
		for (int I = 0; I < Node->LinkCount; ++I)
		{
			if (Node->Links[I].Length < Infinite)
			{
				const double Ahead = Drive < 0.02 ? 0.0
					: std::max(0.0, Dot(FlatDirection(Map.All().At(Node->Links[I].Slot)->Position - Node->Position), Heading));
				Share[I] = float((1.0 + Drive * Ahead) * Map.GetSettings().Spacing / std::max(1.0, Node->Links[I].Length));
				Total += Share[I];
			}
		}
		const int Slot = Pool<MapNode>::SlotOf(Cell.Node);
		Give(Slot, Total > 0.0f ? Cell.Mass * Stay : Cell.Mass);
		for (int I = 0; I < Node->LinkCount && Total > 0.0f; ++I)
		{
			if (Share[I] > 0.0f)
			{
				Give(Node->Links[I].Slot, Cell.Mass * (1.0f - Stay) * Share[I] / Total);
			}
		}
	}
	const std::size_t Limit = std::size_t(std::max(1, Settings.MaxCells));
	if (Next.size() > Limit)
	{
		std::nth_element(Next.begin(), Next.begin() + std::ptrdiff_t(Limit), Next.end(), [](const BeliefCell& A, const BeliefCell& B)
		{ return A.Mass != B.Mass ? A.Mass > B.Mass : A.Node < B.Node; });
		Next.resize(Limit);
	}
	float Total = 0.0f;
	for (const BeliefCell& Cell : Next)
	{
		Total += Cell.Mass;
	}
	Known.Cells.clear();
	for (const BeliefCell& Cell : Next)
	{
		if (Cell.Mass > 1.0e-5f * Total) // the rest costs time and changes nothing
		{
			Known.Cells.push_back({Cell.Node, Cell.Mass / Total});
		}
	}
	Known.bUnchecked = true;
}

void Knowledge::Renormalize(Belief& Known, const TacticalMap& Map)
{
	double Left = 0.0;
	for (const BeliefCell& Cell : Known.Cells)
	{
		Left += Cell.Mass;
	}
	Left = Bound01(Left);
	// Bayes: either it is in one of these places and was missed, or it is somewhere else entirely.
	Known.Confidence = Known.Confidence * Left / std::max(1.0e-9, Known.Confidence * Left + (1.0 - Known.Confidence));
	std::erase_if(Known.Cells, [](const BeliefCell& Cell) { return !(Cell.Mass > 1.0e-7f); });
	for (BeliefCell& Cell : Known.Cells)
	{
		Cell.Mass = float(Cell.Mass / Left);
	}
	Estimate(Known, Map);
}

void Knowledge::Estimate(Belief& Known, const TacticalMap& Map)
{
	if (Known.Cells.empty())
	{
		return; // off the map: nothing better than the last report
	}
	const NodeId Held = Map.Nearest(Known.Position, Map.GetSettings().Spacing);
	float HeldMass = 0.0f;
	const BeliefCell* Best = nullptr;
	for (const BeliefCell& Cell : Known.Cells)
	{
		HeldMass = Cell.Node == Held ? Cell.Mass : HeldMass;
		Best = !Best || Cell.Mass > Best->Mass ? &Cell : Best;
	}
	// Move the guess only for a clearly better one, so that agents do not chase noise.
	if (Best && Best->Mass > 1.3f * HeldMass && Map.Find(Best->Node))
	{
		Known.Position = Map.Find(Best->Node)->Position;
	}
	double Spread = 0.0;
	for (const BeliefCell& Cell : Known.Cells)
	{
		if (const MapNode* Node = Map.Find(Cell.Node))
		{
			const Vec3 Off = Node->Position - Known.Position;
			Spread += Cell.Mass * Dot(Off, Off);
		}
	}
	Known.Uncertainty = std::sqrt(Spread);
}
}
