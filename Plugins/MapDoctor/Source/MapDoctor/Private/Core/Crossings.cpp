#include "Core/Examiner.h"

#include <map>

namespace reuse::mapdoctor
{
/**
 * Finds where one view of the floor (Believes) offers a way that another (Passes) denies.
 *
 * Ground is where both agree. Believes is followed from all ground at once into the spots where they
 * differ. Where the fronts of two pieces of ground meet there is a believed way between them. It is a
 * defect if going there by Passes costs more than Slack extra. Slack is what keeps the thin strips
 * along walls, where the views always differ a little, from being reported.
 */
template <class G, class P, class Q>
std::vector<Crossing> Examiner::FindCrossings(G IsGround, P Believes, Q Passes, bool bJumps, std::int32_t MaxCost, std::int32_t Slack)
{
	std::vector<std::int32_t> Ground;
	Groups Reach(Map.Num());
	for (std::int32_t I = 0; I < Map.Num(); ++I)
	{
		if (IsGround(I))
		{
			Ground.push_back(I);
		}
		for (const Link* L = Map.LinksBegin(I); L != Map.LinksEnd(I); ++L)
		{
			if (L->To > I && Passes(I, *L))
			{
				Reach.Join(I, L->To);
			}
		}
	}
	if (bJumps)
	{
		for (const Jump& One : Map.JumpsFrom)
		{
			const bool bBack = std::any_of(Map.JumpsFrom.begin(), Map.JumpsFrom.end(), [&One](const Jump& J) { return J.From == One.To && J.To == One.From; });
			if (bBack)
			{
				Reach.Join(One.From, One.To);
			}
		}
	}

	Search Front(Map);
	Front.Run(Ground, MaxCost, Search::Jumps::None, [&](std::int32_t From, const Link& L) { return !IsGround(L.To) && Believes(From, L); },
		[](std::int32_t) { return false; });

	using Meeting = Crossing::Meeting;
	std::vector<Meeting> Meetings;
	for (std::int32_t A = 0; A < Map.Num(); ++A)
	{
		if (!Front.Reached(A))
		{
			continue;
		}
		for (const Link* L = Map.LinksBegin(A); L != Map.LinksEnd(A); ++L)
		{
			const std::int32_t B = L->To;
			if (B <= A || !Front.Reached(B) || Front.Source(A) == Front.Source(B) || !Believes(A, *L)
				|| (IsGround(A) && IsGround(B) && Passes(A, *L)))
			{
				continue;
			}
			const std::int32_t Cost = Front.Cost(A) + Front.Cost(B) + (L->Has(LinkDiagonal) ? CostDiagonal : CostStraight);
			const bool bSwap = Front.Source(A) > Front.Source(B);
			const std::int32_t First = bSwap ? B : A, Second = bSwap ? A : B;
			Meetings.push_back({Front.Source(First), Front.Source(Second), First, Second, Cost});
		}
	}
	std::sort(Meetings.begin(), Meetings.end(), [](const Meeting& X, const Meeting& Y) {
		if (X.U != Y.U) { return X.U < Y.U; }
		if (X.V != Y.V) { return X.V < Y.V; }
		if (X.Cost != Y.Cost) { return X.Cost < Y.Cost; }
		return X.A != Y.A ? X.A < Y.A : X.B < Y.B;
	});

	std::vector<Meeting> Defects;
	Search Around(Map);
	for (std::size_t Begin = 0, End = 0; Begin < Meetings.size(); Begin = End)
	{
		const std::int32_t U = Meetings[Begin].U;
		std::int32_t Limit = -1;
		for (End = Begin; End < Meetings.size() && Meetings[End].U == U; ++End)
		{
			if (Reach.Find(U) == Reach.Find(Meetings[End].V))
			{
				Limit = std::max(Limit, Meetings[End].Cost + Slack);
			}
		}
		if (Limit >= 0)
		{
			std::int32_t Missing = 0;
			std::int32_t LastV = -1;
			for (std::size_t I = Begin; I < End; ++I)
			{
				Missing += Meetings[I].V != LastV;
				LastV = Meetings[I].V;
			}
			Around.Run({U}, Limit, bJumps ? Search::Jumps::Forward : Search::Jumps::None, Passes, [&](std::int32_t I) {
				const auto Found = std::lower_bound(Meetings.begin() + static_cast<std::ptrdiff_t>(Begin),
					Meetings.begin() + static_cast<std::ptrdiff_t>(End), I, [](const Meeting& M, std::int32_t V) { return M.V < V; });
				Missing -= Found != Meetings.begin() + static_cast<std::ptrdiff_t>(End) && Found->V == I;
				return Missing == 0;
			});
		}
		for (std::size_t I = Begin; I < End; ++I)
		{
			const Meeting& One = Meetings[I];
			if (Limit < 0 || !Around.Reached(One.V) || Around.Cost(One.V) > One.Cost + Slack)
			{
				Defects.push_back(One);
			}
		}
	}

	// Meetings next to each other are one defect.
	std::map<std::int32_t, std::int32_t> ByNode;
	Groups Joined(static_cast<std::int32_t>(Defects.size()));
	const auto Touch = [&](std::int32_t Node, std::int32_t Index) {
		const auto Other = ByNode.find(Node);
		if (Other != ByNode.end())
		{
			Joined.Join(Other->second, Index);
		}
	};
	for (std::int32_t I = 0; I < static_cast<std::int32_t>(Defects.size()); ++I)
	{
		for (const std::int32_t Node : {Defects[static_cast<std::size_t>(I)].A, Defects[static_cast<std::size_t>(I)].B})
		{
			for (const Link* L = Map.LinksBegin(Node); L != Map.LinksEnd(Node); ++L)
			{
				Touch(L->To, I);
				for (const Link* M = Map.LinksBegin(L->To); M != Map.LinksEnd(L->To); ++M)
				{
					Touch(M->To, I);
				}
			}
			Touch(Node, I);
			ByNode[Node] = I;
		}
	}
	std::map<std::int32_t, Crossing> Ways;
	for (std::int32_t I = 0; I < static_cast<std::int32_t>(Defects.size()); ++I)
	{
		Ways[Joined.Find(I)].Meetings.push_back(Defects[static_cast<std::size_t>(I)]);
	}
	std::vector<Crossing> All;
	for (auto& [Root, Way] : Ways)
	{
		Vec Center;
		const auto MiddleOf = [this](const Meeting& M) { return (Map.Position(M.A) + Map.Position(M.B)) * 0.5; };
		for (const Meeting& One : Way.Meetings)
		{
			Center = Center + MiddleOf(One) * (1.0 / static_cast<double>(Way.Meetings.size()));
		}
		Way.Middle = *std::min_element(Way.Meetings.begin(), Way.Meetings.end(), [&](const Meeting& X, const Meeting& Y) {
			return Distance(MiddleOf(X), Center) + 1e-6 < Distance(MiddleOf(Y), Center);
		});
		for (std::int32_t I = Way.Middle.A;; I = Front.Previous(I))
		{
			Way.Path.push_back(I);
			if (I == Way.Middle.U)
			{
				break;
			}
		}
		std::reverse(Way.Path.begin(), Way.Path.end());
		for (std::int32_t I = Way.Middle.B;; I = Front.Previous(I))
		{
			Way.Path.push_back(I);
			if (I == Way.Middle.V)
			{
				break;
			}
		}
		All.push_back(std::move(Way));
	}
	return All;
}

void Examiner::AddCrossing(const Crossing& Way, Lead::Kind Is)
{
	std::vector<std::int32_t> Where;
	for (const Crossing::Meeting& One : Way.Meetings)
	{
		Where.push_back(One.A);
		Where.push_back(One.B);
	}
	const Vec Position = (Map.Position(Way.Middle.A) + Map.Position(Way.Middle.B)) * 0.5;
	Lead& One = AddLead(Cause::UnexplainedStop, Position, Where);
	One.Is = Is;
	One.U = Way.Middle.U;
	One.V = Way.Middle.V;
	One.Cost = Way.Middle.Cost;
	if (Is == Lead::Kind::Blocks)
	{
		for (const std::int32_t I : Where)
		{
			Blocker[static_cast<std::size_t>(I)] = static_cast<std::int32_t>(Leads.size()) - 1;
		}
	}
}

/** On free floor a capsule brushes against the edge of something beside it, and slides past. */
bool Examiner::IsBrush(const std::vector<std::int32_t>& Path) const
{
	if (std::all_of(Path.begin(), Path.end(), [this](std::int32_t I) { return Map[I].Fits(); }))
	{
		return true;
	}
	Vec Narrowest;
	return std::all_of(Path.begin(), Path.end(), [this](std::int32_t I) { return Map[I].Fits() || MeasureFit(World, Map.Position(I), Map.Roomy, Map.Cell).Radius >= Map.Roomy.Radius; })
		&& PassingRadius(World, LineOf(Path), Map.Roomy) > 3
		&& NarrowestAlong(World, LineOf(Path), Map.Character, Narrowest) >= 2 * Map.Character.Radius + Margin;
}

/** The navmesh leads through places where the character does not fit. */
void Examiner::FindBlockedWays()
{
	const auto OnNav = [](std::int32_t, const Link& L) { return L.Has(LinkNav); };
	// At the foot of a ledge a capsule rests on its edge once it got up there elsewhere, but it cannot walk in from the floor.
	const auto IsGround = [this](std::int32_t I) {
		return Map[I].OnNav() && Map[I].Fits() && !Map[I].IsPerched(Map.Character.StepHeight) && bMatters[static_cast<std::size_t>(I)];
	};
	const auto BodyPasses = [](std::int32_t, const Link& L) { return L.Has(LinkBodyBoth); };
	std::vector<std::uint8_t> bHandled(static_cast<std::size_t>(Map.Num()), 0);
	// Characters slide round the corners that a navmesh cuts, which are shorter detours than this.
	constexpr double MinObstacleDetour = 100;
	for (const Crossing& Way : FindCrossings(IsGround, OnNav, BodyPasses, false, Map.CmToCost(10000), Map.CmToCost(MinObstacleDetour)))
	{
		const auto [Low, High] = std::minmax_element(Way.Path.begin(), Way.Path.end(), [this](std::int32_t A, std::int32_t B) { return Map[A].Z < Map[B].Z; });
		if (Map[*High].Z - Map[*Low].Z <= 5 && IsBrush(Way.Path))
		{
			continue;
		}
		AddCrossing(Way, Lead::Kind::Blocks);
		ExplainBlocked(Leads.back().Found, Way.Path);
		for (const Crossing::Meeting& One : Way.Meetings)
		{
			bHandled[static_cast<std::size_t>(One.A)] = bHandled[static_cast<std::size_t>(One.B)] = 1;
		}
	}
	FindBlockedPockets(bHandled);
}

/** Navmesh deep inside places where the character does not fit, though it leads nowhere. */
void Examiner::FindBlockedPockets(const std::vector<std::uint8_t>& Handled)
{
	std::vector<std::int32_t> Ground;
	for (std::int32_t I = 0; I < Map.Num(); ++I)
	{
		if (Map[I].OnNav() && Map[I].Fits())
		{
			Ground.push_back(I);
		}
	}
	Search Depth(Map);
	Depth.Run(Ground, INT32_MAX, Search::Jumps::None, [](std::int32_t, const Link& L) { return L.Has(LinkNav); }, [](std::int32_t) { return false; });
	std::vector<std::uint8_t> bDeep(static_cast<std::size_t>(Map.Num()), 0);
	for (std::int32_t I = 0; I < Map.Num(); ++I)
	{
		bDeep[static_cast<std::size_t>(I)] = Map[I].OnNav() && (!Depth.Reached(I) || Map.CostToCm(Depth.Cost(I)) > 100);
	}
	for (const std::vector<std::int32_t>& Region : Regions(bDeep))
	{
		if (AreaOf(Region) < 1
			|| std::any_of(Region.begin(), Region.end(), [&](std::int32_t I) { return Handled[static_cast<std::size_t>(I)] != 0; }))
		{
			continue;
		}
		// Walk in from the edge to the sample that is easiest to reach.
		const std::int32_t Mouth = *std::min_element(Region.begin(), Region.end(), [&](std::int32_t A, std::int32_t B) {
			const auto CostOf = [&](std::int32_t I) { return Depth.Reached(I) ? Depth.Cost(I) : INT32_MAX; };
			return CostOf(A) < CostOf(B);
		});
		std::vector<std::int32_t> Path{Mouth};
		while (Depth.Reached(Path.back()) && Depth.Previous(Path.back()) != Path.back())
		{
			Path.push_back(Depth.Previous(Path.back()));
		}
		std::reverse(Path.begin(), Path.end());
		Lead& One = AddLead(Cause::UnexplainedStop, Map.Position(Mouth), Region);
		One.Is = Lead::Kind::Blocks;
		One.U = Path.front();
		One.V = Mouth;
		for (const std::int32_t I : Region)
		{
			Blocker[static_cast<std::size_t>(I)] = static_cast<std::int32_t>(Leads.size()) - 1;
		}
		ExplainBlocked(Leads.back().Found, Path);
	}
}

/** The character could walk somewhere that the navmesh does not connect. */
void Examiner::FindMissingWays()
{
	const auto IsGround = [this](std::int32_t I) { return Map[I].OnNav() && Map[I].Fits() && bMatters[static_cast<std::size_t>(I)]; };
	const auto BodyWalks = [this](std::int32_t From, const Link& L) { return L.Has(LinkBodyBoth) && !OnLedge(From) && !OnLedge(L.To); };
	const auto OnNav = [](std::int32_t, const Link& L) { return L.Has(LinkNav); };
	for (const Crossing& Way : FindCrossings(IsGround, BodyWalks, OnNav, true, Map.CmToCost(3000), Map.CmToCost(std::max(Options.MinDetour, 0.0))))
	{
		AddCrossing(Way, Lead::Kind::Missing);
		ExplainMissing(Leads.back().Found, Way.Path);
	}
}

/** An opening that looks passable is closed by collision, or stairs have steps that are too high. */
void Examiner::FindClosedOpenings()
{
	const auto IsGround = [this](std::int32_t I) { return Map[I].OnNav() && Map[I].Fits() && bMatters[static_cast<std::size_t>(I)]; };
	const auto LooksOpen = [this](std::int32_t From, const Link& L) { return L.Has(LinkSight) && !OnLedge(From) && !OnLedge(L.To); };
	const auto BodyPasses = [](std::int32_t, const Link& L) { return L.Has(LinkBodyBoth); };
	const double Detour = std::min(std::max(Options.MinDetour, 0.0), 300.0);
	for (const Crossing& Way : FindCrossings(IsGround, LooksOpen, BodyPasses, false, Map.CmToCost(3000), Map.CmToCost(Detour)))
	{
		// Where the navmesh leads through as well, the blocked way has been reported already.
		const bool bKnown = std::any_of(Leads.begin(), Leads.end(), [&](const Lead& One) {
			return One.Is == Lead::Kind::Blocks && std::any_of(One.Found.Spots.begin(), One.Found.Spots.end(), [&](const Vec& Spot) {
				return std::any_of(Way.Path.begin(), Way.Path.end(), [&](std::int32_t I) { return Distance(Spot, Map.Position(I)) < 75; });
			});
		});
		const auto [Low, High] = std::minmax_element(Way.Path.begin(), Way.Path.end(), [this](std::int32_t A, std::int32_t B) { return Map[A].Z < Map[B].Z; });
		// Levels, not changes of height: a way along the edge of a platform goes up and down between the same two.
		std::vector<double> Heights;
		for (const std::int32_t I : Way.Path)
		{
			Heights.push_back(Map[I].Z);
		}
		std::sort(Heights.begin(), Heights.end());
		int Levels = 1;
		for (std::size_t I = 1; I < Heights.size(); ++I)
		{
			Levels += Heights[I] - Heights[I - 1] > SharpRise;
		}
		// One ledge is no stair, and two between places that are connected elsewhere are mostly the side of good stairs.
		const bool bApart = Piece[static_cast<std::size_t>(Way.Middle.U)] != Piece[static_cast<std::size_t>(Way.Middle.V)];
		const int Rises = std::min(Levels - 1, StepsAlong(Way.Path, 150).Count);
		const bool bStairs = Rises >= 3 || (Rises == 2 && bApart && !WalksDown(World, Map.Position(*High), Map[*Low].Z, Map.Character.StepHeight + 1));
		const bool bReal = IsRise(Way.Path) ? bStairs : UnseenObject(LineOf(Way.Path)) >= 0;
		if (!bKnown && bReal)
		{
			AddCrossing(Way, Lead::Kind::Missing);
			Lead& One = Leads.back();
			ExplainClosed(One.Found, Way.Path);
			constexpr double WidestOpening = 1000;
			if (One.Found.Why == Cause::InvisibleWall && Length2D(One.Found.High - One.Found.Low) > WidestOpening)
			{
				// Nobody forgets a wall this long. It is the edge of the playable area.
				One.Is = Lead::Kind::Other;
				One.Found.Level = Severity::Minor;
				One.Found.Fix = Format("Nothing to do if %s marks the edge of the playable area. If not, delete it.", One.Found.Object.c_str());
			}
		}
	}
}
}
