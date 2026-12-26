#pragma once

#include "Core/PlayerModel.h"
#include "Core/TacticalKnowledge.h"
#include "Core/TacticalSquad.h"

namespace reuse::tacticalai
{
struct BattleSettings
{
	MapSettings Map;
	KnowledgeSettings Knowledge;
	TokenSettings Tokens;
	AdaptationSettings Adaptation;
	double ThinkEvery = 0.25;  // seconds between decisions of one agent; surprises are handled at once
	int MaxThinksPerStep = 8;
	int NodesPerStep = 3000;   // map nodes to search per step; whoever is still to think then has to wait for the next one
	int SightTraces = 60;      // line traces per step to look for enemies
	int MapTraces = 80;        // line traces per step to read the map and to check places
	bool bCoordinate = true;   // false: everybody fights alone and says nothing
	int ExpectedEnemies = 0;   // how many squads reckon with before they have met them; 0: as many as they are themselves
	std::uint64_t Seed = 1;
};

/** What the game says about one agent. */
struct AgentInput
{
	Vec3 Position; // feet
	Vec3 Facing{1.0, 0.0, 0.0};
	double EyeHeight = 150.0; // above the feet; lower while ducking, and then nothing is seen over the cover
	double Health = 1.0; // 0 to 1
	double Ammo = 1.0;   // share of the magazine
	bool bHasReserve = true;
	int Throwables = 0;
	bool bDowned = false; // alive, but only an ally can get them up
	bool bMovedByOthers = false; // for a moment, for instance to free it: no progress is no reason to give up
};

/** The truth about one enemy. Agents get to know it only through their senses. */
struct EnemyInput
{
	Vec3 Position; // feet
	Vec3 Velocity;
	double Height = 180.0;
	bool bHidden = false; // cloaked: nobody can see it and nobody gets a hint, but it is still heard and felt
};

/** What an agent should be doing right now. */
struct Order
{
	std::uint32_t Serial = 0;  // changes with every new action; quote it in FinishAction
	bool bActive = false;      // false: nothing tactical to do, the game may do as it likes with the agent
	Verb Do = Verb::None;
	int Goal = -1;             // indexes into the archetype's Domain
	int Action = -1;
	bool bMove = false;
	Vec3 Destination;          // the next waypoint; walk there by the usual shortest way
	Vec3 FinalDestination;
	double WayLeft = 0.0;      // cm to FinalDestination; negative when it just heads straight for its target without knowing a way
	Vec3 LookAt;
	EnemyId Target = NoId;
	AgentId Ally = NoId;       // the comrade to help up
	bool bMayFire = false;     // shoot when there is a line of fire, also while moving
	bool bAimToHit = false;    // false: shoot to scare; somebody else holds the right to hit this enemy
	bool bCrouch = false;
};

enum class CalloutKind : std::uint8_t
{
	Contact, LostTarget, TargetDown, FlankingLeft, FlankingRight, InPosition, Go, Suppressing, HoldingPosition, FallingBack,
	ManDown, Reloading, Throwing, Rescuing, NewLeader, Count
};
const char* NameOf(CalloutKind Value);

/** Something an agent says out loud, for players to hear. */
struct Callout
{
	CalloutKind Kind = CalloutKind::Contact;
	AgentId Speaker = NoId;
	EnemyId Enemy = NoId;
	Vec3 Position;
	double Time = 0.0;
};

enum class LogKind : std::uint8_t { Saw, Lost, Heard, Told, Hit, Goal, Plan, Failed, Duty, Tactic, Go };
struct LogEntry
{
	double Time = 0.0;
	AgentId Agent = NoId;
	LogKind Kind = LogKind::Saw;
	int A = -1;
	int B = -1;
	double Value = 0.0;
	double Other = 0.0;
};

struct Duty
{
	Role Task = Role::None;
	int Side = 0;
	double GoAt = Never;       // flankers and rushers wait for this moment; the signal moves it forward
	double ConfirmedAt = Never;
	NodeId Watch = NoId;       // where the enemy is expected to come through
	NodeId Post = NoId;        // from where to receive it
	Vec3 Rally;                // the middle of the squad when the order was given
};

/** Read-only view of an agent, for debugging and presentation. */
struct AgentView
{
	const Knowledge* Mind = nullptr;
	const Order* Current = nullptr;
	const Duty* Task = nullptr;
	const std::vector<Vec3>* Path = nullptr;
	double Morale = 0.0;
	double Suppression = 0.0;
	EnemyId Focus = NoId;
	FactSet Facts = 0;
	bool bLeader = false;
	Tactic SquadTactic = Tactic::None;
	int Unanswered = 0; // blows, reloads and the like that ran out of time since FinishAction was last called
};

/** All squads of one side and what they know, plan and do. Copying it copies the whole situation. */
class Battle
{
public:
	explicit Battle(const BattleSettings& InSettings = {});

