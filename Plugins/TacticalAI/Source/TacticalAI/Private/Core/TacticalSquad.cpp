#include "Core/TacticalSquad.h"

#include <algorithm>

namespace reuse::tacticalai
{
namespace
{
constexpr double Unthinkable = 1.0e7;
constexpr double KeepRoleBonus = 500.0; // in cm of extra walking a change of roles must save
}

std::vector<int> SolveAssignment(int Rows, int Columns, std::span<const double> Costs)
{
	if (Rows <= 0 || Columns < Rows || Costs.size() < std::size_t(Rows) * std::size_t(Columns))
	{
		return {};
	}
	const std::size_t N = std::size_t(Rows);
	const std::size_t M = std::size_t(Columns);
	const auto Cost = [&](std::size_t Row, std::size_t Column)
	{
		const double Value = Costs[(Row - 1) * M + Column - 1];
		return std::isfinite(Value) ? Bound(Value, -Unthinkable, Unthinkable) : Unthinkable;
	};
	// Potentials for rows and columns; index 0 is a sentinel.
	std::vector<double> RowPotential(N + 1), ColumnPotential(M + 1), Slack(M + 1);
	std::vector<std::size_t> RowOf(M + 1), Previous(M + 1);
	std::vector<char> bUsed(M + 1);
	for (std::size_t Row = 1; Row <= N; ++Row)
	{
		RowOf[0] = Row;
		std::size_t Column = 0;
		std::fill(Slack.begin(), Slack.end(), Infinite);
		std::fill(bUsed.begin(), bUsed.end(), char(0));
		do
		{
			bUsed[Column] = 1;
			const std::size_t Current = RowOf[Column];
			double Delta = Infinite;
			std::size_t Next = 0;
			for (std::size_t J = 1; J <= M; ++J)
			{
				if (!bUsed[J])
				{
					const double Reduced = Cost(Current, J) - RowPotential[Current] - ColumnPotential[J];
					if (Reduced < Slack[J])
					{
						Slack[J] = Reduced;
						Previous[J] = Column;
					}
					if (Slack[J] < Delta)
					{
						Delta = Slack[J];
						Next = J;
					}
				}
			}
			for (std::size_t J = 0; J <= M; ++J)
			{
				if (bUsed[J])
				{
					RowPotential[RowOf[J]] += Delta;
					ColumnPotential[J] -= Delta;
				}
				else
				{
					Slack[J] -= Delta;
				}
			}
			Column = Next;
		} while (RowOf[Column] != 0);
		while (Column)
		{
			RowOf[Column] = RowOf[Previous[Column]];
			Column = Previous[Column];
		}
	}
	std::vector<int> Result(N, -1);
	for (std::size_t J = 1; J <= M; ++J)
	{
		if (RowOf[J])
		{
			Result[RowOf[J] - 1] = int(J) - 1;
		}
	}
	return Result;
}

// ---------------------------------------------------------------- tokens

void AttackTokens::Request(AgentId Agent, EnemyId Enemy, AttackKind Kind, double Priority, double Now)
{
	Priority = Bound(Priority, 0.0, 10.0);
	for (Entry& Each : Entries)
	{
		if (Each.Agent == Agent)
		{
			if (Each.Enemy != Enemy || Each.Kind != Kind)
			{
				Each = {Agent, Enemy, Kind, Priority, Now, Now, Never};
			}
			Each.Priority = Priority;
			Each.AskedAt = Now;
			return;
		}
	}
	Entries.push_back({Agent, Enemy, Kind, Priority, Now, Now, Never});
}

void AttackTokens::Release(AgentId Agent)
{
	std::erase_if(Entries, [&](const Entry& Each) { return Each.Agent == Agent; });
}

void AttackTokens::Resolve(double Now)
{
	std::erase_if(Entries, [&](const Entry& Each) { return Now - Each.AskedAt > 1.0; });
	for (Entry& Each : Entries)
	{
		if (Each.HeldUntil != Never && Each.HeldUntil <= Now)
		{
			// Hand it over only if somebody is waiting for it.
			const bool bWanted = std::any_of(Entries.begin(), Entries.end(), [&](const Entry& Other)
			{ return Other.HeldUntil == Never && Other.Enemy == Each.Enemy && Other.Kind == Each.Kind; });
			Each.HeldUntil = bWanted ? Never : Now + Settings.Lease;
			Each.WaitingSince = bWanted ? Now : Each.WaitingSince;
		}
	}
	const auto ValueOf = [&](const Entry& Each) { return Each.Priority + (Now - Each.WaitingSince) * Settings.Patience; };
	for (;;)
	{
		Entry* Best = nullptr;
		for (Entry& Each : Entries)
		{
			const int Most = Limit(Each.Kind);
			if (Each.HeldUntil == Never && (Most <= 0 || CountHeld(Each.Enemy, Each.Kind) < Most)
				&& (!Best || ValueOf(Each) > ValueOf(*Best)))
			{
				Best = &Each;
			}
		}
		if (!Best)
		{
			break;
		}
		Best->HeldUntil = Now + Settings.Lease;
	}
}

bool AttackTokens::Holds(AgentId Agent, EnemyId Enemy, AttackKind Kind) const
{
	return Limit(Kind) <= 0 || std::any_of(Entries.begin(), Entries.end(), [&](const Entry& Each)
	{ return Each.Agent == Agent && Each.Enemy == Enemy && Each.Kind == Kind && Each.HeldUntil != Never; });
}

int AttackTokens::CountHeld(EnemyId Enemy, AttackKind Kind) const
{
	return int(std::count_if(Entries.begin(), Entries.end(), [&](const Entry& Each)
	{ return Each.Enemy == Enemy && Each.Kind == Kind && Each.HeldUntil != Never; }));
}

// ---------------------------------------------------------------- tactics and roles

const char* NameOf(Tactic Value)
{
	constexpr const char* Names[] = {"None", "Search", "Assault", "Push", "Hold", "Fallback"};
	return Value < Tactic::Count ? Names[std::size_t(Value)] : "?";
}

SquadPlan PlanSquad(const SquadView& View, Tactic Current, double CurrentAge)
{
	SquadPlan Result;
	std::vector<const MemberView*> Able;
	bool bRescue = false;
	double Health = 0.0;
	double Morale = 0.0;
	int Guns = 0;
	int Loose = 0; // flankers on their way to the target
	Vec3 Center;
	for (const MemberView& Member : View.Members)
	{
		if (Member.bDowned || !Member.Kind)
		{
			bRescue |= Member.bDowned;
			continue;
		}
		Able.push_back(&Member);
		Health += Bound01(Member.Health);
		Morale += Bound01(Member.Morale);
		Guns += Member.bHasGun;
		Loose += Member.Current == Role::Flank && View.SinceGo > 0.0 && View.SinceGo < 10.0;
		Center = Center + Member.Position;
	}
	const int Count = int(Able.size());
	if (!Count)
	{
		return Result;
	}
	Health /= Count;
	Morale /= Count;
	Center = Center * (1.0 / Count);
	const double Range = Distance(Center, View.Target);

	// ---- how to fight
	const double Strength = Bound01((Count * (0.5 + 0.5 * Health) / Bound(View.Enemies, 1.0, 100.0) - 0.5) / 2.0); // 0.25 is an even fight
	const double LossShare = double(View.Losses) / double(View.Losses + Count);
	const double Melee = double(Count - Guns) / Count;
	auto& Score = Result.Scores;
	const auto At = [&](Tactic Choice) -> double& { return Score[std::size_t(Choice)]; };
	if (!View.bTargetKnown || View.Confidence < 0.15)
	{
		At(Tactic::Search) = 1.0;
	}
	else
	{
		const double Fresh = 1.0 - Bound01((View.TargetAge - 4.0) / 8.0);
		At(Tactic::Search) = 0.75 * (1.0 - Fresh);
		// Let a moving enemy run into aimed fire; go and get one that has settled down.
		const double Settled = Bound01(View.TargetStill / 5.0);
		const double DugIn = Settled * Bound01(View.Shelter);
		const double Thin = Bound01(1.0 - Strength / 0.4); // without superior numbers, splitting up loses fights
		const double Superior = Bound01(Strength * 1.5 - 0.3);
		// Getting around a target takes time in which only half of the squad fights. Whoever is clearly superior does better
		// to go in together at once, and so does everybody after the flankers have been let loose.
		At(Tactic::Assault) = Fresh * (0.2 + 0.3 * Strength + 0.1 * Settled + 0.35 * DugIn + 0.15 * View.Camping - 0.1 * View.Rushing - 0.6 * Thin)
			* (1.0 - 0.5 * Superior);
		const double Near = Bound01(1.9 - Range / 2500.0);
		At(Tactic::Push) = Fresh * (0.75 * Melee + (0.7 * Near + (View.SinceGo > 0.0 ? 0.5 : 0.0)) * Superior + 0.1 * View.Camping);
		At(Tactic::Hold) = Fresh * (0.5 + 0.3 * Bound01(View.Coming) - 0.3 * Strength - 0.3 * DugIn + 0.25 * View.Rushing - 0.5 * (1.0 - Bound01(View.Patience))) * (1.0 - Melee);
		At(Tactic::Fallback) = Bound01(1.1 * LossShare + 0.9 * (1.0 - Morale) - 0.55) * (Strength < 0.3 ? 1.0 : 0.5);
	}
	Result.Choice = Tactic::Search;
	for (std::size_t I = 1; I < Score.size(); ++I)
	{
		Result.Choice = Score[I] > Score[std::size_t(Result.Choice)] ? Tactic(I) : Result.Choice;
	}
	if (Current != Tactic::None && Result.Choice != Current)
	{
		const double Margin = 0.08 + 0.15 * std::exp(-std::max(0.0, CurrentAge) / 6.0);
		const bool bPointless = Score[std::size_t(Current)] <= 0.0;
		Result.Choice = !bPointless && Score[std::size_t(Result.Choice)] < Score[std::size_t(Current)] + Margin ? Current : Result.Choice;
	}
	Result.Score = Score[std::size_t(Result.Choice)];

	// ---- the roles that takes: one for each able member
	struct Slot { Role Task; int Side; };
	std::vector<Slot> Slots;
	const auto Add = [&](Role Task) { if (int(Slots.size()) < Count) { Slots.push_back({Task, 0}); } };
	if (bRescue && Count > 1 && Result.Choice != Tactic::Fallback)
	{
		Add(Role::Rescue);
	}
	switch (Result.Choice)
	{
	case Tactic::Assault:
		if (Count > 1)
		{
			// Hit the target from the side while the rest keep it busy from the front. Until the signal only one of them has
			// orders to pin it down; the others fight as they see fit, because waiting in silence loses more than it gains.
			const Role Front = View.SinceGo > 0.0 ? Role::Suppress : Role::None;
			const bool bWide = View.Camping > 0.3 && Count >= 4;
			Add(Role::Suppress);
			Add(Role::Flank);
			Add(Front);
			Add(View.Flanking > 0.3 ? Role::Overwatch : Role::Flank);
			Add(bWide ? Role::Flank : Front);
			Add(Role::Overwatch);
			while (int(Slots.size()) < Count)
			{
				Add(Slots.size() % 3 == 0 ? Role::Flank : Slots.size() % 3 == 1 ? Front : Role::Rush);
			}
		}
		break;
	case Tactic::Push:
		if (Guns > 1)
		{
			Add(Role::Suppress);
		}
		for (int I = 0; I < Loose; ++I)
		{
			Add(Role::Flank); // whoever has just been let loose finishes that first
		}
		while (int(Slots.size()) < Count)
		{
			Add(!Loose && Slots.size() % 3 == 2 ? Role::Flank : Role::Rush);
		}
		break;
	case Tactic::Hold:
		if (Count > 5)
		{
			Add(Role::Overwatch); // the smaller the squad, the more every covered gun counts
		}
		while (int(Slots.size()) < Count)
		{
			Add(Role::Hold);
		}
		break;
	case Tactic::Fallback:
		if (Count > 2)
		{
			Add(Role::Suppress); // somebody has to cover the others
		}
		while (int(Slots.size()) < Count)
		{
			Add(Role::Retreat);
		}
		break;
	default:
		break;
	}
	while (int(Slots.size()) < Count)
	{
		Add(Role::None);
	}
	// ---- who does what
	const Vec3 Axis = FlatDirection(Center - View.Target);
	const auto CostOf = [&](const MemberView& Member, const Slot& Given)
	{
		const Vec3 Offset = Member.Position - View.Target;
		const double Away = Length(Offset);
		const double Fit = Bound01(Member.Kind->RoleFit[std::size_t(Given.Task)]);
		double Cost = Given.Task == Role::None ? 0.0 : Fit > 0.0 ? 1500.0 * (1.0 - Fit) : 1.0e5;
		// Whoever gives the orders stays where they can be heard.
		Cost += Member.bLeads && (Given.Task == Role::Flank || Given.Task == Role::Rush) ? 2500.0 : 0.0;
		switch (Given.Task)
		{
		case Role::Flank: // the way around is shorter for a member who is already partly on that side
			Cost += Away * (1.6 - CrossZ(Axis, FlatDirection(Offset)) * Given.Side) * 0.5 + 800.0 * (1.0 - Bound01(Member.Health));
			break;
		case Role::Suppress:
		case Role::Overwatch:
			Cost += 0.5 * std::fabs(Away - Member.Kind->BestRange) + (Member.bHasGun ? 0.0 : 1.0e5);
			break;
		case Role::Rush:
			Cost += 0.7 * Away + 1500.0 * (1.0 - Bound01(Member.Health));
			break;
		case Role::Rescue:
			for (const MemberView& Other : View.Members)
			{
				Cost += Other.bDowned ? 0.5 * Distance(Other.Position, Member.Position) : 0.0;
			}
			break;
		case Role::Retreat:
			Cost -= 1000.0 * (1.0 - Bound01(Member.Health)); // the hurt leave first
			break;
		default:
			break;
		}
		return Member.Current == Given.Task && Member.CurrentSide == Given.Side ? Cost - KeepRoleBonus : Cost;
	};
	// A few flankers go around one side together, whichever is cheaper; many go around both.
	const int Flankers = int(std::count_if(Slots.begin(), Slots.end(), [](const Slot& Each) { return Each.Task == Role::Flank; }));
	std::vector<int> Chosen;
	double Cheapest = Infinite;
	std::vector<double> Costs;
	for (const int Start : {1, -1})
	{
		std::vector<Slot> Option = Slots;
		int Side = Start;
		for (Slot& Each : Option)
		{
			Each.Side = Each.Task == Role::Flank ? Side : 0;
			Side = Each.Task == Role::Flank && Flankers >= 4 ? -Side : Side;
		}
		Costs.clear();
		for (const MemberView* Member : Able)
		{
			for (const Slot& Each : Option)
			{
				Costs.push_back(CostOf(*Member, Each));
			}
		}
		const std::vector<int> Match = SolveAssignment(Count, Count, Costs);
		double Total = 0.0;
		for (std::size_t I = 0; I < Match.size(); ++I)
		{
			Total += Costs[I * std::size_t(Count) + std::size_t(Match[I])];
		}
		if (Total < Cheapest)
		{
			Cheapest = Total;
			Chosen = Match;
			Slots = Option;
		}
		if (!Flankers)
		{
			break;
		}
	}
	for (std::size_t I = 0; I < Chosen.size(); ++I)
	{
		const Slot& Given = Slots[std::size_t(Chosen[I])];
		const bool bCannot = Bound01(Able[I]->Kind->RoleFit[std::size_t(Given.Task)]) <= 0.0;
		Result.Assignments.push_back({Able[I]->Agent, bCannot ? Role::None : Given.Task, bCannot ? 0 : Given.Side});
	}
	return Result;
}
}
