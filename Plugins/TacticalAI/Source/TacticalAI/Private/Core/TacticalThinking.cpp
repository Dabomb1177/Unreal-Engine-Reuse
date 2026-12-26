#include "Core/TacticalBattle.h"

#include <cstdio>

namespace reuse::tacticalai
{
namespace
{
constexpr double KnownFrom = 0.3;      // confidence from which a target counts as known
constexpr double RecentFor = 4.0;      // seconds
constexpr double CloseRange = 0.6;     // of the best range of a gun
constexpr double Reached = 90.0;       // cm from a waypoint
constexpr double SearchCell = 600.0;   // places this close are searched together
constexpr int MaxTries = 3;            // steps to wait for exact sight lines before settling for guesses
constexpr double StuckAfter = 3.0;     // seconds without getting closer

bool Has(FactSet Facts, Fact Which) { return (Facts >> int(Which)) & 1; }

bool IsNear(const Vec3& A, const Vec3& B, double Radius)
{
	return Length(Flat(A - B)) <= Radius && std::fabs(A.Z - B.Z) < 150.0;
}
}

AgentId Battle::DownedAlly(const Agent& Me) const
{
	AgentId Closest = NoId;
	double Least = Infinite;
	for (int Slot = 0; Slot < Agents.Slots() && Me.Squad != NoId; ++Slot)
	{
		const Agent* Other = Agents.At(Slot);
		const double Away = Other ? Distance(Other->Input.Position, Me.Input.Position) : Infinite;
		if (Other && Other != &Me && Other->Squad == Me.Squad && Other->Input.bDowned && Away < Least)
		{
			Closest = Agents.IdAt(Slot);
			Least = Away;
		}
	}
	return Closest;
}

bool Battle::Waits(const Agent& Me) const
{
	return Me.Task.Task == Role::Hold || Me.Task.Task == Role::Overwatch;
}

/** From farther away shots are hardly worth taking: cover there is a place to wait in, not one to fight from. */
double Battle::UsefulRange(const Agent& Me) const
{
	const Archetype& Type = TypeOf(Me);
	return Waits(Me) || Me.Task.Task == Role::Retreat ? Type.MaxRange : std::min(Type.MaxRange, 1.4 * Type.BestRange);
}

void Battle::RuleOutSeenPlaces(Agent& Me, WorldQuery& World, Tracer& Trace)
{
	if (!Terrain.Find(Me.Node) || Me.Input.EyeHeight < 0.75 * Me.Tallest)
	{
		return; // what can be seen from a place is only known for those who stand
	}
	const Archetype& Type = TypeOf(Me);
	const double Edge = std::cos(Bound(Type.FieldOfView, 1.0, 360.0) * 0.5 * 0.0174532925);
	const double Range = 0.6 * Type.SightRange; // farther away, not seeing anyone does not mean much
	const int Before = Trace.Used();
	Tracer Nothing(World, 0);
	const auto IsEmpty = [&](NodeId Id)
	{
		const MapNode* Node = Terrain.Find(Id);
		if (!Node)
		{
			return false;
		}
		const Vec3 Offset = Node->Position - Me.Input.Position;
		const double Away = Length(Offset);
		return Away < Range && (Away < 200.0 || Dot(FlatDirection(Offset), Me.Input.Facing) > Edge)
			&& Terrain.Sees(Me.Node, Id, Stance::Crouch, Trace.Used() - Before < 6 ? Trace : Nothing) == Seen::Visible;
	};
	for (std::size_t I = 0; I < Me.Mind.All().size(); ++I)
	{
		Me.Mind.RuleOut(Me.Mind.All()[I].Enemy, Terrain, IsEmpty);
	}
}

void Battle::ChooseFocus(Agent& Me)
{
	const Belief* Best = nullptr;
	double BestValue = 0.0;
	for (const Belief& Known : Me.Mind.All())
	{
		if (Known.Confidence < 0.1)
		{
			continue;
		}
		double Value = Known.Confidence * (Known.bVisible ? 3.0 : 1.0)
			/ (1.0 + Distance(Known.Position, Me.Input.Position) / 1500.0);
		Value *= Known.Enemy == Me.Focus ? 1.3 : 1.0;
		// Comrades within earshot fight the same target, which is what brings targets down.
		int Others = 0;
		ForEachMember(Me.Squad, [&](Agent& Other, AgentId) { Others += &Other != &Me && Other.Focus == Known.Enemy && CanHear(Me, Other); });
		Value *= 1.0 + 0.25 * std::min(Others, 4);
		if (Value > BestValue)
		{
			Best = &Known;
			BestValue = Value;
		}
	}
	Me.Focus = Best ? Best->Enemy : NoId;
}

void Battle::CollectThreats(const Agent& Me)
{
	Threats.clear();
	const auto Add = [&](const Belief& Known)
	{ Threats.push_back({Terrain.Nearest(Known.Position, 600.0), Known.Position, Bound01(Known.Confidence)}); };
	if (const Belief* Main = Me.Mind.Find(Me.Focus))
	{
		Add(*Main);
	}
	for (const Belief& Known : Me.Mind.All())
	{
		if (Known.Enemy != Me.Focus && Known.Confidence > KnownFrom && Threats.size() < 4)
		{
			Add(Known);
		}
	}
}

void Battle::ReadAxes(Agent& Me, Tracer& Trace)
{
	const auto Set = [&](Axis Which, double Value) { Me.Axes[std::size_t(Which)] = Bound01(Value); };
	const Belief* Target = Me.Mind.Find(Me.Focus);
	const Enemy* Foe = Target ? FindEnemy(Target->Enemy) : nullptr;
	int Allies = 0;
	int Known = 0;
	for (int Slot = 0; Slot < Agents.Slots() && Me.Squad != NoId; ++Slot)
	{
		const Agent* Other = Agents.At(Slot);
		Allies += Other && Other != &Me && Other->Squad == Me.Squad && !Other->Input.bDowned
			&& Distance(Other->Input.Position, Me.Input.Position) < 1500.0;
	}
	for (const Belief& Each : Me.Mind.All())
	{
		Known += Each.Confidence > KnownFrom;
	}
	bool bExposed = false;
	bool bCornered = false; // running from someone this close only means being shot in the back
	for (const Threat& Danger : Threats)
	{
		const bool bSeen = Terrain.Sees(Danger.Node, Me.Node, Stance::Stand, Trace) == Seen::Visible;
		bExposed |= bSeen;
		bCornered |= bSeen && Distance(Danger.Position, Me.Input.Position) < 1500.0;
	}
	const double Hurt = (1.0 - Me.Input.Health) * (bCornered ? 0.6 : 1.0);
	const double Shaken = Bound01((0.35 - Me.Morale) / 0.35);
	const double Danger = std::max({Me.Task.Task == Role::Retreat ? 0.85 : 0.0, Shaken, Hurt * Hurt + 0.2 * Me.Suppression});
	const Squad* Group = SquadOf(Me);
	const Agent* Leader = Group ? Agents.Get(Group->Leader) : nullptr;

	Set(Axis::Health, Me.Input.Health);
	Set(Axis::Ammo, TypeOf(Me).bHasGun ? Me.Input.Ammo : 1.0);
	Set(Axis::Morale, Me.Morale);
	Set(Axis::Suppression, Me.Suppression);
	Set(Axis::Danger, Danger);
	Set(Axis::Confidence, Target ? Target->Confidence : 0.0);
	Set(Axis::Recency, Target ? (Target->bVisible ? 1.0 : 1.0 - (Time - Target->ObservedAt) / 10.0) : 0.0);
	Set(Axis::TargetDistance, Target ? Distance(Target->Position, Me.Input.Position) / 4000.0 : 1.0);
	Set(Axis::TargetVisible, Target && Target->bVisible ? 1.0 : 0.0);
	Set(Axis::Engaged, Target && Target->bVisible ? 2.0 - Distance(Target->Position, Me.Input.Position) / std::max(1.0, TypeOf(Me).BestRange) : 0.0);
	Set(Axis::Exposed, bExposed ? 1.0 : 0.0);
	Set(Axis::Allies, Allies / 3.0);
	Set(Axis::Outnumbered, (Known - 1 - Allies) / 3.0);
	Set(Axis::AllyDown, DownedAlly(Me) != NoId ? 1.0 : 0.0);
	Set(Axis::Strayed, Leader && Leader != &Me ? (Distance(Leader->Input.Position, Me.Input.Position) - 1200.0) / 2000.0 : 0.0);
	Set(Axis::Camping, Foe ? Foe->Habits.Get().Camping : 0.0);
	Set(Axis::Rushing, Foe ? Foe->Habits.Get().Rushing : 0.0);
	Set(Axis::SuppressRole, Me.Task.Task == Role::Suppress ? 1.0 : 0.0);
	Set(Axis::FlankRole, Me.Task.Task == Role::Flank ? 1.0 : 0.0);
	Set(Axis::RushRole, Me.Task.Task == Role::Rush && Time >= Me.Task.GoAt ? 1.0 : 0.0);
	Set(Axis::RescueRole, Me.Task.Task == Role::Rescue ? 1.0 : 0.0);
	Set(Axis::PostRole, Waits(Me) ? 1.0 : 0.0);
}

void Battle::ReadFacts(Agent& Me, AgentId Id, Tracer& Trace)
{
	const Archetype& Type = TypeOf(Me);
	const Belief* Target = Me.Mind.Find(Me.Focus);
	const bool bKnown = Target && Target->Confidence >= KnownFrom;
	const double Range = Target ? Distance(Target->Position, Me.Input.Position) : Infinite;
	const Agent* Ally = Agents.Get(DownedAlly(Me));
	const Squad* Group = SquadOf(Me);
	const Agent* Leader = Group ? Agents.Get(Group->Leader) : nullptr;
	const Vec3 Goes = Terrain.Find(Me.Goes.Node) ? Terrain.Find(Me.Goes.Node)->Position : Me.Input.Position;
	const auto IsAt = [&](Spot Where) { return Me.GoesFor == Where && Me.Goes.IsFound() && Me.bArrived; };

	bool bCovered = false;
	if ((IsAt(Spot::Cover) || IsAt(Spot::Post)) && bKnown && !Threats.empty() && Range <= 1.15 * UsefulRange(Me) && IsNear(Goes, Me.Input.Position, 250.0))
	{
		const Seen Answer = Terrain.Sees(Threats[0].Node, Me.Goes.Node, Stance::Crouch, Trace);
		bCovered = (Answer == Seen::Hidden || (Answer == Seen::Unknown && Has(Me.Facts, Fact::InCover)))
			&& CanShootFrom(Me, Me.Goes.Peek, Trace);
	}
	bool bSafe = true;
	for (const Threat& Danger : Threats)
	{
		bSafe &= Terrain.Sees(Danger.Node, Me.Node, Stance::Crouch, Trace) == Seen::Hidden && Distance(Danger.Position, Me.Input.Position) > 600.0;
	}
	Condition Now;
	const auto Set = [&](Fact Which, bool bValue) { Now.With(int(Which), bValue); };
	Set(Fact::TargetKnown, bKnown);
	Set(Fact::TargetRecent, bKnown && (Target->bVisible || Time - Target->ObservedAt < RecentFor));
	Set(Fact::TargetVisible, Target && Target->bVisible);
	Set(Fact::InRange, bKnown && Range <= Type.MaxRange);
	Set(Fact::Close, bKnown && Target->bVisible && Range <= CloseRange * Type.BestRange);
	Set(Fact::InMelee, bKnown && Target->bVisible && Range <= Type.MeleeRange && Rights.Holds(Id, Me.Focus, AttackKind::Melee));
	Set(Fact::InCover, bCovered);
	Set(Fact::OnFlank, IsAt(Spot::Flank) && bKnown && Me.StagePoint < 0 && Distance(Target->Position, Me.GoesAgainst) < 500.0);
	Set(Fact::Loaded, Me.Input.Ammo > 0.0);
	Set(Fact::ToppedUp, Me.Input.Ammo >= 0.6);
	Set(Fact::HasReserve, Me.Input.bHasReserve);
	Set(Fact::HasGun, Type.bHasGun);
	Set(Fact::HasMelee, Type.bHasMelee);
	Set(Fact::HasThrowable, Me.Input.Throwables > 0 && Range > 600.0 && Range < 2200.0 && (!Group || Time - Group->ThrownAt > 8.0));
	Set(Fact::Safe, bSafe);
	Set(Fact::AllyDown, Ally != nullptr);
	Set(Fact::AtAlly, Ally && Distance(Ally->Input.Position, Me.Input.Position) < 200.0);
	// A post is only a post while it overlooks the place where the enemy is, or is to come.
	const bool bIdlePost = bKnown && Me.GoesFor == Spot::Post && Me.Goes.Peek != NoId && Time - Me.ChosenAt > 1.0
		&& Terrain.Sees(ExpectedThreat(Me).Node, Me.Goes.Peek, Stance::Stand, Trace) == Seen::Hidden;
	Set(Fact::AtPost, IsAt(Spot::Post) && IsNear(Goes, Me.Input.Position, 250.0) && !bIdlePost);
	Set(Fact::WithSquad, !Leader || Leader == &Me || Distance(Leader->Input.Position, Me.Input.Position) < 1000.0);
	Me.Facts = Now.Value | (Me.CustomFacts & ~((FactSet(1) << FirstCustomFact) - 1));
}

int Battle::ChooseGoal(Agent& Me) const
{
	const Domain& Rules = TypeOf(Me).Rules;
	int Best = -1;
	int Second = -1;
	double BestScore = 0.05; // below this nothing is worth doing
	double SecondScore = 0.0;
	double Raw = 0.0;
	for (std::size_t I = 0; I < Rules.Goals.size(); ++I)
	{
		const GoalDef& Goal = Rules.Goals[I];
		if (Hopeless[I])
		{
			continue;
		}
		double Score = Goal.Utility(Me.Axes);
		const double Plain = Score;
		if (Goal.Wants.HoldsIn(Me.Facts) || Time < Me.GoalRested[I])
		{
			Score *= 0.2;
		}
		else if (int(I) == Me.Goal)
		{
			// Stick with it, most of all right after starting, unless something is clearly more important.
			Score = Score * (1.1 + 0.35 * std::exp(-(Time - Me.GoalSince) / 2.0)) + 0.02;
		}
		if (Score > BestScore)
		{
			Second = Best;
			SecondScore = BestScore;
			Best = int(I);
			BestScore = Score;
			Raw = Plain;
		}
		else if (Score > SecondScore)
		{
			Second = int(I);
			SecondScore = Score;
		}
	}
	Me.GoalScore = Raw;
	Me.NextBest = Second;
	Me.NextBestScore = SecondScore;
	return Best;
}

void Battle::BuildActions(const Agent& Me)
{
	const Domain& Rules = TypeOf(Me).Rules;
	Actions.clear();
	for (std::size_t I = 0; I < Rules.Actions.size(); ++I)
	{
		const ActionDef& Each = Rules.Actions[I];
		double Factor = 1.0;
		for (const Term& Input : Each.Terms)
		{
			Factor += Input.Weight * Me.Axes[std::size_t(Input.Input)];
		}
		Actions.push_back({Each.Needs, Each.Gives, Each.Cost * std::max(0.05, Factor), Time >= Me.ActionBlocked[I]});
	}
}

/**
 * Makes sure there is a plan for this goal and that Action is its current step. When nothing can be done about the goal,
 * returns false and leaves everything as it was, so that whatever is going on for another one is not interrupted.
 */
bool Battle::UpdatePlan(Agent& Me, AgentId Id, int Goal)
{
	const Condition& Wants = TypeOf(Me).Rules.Goals[std::size_t(Goal)].Wants;
	int First = Goal == Me.Goal && Me.Steps.bFound ? Planner::Resume(Actions, Me.Steps, Me.Facts, Wants) : -1;
	if (First < 0 || Time - Me.PlannedAt > 1.5)
	{
		const Plan Fresh = Plans.Find(Actions, Me.Facts, Wants);
		if (First < 0 && (!Fresh.bFound || Fresh.Count == 0))
		{
			return false;
		}
		Me.PlannedAt = Time;
		double Left = 0.0;
		for (int I = First; First >= 0 && I < Me.Steps.Count; ++I)
		{
			Left += Actions[std::size_t(Me.Steps.Steps[std::size_t(I)])].Cost;
		}
		// A plan under way is only dropped for one that is clearly cheaper.
		if (First < 0 || (Fresh.bFound && Fresh.Count > 0 && Fresh.Cost < 0.6 * Left))
		{
			if (Goal != Me.Goal)
			{
				Me.Goal = Goal;
				Me.GoalSince = Time;
				Me.Action = -1;
				Note(Id, LogKind::Goal, Goal, Me.NextBest, Me.GoalScore, Me.NextBestScore);
			}
			Me.Steps = Fresh;
			First = 0;
			Note(Id, LogKind::Plan, Goal, Fresh.Count, Fresh.Cost, Fresh.Expanded);
		}
	}
	const int Next = Me.Steps.Steps[std::size_t(First)];
	Me.Step = First;
	if (Next != Me.Action)
	{
		Me.Action = Next;
		Me.ActionSince = Time;
		Me.Tries = 0;
		++Me.Out.Serial;
	}
	return true;
}

void Battle::Fail(Agent& Me, AgentId Id, int Which)
{
	const ActionDef& Failed = TypeOf(Me).Rules.Actions[std::size_t(Which)];
	Me.ActionBlocked[std::size_t(Which)] = Time + std::max(0.25, Failed.RetryAfter);
	Me.Action = -1;
	Me.GoesFor = Failed.Where == Me.GoesFor ? Spot::Here : Me.GoesFor;
	Actions[std::size_t(Which)].bUsable = false;
	Note(Id, LogKind::Failed, Which);
}

void Battle::Think(Agent& Me, AgentId Id, WorldQuery& World, Tracer& Trace)
{
	const double Elapsed = Me.LastThought == Never ? 0.0 : Time - Me.LastThought;
	const bool bIdle = Me.Mind.All().empty() && Me.Goal < 0;
	Me.LastThought = Time;
	Me.NextThink = Time + Settings.ThinkEvery * (bIdle ? 2.0 : 1.0);
	if (Me.Input.bDowned || !KindWorks[std::size_t(Me.Kind)])
	{
		Me.Goal = Me.Action = -1;
		Me.Steps = {};
		Rights.Release(Id);
		return;
	}
	if (Me.Task.Task != Role::None && Id != (SquadOf(Me) ? SquadOf(Me)->Leader : NoId) && Time - Me.Task.ConfirmedAt > 35.0)
	{
		Me.Task = {}; // no word from a leader for too long: act alone
	}
	Me.Mind.Update(Time, Elapsed, Terrain, Settings.Knowledge, MindScratch);
	RuleOutSeenPlaces(Me, World, Trace);
	ShareNews(Me, Id);
	ChooseFocus(Me);
	if (Me.Focus != NoId)
	{
		const double Eager = 1.0 + (Me.Task.Task == Role::Rush || Me.Task.Task == Role::Flank ? 0.5 : 0.0) + (Me.Mind.Find(Me.Focus)->bVisible ? 0.5 : 0.0);
		const Domain& Rules = TypeOf(Me).Rules;
		const bool bCharges = Me.Action >= 0 && (Rules.Actions[std::size_t(Me.Action)].Where == Spot::Melee || Rules.Actions[std::size_t(Me.Action)].Do == Verb::Melee);
		const AttackKind Kind = TypeOf(Me).bHasMelee && (bCharges || !TypeOf(Me).bHasGun) ? AttackKind::Melee : AttackKind::Ranged;
		Rights.Request(Id, Me.Focus, Kind, Eager, Time);
	}
	CollectThreats(Me);
	ReadAxes(Me, Trace);
	ReadFacts(Me, Id, Trace);
	BuildActions(Me);

	const int Was = Me.Action;
	const double Since = Me.ActionSince;
	const std::uint32_t Serial = Me.Out.Serial;
	const double Lasts = Was >= 0 ? TypeOf(Me).Rules.Actions[std::size_t(Was)].Duration : 0.0;
	Decide(Me, Id, Trace);
	if (Was >= 0 && Me.Action == Was && !(Lasts > 0.0 && Time - Since >= Lasts))
	{
		// It thought of something else and came back to what it is doing. For the game nothing has happened.
		Me.ActionSince = Since;
		Me.Out.Serial = Serial;
	}
}

/** Chooses goal, plan, action and place. */
void Battle::Decide(Agent& Me, AgentId Id, Tracer& Trace)
{
	Hopeless.assign(TypeOf(Me).Rules.Goals.size(), 0);
	for (int Attempt = 0; Attempt < 5;)
	{
		const int Goal = ChooseGoal(Me);
		if (Goal < 0)
		{
			Me.Goal = Me.Action = -1;
			Me.Steps = {};
			Me.GoesFor = Spot::Here;
			Me.Path.clear();
			return;
		}
		if (!UpdatePlan(Me, Id, Goal))
		{
			Me.GoalRested[std::size_t(Goal)] = Time + 1.0; // look at it again soon
			Hopeless[std::size_t(Goal)] = 1;
			continue;
		}
		++Attempt;
		const ActionDef& Doing = TypeOf(Me).Rules.Actions[std::size_t(Me.Action)];
		const double Age = Time - Me.ActionSince;
		if (Doing.Duration > 0.0 && Age >= Doing.Duration)
		{
			Me.GoalRested[std::size_t(Goal)] = Time + TypeOf(Me).Rules.Goals[std::size_t(Goal)].Rest;
			Me.Steps = {};
			Me.Action = -1;
			continue;
		}
		if (Age > Doing.Timeout)
		{
			Me.Unanswered += Me.Out.Do != Verb::None && Me.Out.Do != Verb::Fire && Me.Out.Do != Verb::Suppress;
			Fail(Me, Id, Me.Action);
			continue;
		}
		if (Doing.Where == Spot::Here)
		{
			return;
		}
		// A move: choose the place, and again when the target has gone elsewhere or the place turned out badly.
		const Vec3 Against = Threats.empty() ? Me.Input.Position : Doing.Where == Spot::Post ? ExpectedThreat(Me).Position : Threats[0].Position;
		const double Tolerance = Doing.Where == Spot::Melee ? 200.0 : Doing.Where == Spot::Search ? Infinite : 450.0;
		const auto IsShelter = [](Spot Where) { return Where == Spot::Cover || Where == Spot::Post; };
		if (Me.GoesFor != Doing.Where && IsShelter(Me.GoesFor) && IsShelter(Doing.Where) && IsStillGood(Me, Trace))
		{
			Me.GoesFor = Doing.Where; // a post with cover is cover, and the other way around
		}
		bool bElsewhere = Me.GoesFor != Doing.Where || !Terrain.Find(Me.Goes.Node) || Distance(Against, Me.GoesAgainst) > Tolerance;
		if (bElsewhere && Me.GoesFor == Doing.Where && IsStillGood(Me, Trace))
		{
			Me.GoesAgainst = Against;
			bElsewhere = false;
		}
		bElsewhere |= Doing.Where == Spot::Post && Me.bArrived && !IsStillGood(Me, Trace);
		const bool bDisappointing = Me.GoesFor == Doing.Where && !bElsewhere && Me.bArrived && Me.StagePoint < 0 && Time - Me.ChosenAt > 0.5;
		if (bDisappointing && Doing.Where != Spot::Search && Doing.Where != Spot::Melee)
		{
			Fail(Me, Id, Me.Action); // there, but it did not bring about what the plan expected
			continue;
		}
		if ((bElsewhere && (Me.GoesFor != Doing.Where || Time - Me.ChosenAt > 0.7)) || Me.bArrived)
		{
			if (Me.bArrived && Me.StagePoint >= 0 && !bElsewhere)
			{
				return; // waiting for the signal
			}
			const Placing Result = FindSpot(Me, Id, Doing.Where, Trace);
			if (Result == Placing::Later)
			{
				Me.NextThink = Time;
			}
			else if (Result == Placing::Failed)
			{
				Fail(Me, Id, Me.Action);
				continue;
			}
		}
		return;
	}
	Me.Action = -1;
}

/** What a post is chosen against: the place where the enemy is expected, or the enemy itself once it is there. */
Threat Battle::ExpectedThreat(const Agent& Me) const
{
	const MapNode* Zone = Terrain.Find(Me.Task.Watch);
	if (Zone && (Threats.empty() || (Distance(Zone->Position, Threats[0].Position) > 700.0
		&& Distance(Threats[0].Position, Me.Input.Position) > 1.5 * TypeOf(Me).BestRange)))
	{
		return {Me.Task.Watch, Zone->Position, 1.0};
	}
	return Threats.empty() ? Threat() : Threats[0];
}

/** Whether any known enemy can be shot at from there: which one of a group is in front changes all the time. */
bool Battle::CanShootFrom(const Agent& Me, NodeId Where, Tracer& Trace)
{
	const MapNode* Node = Terrain.Find(Where);
	return Node && std::any_of(Threats.begin(), Threats.end(), [&](const Threat& Each)
	{
		const double Range = Distance(Each.Position, Node->Position);
		return Range <= TypeOf(Me).MaxRange && Terrain.Sees(Each.Node, Where, Stance::Stand, Trace) != Seen::Hidden;
	});
}

/** The target moved, but the chosen place may serve just as well. Changing plans in mid-run costs more than it gains. */
bool Battle::IsStillGood(const Agent& Me, Tracer& Trace)
{
	const MapNode* Node = Terrain.Find(Me.Goes.Node);
	if (!Node || Threats.empty() || (Me.GoesFor != Spot::Cover && Me.GoesFor != Spot::Attack && Me.GoesFor != Spot::Post))
	{
		return false;
	}
	const Threat Main = Me.GoesFor == Spot::Post ? ExpectedThreat(Me) : Threats[0];
	const double Range = Distance(Node->Position, Main.Position);
	const bool bOverlooks = Me.Goes.Peek == NoId || Terrain.Sees(Main.Node, Me.Goes.Peek, Stance::Stand, Trace) != Seen::Hidden
		|| (Main.Node == Threats[0].Node && CanShootFrom(Me, Me.Goes.Peek, Trace));
	if (!bOverlooks || Range < TypeOf(Me).MinRange || Range > UsefulRange(Me))
	{
		return false;
	}
	return Me.GoesFor == Spot::Attack || Terrain.Sees(Main.Node, Me.Goes.Node, Stance::Crouch, Trace) == Seen::Hidden;
}

Battle::Placing Battle::FindSpot(Agent& Me, AgentId Id, Spot Where, Tracer& Trace)
{
	const Archetype& Type = TypeOf(Me);
	const Squad* Group = SquadOf(Me);
	Taken.clear();
	for (int Slot = 0; Slot < Agents.Slots() && Group; ++Slot)
	{
		const Agent* Other = Agents.At(Slot);
		if (Other && Other != &Me && Other->Squad == Me.Squad)
		{
			Taken.push_back(Other->GoesFor != Spot::Here && Other->Goes.IsFound() ? Other->Goes.Node : Other->Node);
		}
	}
	const Enemy* Foe = FindEnemy(Me.Focus);
	const Leaning Habits = Foe ? Foe->Habits.Get() : Leaning();
	const bool bRush = Me.Task.Task == Role::Rush;
	PlaceQuery Query;
	Query.From = Me.Node;
	Query.Threats = Threats;
	Query.Taken = Taken;
	Query.MinRange = Type.MinRange;
	Query.MaxRange = Type.MaxRange;
	// Someone who likes to fight from afar is engaged a little closer, and the other way around.
	Query.BestRange = std::max(Type.MinRange, Type.BestRange * (bRush ? 0.4 : 1.0) * (1.0 - 0.25 * Habits.Range));
	Query.MaxTravel = 3000.0;
	Query.ExposureWeight = 2.0 + Habits.Range;
	if (Waits(Me))
	{
		// Whoever holds a position lets the enemy do the walking.
		Query.BestRange = Threats.empty() ? Query.BestRange : Bound(Distance(Threats[0].Position, Me.Input.Position), Query.BestRange, Type.MaxRange);
	}

	if (Group && Me.Task.Task != Role::Flank)
	{
		// Guns that stay together win against guns that are spread out.
		Vec3 Middle;
		int Count = 0;
		for (int Slot = 0; Slot < Agents.Slots(); ++Slot)
		{
			const Agent* Other = Agents.At(Slot);
			if (Other && Other->Squad == Me.Squad && Other->Task.Task != Role::Flank)
			{
				Middle = Middle + Other->Input.Position;
				++Count;
			}
		}
		Query.Rally = Terrain.Find(Me.Task.Watch) ? Me.Task.Rally : Middle * (1.0 / Count);
		Query.Cohesion = 0.8;
	}

	const int Before = Me.Tries;
	Place Found;
	switch (Where)
	{
	case Spot::Cover:
		// No long walks under fire, and none away from a position to be held.
		Query.MaxRange = UsefulRange(Me);
		Query.MaxTravel = Waits(Me) ? 800.0 : !Has(Me.Facts, Fact::TargetRecent) ? 4000.0 : (Has(Me.Facts, Fact::TargetVisible) ? 1200.0 : 2000.0)
			+ (Threats.empty() ? 0.0 : std::max(0.0, Distance(Threats[0].Position, Me.Input.Position) - Query.MaxRange));
		Found = Terrain.FindCover(Query, Trace);
		break;
	case Spot::Attack:
		Query.ExposureWeight = bRush ? 0.5 : 1.0;
		if (bRush)
		{
			Query.MaxRange = std::max(Type.MinRange, 0.9 * CloseRange * Type.BestRange);
			Query.Cohesion = 0.0;
		}
		Query.MaxTravel = Waits(Me) ? 1200.0 : 6000.0;
		Found = Terrain.FindAttack(Query, Trace);
		break;
	case Spot::Flank:
	{
		// The front of the target is where it expects trouble: from the rest of the squad, or else from me.
		Vec3 Front;
		for (int Slot = 0; Slot < Agents.Slots() && Group && !Threats.empty(); ++Slot)
		{
			const Agent* Other = Agents.At(Slot);
			if (Other && Other != &Me && Other->Squad == Me.Squad && Other->Task.Task != Role::Flank)
			{
				Front = Front + FlatDirection(Other->Input.Position - Threats[0].Position);
			}
		}
		if (!Threats.empty() && FlatDirection(Front) == Vec3{})
		{
			Front = Me.Input.Position - Threats[0].Position;
		}
		Query.ExposureWeight = 4.0;
		Query.MaxTravel = 5000.0;
		if (!Type.bHasGun)
		{
			Query.MinRange = 0.0;
			Query.BestRange = 300.0;
			Query.MaxRange = 900.0;
		}
		Found = Terrain.FindFlank(Query, Front, Me.Task.Side, Trace);
		if (!Found.IsFound() && Me.Task.Side)
		{
			Found = Terrain.FindFlank(Query, Front, 0, Trace);
		}
		if (Found.IsFound() && Found.LastHidden < 0 && Me.Task.Task == Role::Flank && Me.Task.GoAt > Time)
		{
			ReportReady(Me, Id); // in view from the first step on: keep fighting from here until the signal
			Found = {};
		}
		break;
	}
	case Spot::Melee:
		Query.ExposureWeight = 0.2;
		Query.MaxTravel = 8000.0;
		if (!Threats.empty() && Rights.Holds(Id, Me.Focus, AttackKind::Melee))
		{
			Found = Terrain.FindRoute(Query, Threats[0].Node, Trace);
		}
		else
		{
			Query.BestRange = 500.0; // circle until it is my turn
			Found = Terrain.FindRing(Query, Trace);
		}
		break;
	case Spot::Search:
		Query.ExposureWeight = 0.3;
		Query.MaxTravel = 8000.0;
		Found = FindSearchSpot(Me, Id, Query, Trace);
		break;
	case Spot::Retreat:
		Query.BestRange = 2500.0;
		Query.MaxTravel = 3500.0;
		Found = Terrain.FindRetreat(Query, Trace);
		break;
	case Spot::Ally:
	case Spot::Leader:
	{
		const Agent* To = Where == Spot::Ally ? Agents.Get(DownedAlly(Me)) : Group ? Agents.Get(Group->Leader) : nullptr;
		Query.MaxTravel = 8000.0;
		Found = To ? Terrain.FindRoute(Query, To->Node, Trace) : Place();
		break;
	}
	case Spot::Post:
	{
		// Mind the place they are expected at first, and where they are now as well.
		const Threat Coming = ExpectedThreat(Me);
		Expected.assign(1, Coming);
		std::copy_if(Threats.begin(), Threats.end(), std::back_inserter(Expected), [&](const Threat& Each) { return Each.Node != Coming.Node; });
		Query.Threats = Coming.Node == NoId ? std::span<const Threat>() : Expected;
		Query.BestRange = Type.BestRange;
		Query.MaxTravel = 4000.0;
		Query.Cohesion = 2.0;
		if (Terrain.Find(Me.Task.Post) && Coming.Node == Me.Task.Watch)
		{
			Found = Terrain.FindRoute(Query, Me.Task.Post, Trace);
			Found.Peek = Terrain.PeekFrom(Me.Task.Post, Coming.Node, Trace, Found.Guesses);
			if (Found.IsFound())
			{
				break;
			}
		}
		Found = Me.Task.Task == Role::Overwatch ? Terrain.FindVantage(Query, Trace) : Terrain.FindCover(Query, Trace);
		if (!Found.IsFound())
		{
			Query.BestRange = 800.0; // nothing to shoot from: at least stay hidden with the others
			Found = Terrain.FindRetreat(Query, Trace);
			Found.Peek = NoId;
		}
		break;
	}
	case Spot::Here:
		break;
	}
	Me.Tries = Before + 1;
	if (!Trace.HasBudget() && Found.Guesses > 20 && Me.Tries < MaxTries)
	{
		return Placing::Later; // the answers so far are remembered, so asking again gets further
	}
	Me.Tries = 0;
	const Belief* Target = Me.Mind.Find(Me.Focus);
	const bool bUnknownGround = Me.Node == NoId || Threats.empty() || Threats[0].Node == NoId;
	if (!Found.IsFound() && !(Target && (Where == Spot::Melee || (Where == Spot::Attack && bUnknownGround))))
	{
		return Placing::Failed;
	}
	Me.Goes = std::move(Found);
	Me.GoesFor = Where;
	Me.GoesAgainst = Threats.empty() ? Me.Input.Position : Where == Spot::Post ? ExpectedThreat(Me).Position : Threats[0].Position;
	Me.ChosenAt = Time;
	Me.bArrived = false;
	Me.bDucking = false;
	if (Me.Goes.IsFound())
	{
		SetPath(Me);
		return Placing::Done;
	}
	// The map knows no way, so head straight for the target and let the game find out how close one can get.
	const double Gap = Where == Spot::Attack ? 0.8 * Query.BestRange : Rights.Holds(Id, Me.Focus, AttackKind::Melee) ? 0.0 : 500.0;
	const Vec3 Ahead = Target->Position - Me.Input.Position;
	Me.Path.assign(1, Me.Input.Position + Ahead * std::max(0.0, 1.0 - Gap / std::max(Length(Ahead), 1.0)));
	Me.NextPoint = 0;
	Me.StagePoint = -1;
	Me.ClosestYet = Infinite;
	Me.ProgressAt = Time;
	return Placing::Done;
}

Place Battle::FindSearchSpot(const Agent& Me, AgentId, const PlaceQuery& Query, Tracer& Trace)
{
	// Gather what all beliefs say into areas, then go where the chance of finding someone is best for the time it takes.
	const auto KeyOf = [](const Vec3& At)
	{
		const auto Cell = [](double Value, double Size) { return std::int64_t(std::floor(Value / Size)) & 0x1FFFFF; };
		return Cell(At.X, SearchCell) | (Cell(At.Y, SearchCell) << 21) | (Cell(At.Z, 300.0) << 42);
	};
	Areas.clear();
	for (const Belief& Known : Me.Mind.All())
	{
		for (const BeliefCell& Cell : Known.Cells)
		{
			if (const MapNode* Node = Terrain.Find(Cell.Node); Node && !Known.bVisible)
			{
				Areas.push_back({KeyOf(Node->Position), Cell.Mass * Known.Confidence, Cell.Mass, Cell.Node});
			}
		}
	}
	std::sort(Areas.begin(), Areas.end(), [](const SearchArea& A, const SearchArea& B)
	{ return A.Key != B.Key ? A.Key < B.Key : A.Most != B.Most ? A.Most > B.Most : A.Node < B.Node; });
	std::size_t Count = 0;
	for (const SearchArea& Each : Areas)
	{
		if (Count && Areas[Count - 1].Key == Each.Key)
		{
			Areas[Count - 1].Mass += Each.Mass;
		}
		else
		{
			Areas[Count++] = Each;
		}
	}
	Areas.resize(Count);
	AreaAt.Begin(Terrain.All().Slots());
	for (std::size_t I = 0; I < Count; ++I)
	{
		AreaAt.Set(Pool<MapNode>::SlotOf(Areas[I].Node), std::int32_t(I));
	}
	NodeId Best = NoId;
	double BestValue = 0.0;
	Terrain.Flood(Query.From, Query.MaxTravel, [](int, const MapLink& Way) { return Way.Length; }, [&](int Slot, double Cost)
	{
		if (AreaAt.Has(Slot))
		{
			const SearchArea& Area = Areas[std::size_t(AreaAt[Slot])];
			double Value = Area.Mass / (Cost + 400.0);
			for (const NodeId Other : Query.Taken)
			{
				const MapNode* Node = Terrain.Find(Other);
				Value *= Node && Distance(Node->Position, Terrain.All().At(Slot)->Position) < 1.5 * SearchCell ? 0.3 : 1.0; // somebody else is on it
			}
			if (Value > BestValue)
			{
				BestValue = Value;
				Best = Area.Node;
			}
		}
		return false;
	});
	return Best == NoId ? Place() : Terrain.FindRoute(Query, Best, Trace);
}

/** Turns a route of many nodes into few waypoints between which the shortest walk is the route itself. */
void Battle::SetPath(Agent& Me)
{
	Me.Path.clear();
	Me.NextPoint = 0;
	Me.StagePoint = -1;
	Me.ClosestYet = Infinite;
	Me.ProgressAt = Time;
	const std::vector<NodeId>& Route = Me.Goes.Route;
	const auto At = [&](std::size_t I) { return Terrain.Find(Route[I])->Position; };
	const bool bStages = Me.GoesFor == Spot::Flank && Me.Task.Task == Role::Flank && Me.Task.GoAt > Time && Me.Goes.LastHidden >= 0;
	if (bStages && Me.Goes.LastHidden == 0)
	{
		Me.Path.push_back(At(0)); // everything ahead is in view, so wait right here
		Me.StagePoint = 0;
	}
	std::size_t From = 0;
	double Walked = 0.0;
	for (std::size_t I = 1; I < Route.size(); ++I)
	{
		Walked += Distance(At(I - 1), At(I));
		const bool bStage = bStages && int(I) == Me.Goes.LastHidden;
		const bool bLast = I + 1 == Route.size();
		const double Ahead = bLast ? 0.0 : Walked + Distance(At(I), At(I + 1));
		if (bLast || bStage || Ahead > 1000.0 || Ahead > 1.05 * Distance(At(From), At(I + 1)))
		{
			Me.Path.push_back(At(I));
			Me.StagePoint = bStage ? int(Me.Path.size()) - 1 : Me.StagePoint;
			From = I;
			Walked = 0.0;
		}
	}
	if (Me.Path.empty())
	{
		Me.Path.push_back(At(Route.size() - 1));
	}
}

void Battle::ReportReady(Agent& Me, AgentId Id)
{
	if (!Me.bReady && Time - Me.ReportedAt > 4.0)
	{
		Message Text;
		Text.Kind = MessageKind::Ready;
		Speak(Id, Text, CalloutKind::InPosition, true);
		Me.ReportedAt = Time;
	}
}

bool Battle::FinishAction(AgentId Who, std::uint32_t Serial, bool bSuccess)
{
	Agent* Me = Agents.Get(Who);
	if (!Me || Me->Out.Serial != Serial || Me->Action < 0 || Me->Goal < 0)
	{
		return false;
	}
	Me->Unanswered = 0;
	if (!bSuccess)
	{
		BuildActions(*Me);
		Fail(*Me, Who, Me->Action);
	}
	else if (Me->Step + 1 >= Me->Steps.Count)
	{
		Me->GoalRested[std::size_t(Me->Goal)] = Time + TypeOf(*Me).Rules.Goals[std::size_t(Me->Goal)].Rest;
		Me->ActionBlocked[std::size_t(Me->Action)] = Time + (Me->Out.Do == Verb::Throw ? TypeOf(*Me).Rules.Actions[std::size_t(Me->Action)].RetryAfter : 0.0);
		Me->Steps = {};
		Me->Action = -1;
	}
	Squad* Group = SquadOf(*Me);
	if (Me->Out.Do == Verb::Throw && Group)
	{
		Group->ThrownAt = Time;
	}
	Me->NextThink = Time;
	return true;
}

void Battle::Drive(Agent& Me, AgentId Id)
{
	Order& Out = Me.Out;
	const Archetype& Type = TypeOf(Me);
	const Verb Was = Out.Do;
	const Order Previous = Out;
	const bool bWorking = Me.Goal >= 0 && Me.Action >= 0 && !Me.Input.bDowned;
	Out = {};
	Out.Serial = Previous.Serial;
	Out.LookAt = Me.Input.Position + Me.Input.Facing * 500.0;
	if (!bWorking)
	{
		Me.Path.clear();
		return;
	}
	const ActionDef& Doing = Type.Rules.Actions[std::size_t(Me.Action)];
	const Belief* Target = Me.Mind.Find(Me.Focus);
	if (Type.bHasGun && !(Target && Target->bVisible))
	{
		// Whoever shows up while the one we are after is out of sight gets shot at.
		for (const Belief& Known : Me.Mind.All())
		{
			Target = Known.bVisible && (!Target || !Target->bVisible || Distance(Known.Position, Me.Input.Position)
				< Distance(Target->Position, Me.Input.Position)) ? &Known : Target;
		}
	}
	Out.bActive = true;
	Out.Goal = Me.Goal;
	Out.Action = Me.Action;
	Out.Do = Doing.Do;
	if (Doing.Do == Verb::Melee && !Rights.Holds(Id, Me.Focus, AttackKind::Melee))
	{
		Out.Do = Verb::None; // somebody else's turn
		Me.NextThink = Time;
	}
	Out.Target = Target ? Target->Enemy : NoId;
	Out.Ally = Doing.Where == Spot::Ally || Doing.Do == Verb::Revive ? DownedAlly(Me) : NoId;

	// ---- where to
	if (Doing.Where != Spot::Here && Me.GoesFor == Doing.Where && !Me.Path.empty() && !Me.bArrived)
	{
		while (Me.NextPoint < int(Me.Path.size()) && IsNear(Me.Input.Position, Me.Path[std::size_t(Me.NextPoint)], Reached))
		{
			if (Me.NextPoint == Me.StagePoint && Time < Me.Task.GoAt)
			{
				ReportReady(Me, Id);
				// Whoever is discovered need not wait for the others.
				if (!(Target && Target->bVisible) || Distance(Target->Position, Me.Input.Position) > 1500.0)
				{
					break;
				}
			}
			Me.StagePoint = Me.NextPoint == Me.StagePoint ? -1 : Me.StagePoint;
			++Me.NextPoint;
			Me.ClosestYet = Infinite;
			Me.ProgressAt = Time;
		}
		if (Me.NextPoint >= int(Me.Path.size()))
		{
			Me.bArrived = true;
			Me.NextThink = Time;
		}
		else
		{
			Out.bMove = Me.NextPoint != Me.StagePoint || !IsNear(Me.Input.Position, Me.Path[std::size_t(Me.NextPoint)], Reached);
			Out.Destination = Me.Path[std::size_t(Me.NextPoint)];
			Out.FinalDestination = Me.Path.back();
			const double Left = Distance(Me.Input.Position, Out.Destination);
			Out.WayLeft = Me.Goes.IsFound() ? Left : -1.0;
			for (std::size_t I = std::size_t(Me.NextPoint) + 1; I < Me.Path.size(); ++I)
			{
				Out.WayLeft += Distance(Me.Path[I - 1], Me.Path[I]);
			}
			if (Left < Me.ClosestYet - 20.0 || !Out.bMove || Me.Input.bMovedByOthers)
			{
				Me.ClosestYet = Left;
				Me.ProgressAt = Time;
			}
			else if (Time - Me.ProgressAt > StuckAfter)
			{
				BuildActions(Me);
				Fail(Me, Id, Me.Action);
				Me.NextThink = Time;
			}
		}
	}
	if (Doing.Where == Spot::Melee && Target && Target->bVisible && Rights.Holds(Id, Me.Focus, AttackKind::Melee)
		&& Distance(Target->Position, Me.Input.Position) < 600.0)
	{
		Out.bMove = true;
		Out.Destination = Out.FinalDestination = Target->Position; // close enough to simply go for it
		Out.WayLeft = -1.0;
	}

	// ---- how to fight on the way
	const bool bHolds = Target && Rights.Holds(Id, Target->Enemy, AttackKind::Ranged);
	const bool bStaging = Doing.Where == Spot::Flank && Me.StagePoint >= 0;
	const bool bVisible = Target && Target->bVisible;
	const bool bShoots = Type.bHasGun && Me.Input.Ammo > 0.0 && Target && Distance(Target->Position, Me.Input.Position) <= Type.MaxRange;
	const bool bAttacks = Doing.Do == Verb::Fire || Doing.Do == Verb::Suppress;
	Out.LookAt = Target && (bVisible || !Out.bMove || bAttacks) ? Target->Position : Out.bMove ? Out.Destination : Out.LookAt;
	Out.bMayFire = bShoots && Doing.Do != Verb::Reload && ((bVisible && !bStaging) || Doing.Do == Verb::Suppress);
	Out.bAimToHit = bHolds;
	if (Waits(Me) && bVisible && Doing.Do != Verb::Suppress)
	{
		// Whoever lies in wait lets the enemy come until a comrade can shoot as well, but not for long.
		Me.InSightSince = Time - Me.InSightAt > 3.0 ? Time : Me.InSightSince;
		Me.InSightAt = Time;
		bool bOpens = Time - Me.InSightSince > 2.0 || Me.Suppression > 0.02 || Distance(Target->Position, Me.Input.Position) < 700.0;
		bool bAlone = true;
		ForEachMember(Me.Squad, [&](Agent& Other, AgentId)
		{
			const Belief* Known = &Other == &Me ? nullptr : Other.Mind.Find(Target->Enemy);
			bOpens |= Known && Known->bVisible && CanHear(Me, Other);
			bAlone &= &Other == &Me || Other.Input.bDowned;
		});
		bOpens |= bAlone;
		Me.InSightSince = bOpens ? Never : Me.InSightSince;
		Out.bMayFire &= bOpens;
	}

	// ---- cover: step out to shoot, duck to reload or when it gets too hot
	const MapNode* Cover = Terrain.Find(Me.Goes.Node);
	const MapNode* Peek = Terrain.Find(Me.Goes.Peek);
	if ((Has(Me.Facts, Fact::InCover) || (Waits(Me) && Has(Me.Facts, Fact::AtPost))) && Doing.Where == Spot::Here && Cover && Peek)
	{
		// Heads go down under heavy fire, but only for a moment: whoever stays down gets overrun.
		const bool bClose = Target && Distance(Target->Position, Me.Input.Position) < 900.0;
		const double Since = Time - Me.PoseSince;
		const bool bPinned = !bClose && Me.Suppression > 0.7 ? (Me.bDucking ? Since < 1.0 : Since > 2.0) : Me.bDucking && Since < 0.5;
		// Shooting over cover is safe at any range, but around a corner the whole body shows: wait there until it pays,
		// and only glance when nobody has seen or heard anything for a while.
		const bool bWorthIt = Target && (Distance(Target->Position, Me.Input.Position) < 1.5 * Type.BestRange
			|| (Me.Task.Task == Role::Overwatch && Time - Target->ObservedAt > 2.5));
		const bool bHides = !bAttacks && Peek != Cover && !bWorthIt;
		const bool bBusy = bHides || Doing.Do == Verb::Reload || Doing.Duration > 0.0 || Me.Input.Ammo <= 0.0 || (!bHolds && Doing.Do == Verb::Fire);
		if (Me.bDucking != (bBusy || bPinned))
		{
			Me.bDucking = !Me.bDucking;
			Me.PoseSince = Time;
		}
		Out.Destination = Out.FinalDestination = Me.bDucking ? Cover->Position : Peek->Position;
		Out.bMove = !IsNear(Me.Input.Position, Out.Destination, 0.4 * Reached);
		Out.WayLeft = Distance(Me.Input.Position, Out.Destination);
		Out.bCrouch = Me.bDucking;
		Out.bMayFire &= !Me.bDucking;
	}
	else if (Doing.Do == Verb::Reload || Me.GoesFor == Spot::Retreat)
	{
		Out.bCrouch = !Out.bMove;
	}
	Out.WayLeft = Out.bMove ? Out.WayLeft : 0.0;
	if (Previous.Serial == Out.Serial && Previous.bActive && Was == Out.Do)
	{
		return;
	}
	// ---- say what is about to happen, so that players can react to it
	if (Doing.Do == Verb::Suppress)
	{
		SayAloud(CalloutKind::Suppressing, Id, Me.Focus);
	}
	else if (Doing.Do == Verb::Reload)
	{
		SayAloud(CalloutKind::Reloading, Id, NoId);
	}
	else if (Doing.Do == Verb::Throw)
	{
		SayAloud(CalloutKind::Throwing, Id, Me.Focus);
	}
	else if (Doing.Where == Spot::Flank)
	{
		const Vec3 Ahead = Target ? Target->Position - Me.Input.Position : Vec3{};
		const bool bLeft = Me.Task.Side ? Me.Task.Side > 0 : CrossZ(Ahead, Me.Goes.IsFound() && Terrain.Find(Me.Goes.Node)
			? Terrain.Find(Me.Goes.Node)->Position - Me.Input.Position : Vec3{}) < 0.0;
		SayAloud(bLeft ? CalloutKind::FlankingLeft : CalloutKind::FlankingRight, Id, Me.Focus);
	}
	else if (Doing.Where == Spot::Retreat)
	{
		SayAloud(CalloutKind::FallingBack, Id, NoId);
	}
	else if (Doing.Where == Spot::Ally)
	{
		SayAloud(CalloutKind::Rescuing, Id, NoId);
	}
	else if (Doing.Where == Spot::Post)
	{
		SayAloud(CalloutKind::HoldingPosition, Id, NoId);
	}
	else if (Doing.Where == Spot::Search)
	{
		SayAloud(CalloutKind::LostTarget, Id, Me.Focus);
	}
}

// ---------------------------------------------------------------- explaining

namespace
{
const char* NameOf(Source Value)
{
	constexpr const char* Names[] = {"sight", "a glimpse", "sound", "being hit", "a report", "a hint"};
	return Names[std::size_t(Value)];
}

template <class... Args>
void Append(std::string& Text, const char* Format, Args... Values)
{
	char Buffer[256];
	const int Size = std::snprintf(Buffer, sizeof(Buffer), Format, Values...);
	Text.append(Buffer, std::size_t(std::clamp(Size, 0, int(sizeof(Buffer)) - 1)));
}
}

std::string Battle::Describe(const LogEntry& Entry) const
{
	std::string Text;
	const Agent* Me = Agents.Get(Entry.Agent);
	const Domain* Rules = Me ? &TypeOf(*Me).Rules : nullptr;
	const auto Goal = [&](int I) { return Rules && I >= 0 && I < int(Rules->Goals.size()) ? Rules->Goals[std::size_t(I)].Name.c_str() : "nothing"; };
	Append(Text, "%.1fs ", Entry.Time);
	switch (Entry.Kind)
	{
	case LogKind::Saw: Append(Text, "saw enemy %d at %.0f m", Entry.A, Entry.Value / 100.0); break;
	case LogKind::Lost: Append(Text, "lost sight of enemy %d", Entry.A); break;
	case LogKind::Heard: Append(Text, "learned about enemy %d from %s, off by up to %.0f m", Entry.A, NameOf(Source(Entry.B)), Entry.Other / 100.0); break;
	case LogKind::Told: Append(Text, "was told about enemy %d, %.1f s old", Entry.A, Entry.Value); break;
	case LogKind::Hit: Append(Text, "was hit by enemy %d", Entry.A); break;
	case LogKind::Goal: Append(Text, "goal %s (%.2f) over %s (%.2f)", Goal(Entry.A), Entry.Value, Goal(Entry.B), Entry.Other); break;
	case LogKind::Plan: Append(Text, "planned %d steps for %s, cost %.1f", Entry.B, Goal(Entry.A), Entry.Value); break;
	case LogKind::Failed: Append(Text, "could not do %s", Rules && Entry.A >= 0 && Entry.A < int(Rules->Actions.size()) ? Rules->Actions[std::size_t(Entry.A)].Name.c_str() : "?"); break;
	case LogKind::Duty: Append(Text, "ordered to %s%s", reuse::tacticalai::NameOf(Role(Entry.A)), Entry.B > 0 ? " left" : Entry.B < 0 ? " right" : ""); break;
	case LogKind::Tactic: Append(Text, "decided on %s (%.2f)", reuse::tacticalai::NameOf(Tactic(Entry.A)), Entry.Value); break;
	case LogKind::Go: Append(Text, "gave the signal with %d of %d flankers in position", Entry.A, Entry.B); break;
	}
	return Text;
}

std::string Battle::Explain(AgentId Who) const
{
	std::string Text;
	const Agent* Me = Agents.Get(Who);
	if (!Me)
	{
		return "no such agent";
	}
	const Archetype& Type = TypeOf(*Me);
	const Squad* Group = SquadOf(*Me);
	Append(Text, "%s, role %s", Type.Name.substr(0, 60).c_str(), reuse::tacticalai::NameOf(Me->Task.Task));
	if (Group)
	{
		Append(Text, "%s, squad tactic %s", Group->Leader == Who ? " (leader)" : "", reuse::tacticalai::NameOf(Group->Current));
	}
	if (Me->Goal < 0 || Me->Action < 0)
	{
		Text += ". Nothing to do.";
	}
	else
	{
		const GoalDef& Goal = Type.Rules.Goals[std::size_t(Me->Goal)];
		Append(Text, ". Goal %s %.2f", Goal.Name.substr(0, 60).c_str(), Me->GoalScore);
		if (Me->NextBest >= 0)
		{
			Append(Text, ", next best %s %.2f", Type.Rules.Goals[std::size_t(Me->NextBest)].Name.substr(0, 60).c_str(), Me->NextBestScore);
		}
		Text += ". Because";
		for (const Consideration& Each : Goal.Inputs)
		{
			Append(Text, " %s=%.2f", reuse::tacticalai::NameOf(Each.Input), Me->Axes[std::size_t(Each.Input)]);
		}
		Text += ". Plan:";
		for (int I = 0; I < Me->Steps.Count; ++I)
		{
			Append(Text, I == Me->Step ? " [%s]" : " %s", Type.Rules.Actions[std::size_t(Me->Steps.Steps[std::size_t(I)])].Name.substr(0, 60).c_str());
		}
		Text += ".";
	}
	if (const Belief* Target = Me->Mind.Find(Me->Focus))
	{
		Append(Text, " Enemy %d: confidence %.2f, %s", Target->Enemy, Target->Confidence, Target->bVisible ? "in sight" : "last known");
		if (!Target->bVisible)
		{
			Append(Text, " %.1f s ago from %s, give or take %.0f m", Time - Target->ObservedAt, NameOf(Target->How), Target->Uncertainty / 100.0);
		}
		Text += ".";
	}
	for (const LogEntry& Entry : RecentLog(Who, 14))
	{
		Text += "\n  " + Describe(Entry);
	}
	return Text;
}
}