	/** Returns its index. Problems with its rules are reported by Domain::Problems; agents of a broken kind stay idle. */
	int AddArchetype(const Archetype& NewKind);
	/** Squad -1 means alone. Returns NoId when the archetype or the position is unusable. */
	AgentId AddAgent(int KindIndex, int SquadId, const AgentInput& Input);
	bool RemoveAgent(AgentId Who, bool bDied);
	bool SetAgent(AgentId Who, const AgentInput& Input);
	/** Adds the enemy when it is new. Ids are chosen by the caller and must not be negative. One who returns under the
	 * same id, like a player with a new body, is still known by their habits. */
	bool SetEnemy(EnemyId Foe, const EnemyInput& Input);
	/** Only agents that see it happen know that an enemy died. */
	bool RemoveEnemy(EnemyId Foe, bool bDied);

	/** A sound made by an enemy that carries Radius cm in the open. It follows walkable space and is dampened by walls.
	 * It is heard during the next steps, a few sounds in each. */
	void ReportNoise(EnemyId Foe, const Vec3& Position, double Radius);
	void ReportHit(AgentId Who, EnemyId By, double Damage);
	/** Bullets passed close by. Amount 1 pins an agent down completely. */
	void ReportNearMiss(AgentId Who, double Amount);
	/** Lets the game tell an agent something directly. */
	void Tell(AgentId Who, const Evidence& News);
	/** Sets a fact of the game's own, FirstCustomFact or above. */
	bool SetFact(AgentId Who, int CustomFact, bool bValue);
	/** The game carried out the action of the order with this serial, or could not. Late answers are ignored. */
	bool FinishAction(AgentId Who, std::uint32_t Serial, bool bSuccess);

	/** Squads know how many opponents came, for example how many players there are, but not where or how they are. */
	void SetExpectedEnemies(int Count) { Settings.ExpectedEnemies = Count; }

	/** Senses, thinks and updates orders. Time must not go backwards. */
	void Step(double Now, WorldQuery& World);

