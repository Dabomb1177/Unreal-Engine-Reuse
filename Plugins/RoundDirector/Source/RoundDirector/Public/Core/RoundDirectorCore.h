#pragma once

#include "Core/RoundPacing.h"
#include "Core/RoundRandom.h"
#include "Core/RoundTuning.h"
#include "Core/SpawnSelector.h"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace reuse::rounddirector
{
/** Serial number, never used twice in one director, so late reports about old enemies are harmless. */
using EnemyId = std::uint64_t;

enum class RoundPhase : std::uint8_t
{
	Idle,
	Warmup,
	Active,
	Intermission,
	GameOver
};

enum class MatchEnd : std::uint8_t
{
	None,
	/** Nobody left standing. */
	Defeated,
	/** Nobody left connected. */
	Abandoned,
	/** FinalRound was beaten. */
	Completed
};

enum class PlayerCondition : std::uint8_t
{
	/** Not connected. */
	Absent,
	Fighting,
	/** Can be revived. */
	Down,
	/** Out until the game respawns them. Still part of the match. */
	Dead,
	/** Only watching. */
	Spectating
};

/** Why an enemy stands still, as far as others know. */
enum class StandReason : std::uint8_t
{
	Unknown,
	/** It is meant to: in a queue, in an attack, or held. */
	Waits,
	/** Something frees it, or looks after it and sees no reason to. */
	BeingFreed,
	/** It is stuck, and what could have freed it has given up. */
	GivenUp
};

/** What a host can learn about an enemy from whatever steers it and whoever frees it. */
struct EnemySigns
{
	/** Something steers it and says whether it wants it to move now, and how far its way still is. Negative: no way. */
	bool bSteered = false;
	bool bWantsToMove = false;
	double Remaining = 0;
	/** It stands behind others that wait or move. */
	bool bQueued = false;
	/** Something is there that would free it, and does so now. */
	bool bWatched = false;
	bool bBeingFreed = false;
	bool bGivenUp = false;
};
StandReason ReasonFrom(const EnemySigns& Signs);

struct PlayerView
{
	Vec3 Position;
	Vec3 Eye;
	Vec3 Forward;
	Vec3 Velocity;
};

/** Exact at every moment: Total == Owed + Pending + Alive + Killed + Refunded, Spawned == Alive + Killed + Recycled. */
struct RoundLedger
{
	/** Every enemy this round ever asked for. */
	int Total = 0;
	int Owed = 0;
	/** Ordered from the host and not confirmed yet. */
	int Pending = 0;
	int Alive = 0;
	int Killed = 0;
	/** Written off: too few players now, impossible to spawn, or lost too often. */
	int Refunded = 0;
	int Spawned = 0;
	/** Lost and owed again, or refunded when that happened too often. */
	int Recycled = 0;

	int Remaining() const { return Owed + Pending + Alive; }
};

enum class EventType : std::uint8_t
{
	RoundStarted,
	RoundEnded,
	/** Create the enemy, then call ConfirmSpawn or SpawnFailed. */
	SpawnEnemy,
	/** The enemy no longer counts. Remove it from the world. */
	RemoveEnemy,
	Drop,
	/** Enemies were written off because nothing could spawn. The map or the enemy class needs fixing. */
	Starved,
	GameOver
};

struct Event
{
	EventType Type = EventType::RoundStarted;
	int Round = 0;
	EnemyId Enemy = 0;
	/** False only when a round ended because too many of its enemies had to be let go. It will be played again. */
	bool bWon = true;
	/** Of the enemy, or -1. */
	int Archetype = -1;
	/** Index of the special round or of the drop kind, or -1. */
	int Index = -1;
	PointId Point = 0;
	SpawnTier Tier = SpawnTier::Normal;
	/** Who the enemy is meant for, or who earned the drop. */
	PlayerId Player = 0;
	Vec3 Position;
	double Health = 0;
	double Speed = 0;
};

/**
 * Runs the match. The host feeds it what happens in the world, calls Tick, then handles every event.
 * Reports about unknown players or enemies are ignored and return false.
 */
class Director
{
public:
	Director() { Configure(Tuning()); }

	/** Repairs and applies tuning and goes idle. Players and spawn points stay. Returns what was repaired. */
	std::vector<std::string> Configure(const Tuning& Values);
	const Tuning& GetTuning() const { return Rules; }

	/** Begins a new match, dropping the current one. */
	void Start(std::uint64_t Seed);
	/** Removes every enemy and goes idle. */
	void Stop();
	/** For testing: drops the current round and goes to this one. Returns false when no match runs. */
	bool SkipToRound(int Round);

	bool SetPlayer(PlayerId Id, PlayerCondition Condition);
	bool SetPlayerView(PlayerId Id, const PlayerView& View);
	/** 0 is empty, 1 is full. */
	bool SetPlayerAmmo(PlayerId Id, double Fraction);
	/** As a share of the player's full health. */
	bool ReportDamage(PlayerId Id, double Fraction);
	bool ReportNearMiss(PlayerId Id);

	SpawnSelector& Points() { return Selector; }
	const SpawnSelector& Points() const { return Selector; }
	void SetZoneOpen(ZoneId Zone, bool bOpen);

	bool ConfirmSpawn(EnemyId Id);
	bool SpawnFailed(EnemyId Id);
	bool SetEnemyPosition(EnemyId Id, const Vec3& Position);
	/** The enemy hurt a player, was hurt by one, or is busy on purpose. */
	bool ReportEnemyActivity(EnemyId Id);
	/** Holds until the next call. One that waits or is being freed gets more time, one that was given up gets less. */
	bool SetStandReason(EnemyId Id, StandReason Reason);
	bool EnemyKilled(EnemyId Id, PlayerId Killer, const Vec3& Position, WorldQuery& Query);
	/** It vanished without being killed. */
	bool EnemyLost(EnemyId Id);
	/** After loading into a world without the saved actors: owes every enemy again and marks every player absent. */
	void ForgetWorld();

	void Tick(double DeltaSeconds, WorldQuery& Query);
	/** Takes the oldest event. Returns false when there is none. */
	bool PopEvent(Event& Result);

	RoundPhase GetPhase() const { return Phase; }
	/** During an intermission: the last round did not count, and the next one is the same round again. */
	bool WillRepeat() const { return bRepeat && Phase == RoundPhase::Intermission; }
	MatchEnd GetMatchEnd() const { return Ending; }
	int GetRound() const { return Round; }
	/** Index of this round's special, or -1. */
	int GetSpecial() const { return Special; }
	int GetNextSpecial() const { return NextSpecial; }
	/** Until the next round starts. 0 while waiting for a player. */
	double GetTimeLeft() const { return TimeLeft; }
	const RoundLedger& GetLedger() const { return Ledger; }
	int GetParticipants() const { return Participants; }
	int GetFighting() const { return Fighting; }
	int GetConcurrentLimit() const;
	int GetOwed(int Archetype) const { return Kinds[Archetype].Owed; }
	/** How much of the time it may stand still an enemy has used up. 0 for an unknown one. */
	double GetStillSeconds(EnemyId Id) const;

	struct PlayerReport
	{
		PlayerCondition Condition = PlayerCondition::Absent;
		double Intensity = 0;
		PacePhase Pace = PacePhase::BuildUp;
		double SpawnRate = 1;
		int Enemies = 0;
		int Spawned = 0;
		/** No spawn point has been usable for this long. */
		double BlockedSeconds = 0;
	};
	PlayerReport GetPlayer(PlayerId Id) const;

	/** Appends the whole match. Also forgets cached paths, so this director and a restored one stay identical. */
	void Save(std::vector<std::uint8_t>& Bytes);
	/** Restores a match saved under the same archetypes, specials and drops. On failure nothing changes. */
	bool Load(std::span<const std::uint8_t> Bytes);
	/** Whether every count agrees with every other. */
	bool IsConsistent() const;

private:
	struct Player
	{
		PlayerId Id = 0;
		PlayerCondition Condition = PlayerCondition::Absent;
		/** Arrived and has not stood yet, so probably still loading or choosing. */
		bool bExpected = false;
		bool bHasView = false;
		int Slot = -1;
		PlayerView View;
		double Ammo = 1;
		PaceState Pace;
		/** Spawns earned and not used. */
		double Charge = 0;
		/** Spawns received, each weighing more the calmer the player's pace, for fair turns. */
		double Served = 0;
		double RetryAt = 0;
		/** Negative when the last attempt found a point. */
		double BlockedSince = -1;
		double LeftAt = 0;
		int Spawned = 0;
		std::uint32_t PathEpoch = 0;
		Vec3 EpochPosition;
		double EpochAt = 0;
		/** Distance covered since paths were last forgotten. */
		double Travelled = 0;
		/** Recounted every tick. */
		int Enemies = 0;
		int CloseEnemies = 0;
		int Searches = 0;
	};
	struct Enemy
	{
		EnemyId Id = 0;
		int Archetype = 0;
		bool bPending = true;
		bool bReserved = false;
		PlayerId Target = 0;
		PointId Point = 0;
		Vec3 Position;
		double PendingUntil = 0;
		Vec3 Anchor;
		double AnchorAt = 0;
		double ActiveAt = 0;
		double EngagedAt = 0;
		double WindowAt = 0;
		double WindowDistance = 0;
		double CheckAt = 0;
		/** Not saved: the host says it again. */
		StandReason Stands = StandReason::Unknown;
		/** It has fought nobody for long, and no path leads to the players near it. */
		bool bCutOff = false;
	};
	struct KindState
	{
		int Owed = 0;
		/** Part of Owed that does not depend on the budget. */
		int Reserved = 0;
		int Living = 0;
		int Bought = 0;
		int Failures = 0;
		bool bBlocked = false;
		double ReadyAt = 0;
		/** Purchases this archetype is entitled to. */
		double Credit = 0;
	};

	Tuning Rules;
	double DropStep = 0;

	RoundPhase Phase = RoundPhase::Idle;
	MatchEnd Ending = MatchEnd::None;
	double Now = 0;
	double TimeLeft = 0;
	double NobodySeconds = 0;
	double EmptySeconds = 0;
	double StarvedSeconds = 0;
	int Round = 0;
	int Special = -1;
	int NextSpecial = -1;
	int LastSpecialRound = 0;
	std::uint64_t MatchSeed = 0;
	RoundLedger Ledger;
	/** Part of the budget not delivered yet. Kept as a fraction so joins and leaves never add rounding errors. */
	double Share = 0;
	int BudgetPoints = 0;
	/** Of the budget, what this round began with. Less than 1 when the rest of a round is played again. */
	double RoundShare = 1;
	/** Enemies let go in this round. A boss counts for more than the whole round. */
	int LetGo = 0;
	bool bRepeat = false;
	double SpeedSpread = 0;
	EnemyId NextEnemy = 1;
	std::uint32_t NextEpoch = 1;
	RandomStream ScheduleRandom, SpawnRandom, DropRandom;
	std::vector<int> SpecialDue;
	std::vector<KindState> Kinds;
	std::vector<Player> Players;
	/** Sorted by id. */
	std::vector<Enemy> Enemies;
	std::vector<Event> Events;
	int DropMisses = 0;
	int DropsDue = 0;
	int DropsThisRound = 0;
	double NextDropAt = 0;
	std::vector<int> DropBag;
	std::vector<int> DropKindCounts;

	SpawnSelector Selector;
	int Participants = 0;
	int Fighting = 0;
	std::vector<Viewer> Viewers;
	std::vector<Vec3> EnemyPositions;

	Player* FindPlayer(PlayerId Id);
	int FindEnemy(EnemyId Id) const;
	void CountPlayers();
	Event& Push(EventType Type);
	void PushRemoval(const Enemy& Foe);
	void ClearRound();

	void ResetMatch();
	void EndMatch(MatchEnd Reason);
	void BeginBreak(RoundPhase NewPhase, double Seconds);
	int ChooseSpecial(int ForRound);
	void StartRound();
	void FitToPlayers();
	double PurchaseWeight(int Archetype, int Affordable) const;
	bool AnyPurchase() const;
	void Buy(int Archetype, bool bReserved);
	void CountLetGo(int Count, int Bosses);
	void WriteOff(int Archetype);

	void OweAgain(const Enemy& Foe);
	void Requeue(int Index, bool bEmit);
	void RejectSpawn(int Index);
	void WatchEnemies(double DeltaSeconds, WorldQuery& Query);
	/** How fast the time an enemy may stand still runs out. */
	double Hurry(StandReason Reason) const;
	double StillSeconds(const Enemy& Foe) const;
	bool IsHopeless(Enemy& Foe, double PlayerDistance, WorldQuery& Query) const;
	bool HasWayToAnyoneNear(const Enemy& Foe, WorldQuery& Query) const;
	void AdvancePlayers(double DeltaSeconds);
	void SpawnDue(double DeltaSeconds, WorldQuery& Query);
	bool SpawnFor(Player& Target, int ViewerIndex, WorldQuery& Query, bool& bNothingReady);
	void CheckStarved(double DeltaSeconds);
	void RollDrop(int Archetype, PlayerId Killer, const Vec3& Position, WorldQuery& Query);
	int DrawDrop();

	template <class ArchiveType> void Transfer(ArchiveType& Archive);
	std::uint64_t NamesHash() const;
};

/** The step c for which rolling c, 2c, 3c... after each miss succeeds Chance of the time on average. */
double PseudoRandomStep(double Chance);
}