	TacticalMap& Map() { return Terrain; }
	const TacticalMap& Map() const { return Terrain; }
	const Order* GetOrder(AgentId Who) const;
	AgentView View(AgentId Who) const;
	const Archetype* KindOf(AgentId Who) const;
	const AttackTokens& Tokens() const { return Rights; }
	const PlayerModel* ModelOf(EnemyId Foe) const;
	const BattleSettings& GetSettings() const { return Settings; }
	/** What was said since the last call. */
	std::vector<Callout> TakeCallouts() { return std::exchange(Said, {}); }
	/** Why an agent is doing what it does, in words. */
	std::string Explain(AgentId Who) const;
	std::vector<LogEntry> RecentLog(AgentId Who, int MaxCount) const;
	/** Traces used by the last step. */
	int TracesUsed() const { return LastTraces; }
	/** Map nodes searched by the last step. */
	int NodesUsed() const { return LastNodes; }

private:
	struct SightMeter
	{
		EnemyId Enemy = NoId;
		double Level = 0.0;
		double CheckedAt = Never;
		double ShownAt = Never;
		bool bSeeing = false;
		bool bGlimpsed = false;
	};
	struct Shared { EnemyId Enemy; double Time; };
	struct Agent
	{
		int Kind = 0;
		int Squad = NoId;
		AgentInput Input;
		NodeId Node = NoId;
		Knowledge Mind;
		std::vector<SightMeter> Meters; // for each slot in Enemies
		std::vector<Shared> LastShared;
		double SpeaksUntil = Never;
		double Suppression = 0.0;
		double Morale = 1.0;
		Duty Task;
		bool bReady = false;          // a flanker whose report of being in position arrived
		double ReportedAt = Never;
		double InSightAt = Never;     // last time an enemy walked into its ambush
		double InSightSince = Never;  // and since when that one has been spared
		EnemyId Focus = NoId;
		FactSet CustomFacts = 0;
		FactSet Facts = 0;
		std::array<double, std::size_t(Axis::Count)> Axes{};
		// what it is doing
		int Goal = -1;
		double GoalSince = Never;
		double GoalScore = 0.0;
		int NextBest = -1;
		double NextBestScore = 0.0;
		Plan Steps;
		int Step = 0;
		int Action = -1;
		double ActionSince = Never;
		int Unanswered = 0;           // see AgentView
		double Tallest = 0.0;         // the height of its eyes while it stands
		double PlannedAt = Never;
		std::vector<double> ActionBlocked;
		std::vector<double> GoalRested;
		// where it is going
		Place Goes;
		Spot GoesFor = Spot::Here;
		Vec3 GoesAgainst;             // where the target was believed to be when the place was chosen
		double ChosenAt = Never;
		int Tries = 0;
		std::vector<Vec3> Path;
		int NextPoint = 0;
		int StagePoint = -1;          // where a flanker waits, out of sight
		bool bArrived = false;
		bool bDucking = false;
		double PoseSince = Never;
		double ClosestYet = Infinite; // to the next waypoint, to notice being stuck
		double ProgressAt = Never;
		Order Out;
		double NextThink = Never;
		double LastThought = Never;
		double NextHint = Never;
	};
	struct Enemy
	{
		EnemyId Id = NoId;
		EnemyInput Truth;
		PlayerModel Habits;
		double NoiseAt = Never;
		double NoiseRadius = 0.0;
		Vec3 NoisePosition;
		bool bNoisePending = false; // nobody has heard it yet
		// what agents saw during this step
		double SeenRange = Infinite;
		Vec3 SeenFrom;
		NodeId LastPassage = NoId;
		double PassageAt = Never;
	};
	struct Squad
	{
		int Id = NoId;
		AgentId Leader = NoId;
		bool bHadLeader = false;
		double LeadsFrom = Never;
		Tactic Current = Tactic::None;
		double Since = Never;
		double NextPlan = Never;
		double AttackSince = Never;
		double ReadyAt = Never;   // since when a flanker has been waiting for the signal
		Vec3 TargetAnchor;        // where the target has been staying
		double SettledSince = Never;
		double Coming = 0.7;      // see SquadView; until somebody has been seen, expect them to come
		double GoneAt = Never;    // when the synchronised attack was launched
		double MetAt = Never;     // when the present fight began
		double ContactAt = Never; // when somebody last saw an enemy, as far as the leader knows
		double Patience = 1.0;    // see SquadView
		int Losses = 0;
		int Kills = 0;            // during the present fight, as far as the leader knows
		double ThrownAt = Never;
		NodeId Watch = NoId;
		Vec3 Rally;
		std::vector<std::pair<AgentId, NodeId>> Posts;
		int Tries = 0;
	};
	enum class MessageKind : std::uint8_t { Contact, EnemyDown, Duty, Ready, Go };
	struct Message
	{
		MessageKind Kind = MessageKind::Contact;
		AgentId From = NoId;
		AgentId To = NoId; // NoId: the whole squad
		double ArrivesAt = 0.0;
		Evidence News;
		Duty Task;
		int Hop = 0;
	};
	enum class Placing : std::uint8_t { Done, Later, Failed };

	// senses
	void Look(WorldQuery& World);
	void LookAt(Agent& Viewer, AgentId Id, int EnemySlot, WorldQuery& World);
	void Listen(std::int64_t MaxWalked);
	void Hear(const Enemy& Maker);
	void WatchHabits(double Elapsed);
	void GiveHints();
	Vec3 Blur(const Vec3& Position, double Error);
	// communication
	bool CanHear(const Agent& Listener, const Agent& Speaker) const;
	void Speak(AgentId From, Message Text, CalloutKind Phrase, bool bAloud);
	void SayAloud(CalloutKind Phrase, AgentId Speaker, EnemyId About);
	void DeliverMessages();
	void ShareNews(Agent& Speaker, AgentId Id);
	// squads
	Squad* SquadOf(const Agent& Member);
	const Squad* SquadOf(const Agent& Member) const;
	template <class Fn>
	void ForEachMember(int SquadId, Fn&& Do)
	{
		for (int Slot = 0; Slot < Agents.Slots() && SquadId != NoId; ++Slot)
		{
			if (Agent* Member = Agents.At(Slot); Member && Member->Squad == SquadId)
			{
				Do(*Member, Agents.IdAt(Slot));
			}
		}
	}
	void ChooseLeader(Squad& Group);
	void CountKill(const Agent& Member, AgentId Id);
	/** Gives the signal when it is time. Plans as well when that is due and allowed; returns whether it did. */
	bool Command(Squad& Group, bool bMayPlan, Tracer& Trace);
	void PlanAmbush(Squad& Group, const SquadView& Situation, Tracer& Trace);
	void Launch(Agent& Flanker, double GoAt);
	void SynchroniseAttack(Squad& Group);
	// thinking
	void Think(Agent& Me, AgentId Id, WorldQuery& World, Tracer& Trace);
	void RuleOutSeenPlaces(Agent& Me, WorldQuery& World, Tracer& Trace);
	void ChooseFocus(Agent& Me);
	void CollectThreats(const Agent& Me);
	void ReadAxes(Agent& Me, Tracer& Trace);
	void ReadFacts(Agent& Me, AgentId Id, Tracer& Trace);
	int ChooseGoal(Agent& Me) const;
	void BuildActions(const Agent& Me);
	void Decide(Agent& Me, AgentId Id, Tracer& Trace);
	bool UpdatePlan(Agent& Me, AgentId Id, int Goal);
	void Fail(Agent& Me, AgentId Id, int Which);
	bool IsStillGood(const Agent& Me, Tracer& Trace);
	bool CanShootFrom(const Agent& Me, NodeId Where, Tracer& Trace);
	Threat ExpectedThreat(const Agent& Me) const;
	bool Waits(const Agent& Me) const;
	double UsefulRange(const Agent& Me) const;
	Placing FindSpot(Agent& Me, AgentId Id, Spot Where, Tracer& Trace);
	Place FindSearchSpot(const Agent& Me, AgentId Id, const PlaceQuery& Query, Tracer& Trace);
	void SetPath(Agent& Me);
	void ReportReady(Agent& Me, AgentId Id);
	void Drive(Agent& Me, AgentId Id);
	AgentId DownedAlly(const Agent& Me) const; // the closest
	void Note(AgentId Who, LogKind What, int A = -1, int B = -1, double Value = 0.0, double Other = 0.0);
	std::string Describe(const LogEntry& Entry) const;
	Enemy* FindEnemy(EnemyId Id);
	const Archetype& TypeOf(const Agent& Me) const { return Kinds[std::size_t(Me.Kind)]; }

	BattleSettings Settings;
	TacticalMap Terrain;
	std::vector<Archetype> Kinds;
	std::vector<bool> KindWorks;
	Pool<Agent> Agents;
	std::vector<Enemy> Enemies; // unused slots have Id NoId
	std::vector<std::pair<EnemyId, PlayerModel>> Departed; // the habits of enemies who are gone, oldest first
	std::vector<Squad> Squads;
	std::vector<Message> Messages;
	std::vector<Callout> Said;
	std::vector<LogEntry> Log; // a ring
	std::size_t LogNext = 0;
	AttackTokens Rights;
	Random Dice;
	double Time = Never;
	int PairCursor = 0;
	int ThinkCursor = 0;
	int LastTraces = 0;
	int LastNodes = 0;
	int NoiseCursor = 0;
	std::size_t SquadCursor = 0;

	// Working memory.
	KnowledgeScratch MindScratch;
	std::vector<std::uint8_t> Hopeless; // goals nothing can be done about, for the agent that thinks
	MarkSet<double> Heard; // walking distance from a noise
	Planner Plans;
	std::vector<PlannerAction> Actions;
	std::vector<Threat> Threats;
	std::vector<Threat> Expected;
	std::vector<NodeId> Taken;
	struct SearchArea { std::int64_t Key; double Mass; double Most; NodeId Node; };
	std::vector<SearchArea> Areas;
	MarkSet<std::int32_t> AreaAt;
};
}
