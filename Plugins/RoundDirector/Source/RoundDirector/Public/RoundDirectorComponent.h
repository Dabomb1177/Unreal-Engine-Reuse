#pragma once

#include "Components/ActorComponent.h"
#include "Core/RoundDirectorCore.h"
#include "CoreMinimal.h"
#include "Engine/EngineTypes.h"
#include "RoundDirectorTuning.h"
#include "Templates/SubclassOf.h"
#include "UObject/ObjectKey.h"
#include "UObject/WeakObjectPtr.h"
#include "RoundDirectorComponent.generated.h"

class AActor;
class AController;
class AGameStateBase;
class APawn;
class APlayerState;
class UDamageType;

UENUM(BlueprintType)
enum class ERoundDirectorPhase : uint8
{
	/** No match. */
	Idle,
	/** Before round 1. */
	Warmup,
	Active,
	/** Between two rounds. */
	Intermission,
	GameOver
};

UENUM(BlueprintType)
enum class ERoundDirectorResult : uint8
{
	None,
	/** Nobody was left standing. */
	Defeated,
	/** Nobody was left connected. */
	Abandoned,
	/** The final round was beaten. */
	Completed
};

UENUM(BlueprintType)
enum class ERoundDirectorPlayerCondition : uint8
{
	/** Spectating if the player state says so, otherwise fighting with a pawn and dead without one. */
	Automatic,
	Fighting,
	/** Can be revived. */
	Down,
	/** Out until respawned. */
	Dead,
	/** Does not take part. */
	Spectating
};

/** What everyone may know about the match. Replicated as one value, so it is always consistent. */
USTRUCT(BlueprintType)
struct ROUNDDIRECTOR_API FRoundDirectorInfo
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Round Director")
	ERoundDirectorPhase Phase = ERoundDirectorPhase::Idle;

	/** Why the match ended, once it has. */
	UPROPERTY(BlueprintReadOnly, Category = "Round Director")
	ERoundDirectorResult Result = ERoundDirectorResult::None;

	/** The current round, or the last one during an intermission. */
	UPROPERTY(BlueprintReadOnly, Category = "Round Director")
	int32 Round = 0;

	/** Name of the special round being played, or None. */
	UPROPERTY(BlueprintReadOnly, Category = "Round Director")
	FName Special;

	/** Name of the special round that comes next, or None. Known during warmup and intermission. */
	UPROPERTY(BlueprintReadOnly, Category = "Round Director")
	FName NextSpecial;

	/** Not killed yet, whether already in the world or not. */
	UPROPERTY(BlueprintReadOnly, Category = "Round Director")
	int32 EnemiesRemaining = 0;

	/** In this round. */
	UPROPERTY(BlueprintReadOnly, Category = "Round Director")
	int32 EnemiesKilled = 0;

	/** During an intermission: the last round did not count, because too many of its enemies had no way to the players
	 * or could not spawn. The same round number comes again, with those that were let go. */
	UPROPERTY(BlueprintReadOnly, Category = "Round Director")
	bool bPlayAgain = false;

	/** Server world time at which the warmup, intermission or automatic restart is over. 0 when nothing counts down. */
	UPROPERTY(BlueprintReadOnly, Category = "Round Director")
	float CountdownEndsAt = 0.f;

	bool operator==(const FRoundDirectorInfo& Other) const;
};

/** One enemy the director wants in the world. */
USTRUCT(BlueprintType)
struct ROUNDDIRECTOR_API FRoundDirectorSpawn
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Round Director")
	FName Archetype;

	UPROPERTY(BlueprintReadOnly, Category = "Round Director")
	TSubclassOf<AActor> EnemyClass;

	/** On the floor, facing the target. */
	UPROPERTY(BlueprintReadOnly, Category = "Round Director")
	FVector Location = FVector::ZeroVector;

	UPROPERTY(BlueprintReadOnly, Category = "Round Director")
	FRotator Rotation = FRotator::ZeroRotator;

	/** Full health for this round. The game applies it. */
	UPROPERTY(BlueprintReadOnly, Category = "Round Director")
	float Health = 100.f;

	/** In cm/s. Applied to characters automatically. */
	UPROPERTY(BlueprintReadOnly, Category = "Round Director")
	float Speed = 100.f;

	UPROPERTY(BlueprintReadOnly, Category = "Round Director")
	int32 Round = 0;

	/** Name of the special round, or None. */
	UPROPERTY(BlueprintReadOnly, Category = "Round Director")
	FName Special;

	/** The player this enemy is meant for. A hint for the enemy's AI. */
	UPROPERTY(BlueprintReadOnly, Category = "Round Director")
	TObjectPtr<APlayerState> Target;

	/** No hidden point was left, so a player may see it appear. Play an effect. */
	UPROPERTY(BlueprintReadOnly, Category = "Round Director")
	bool bInView = false;
};

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FRoundDirectorInfoSignature, const FRoundDirectorInfo&, Info);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FRoundDirectorRoundSignature, int32, Round, FName, Special);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FRoundDirectorGameOverSignature, int32, Round, ERoundDirectorResult, Result);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FRoundDirectorEnemySignature, AActor*, Enemy, const FRoundDirectorSpawn&, Spawn);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_FourParams(FRoundDirectorDropSignature, FName, Drop, FVector, Location, APlayerState*, Killer, AActor*, SpawnedActor);

/**
 * Runs the rounds. Add it to the game state (or any actor that replicates and is always relevant) and set
 * EnemyClass or Tuning. The server decides everything; clients read GetInfo and the delegates marked for everyone.
 */
UCLASS(Blueprintable, ClassGroup = (Reuse), meta = (BlueprintSpawnableComponent))
class ROUNDDIRECTOR_API URoundDirectorComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	URoundDirectorComponent();

	/** The director of this world, on the server and on clients. Null before it exists or has replicated. */
	UFUNCTION(BlueprintPure, Category = "Round Director", meta = (WorldContext = "WorldContextObject", DisplayName = "Get Round Director"))
	static URoundDirectorComponent* Get(const UObject* WorldContextObject);

	// ---------------------------------------------------------------- settings

	/** All numbers. Empty uses the defaults. Read when a match starts or is loaded. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Round Director")
	TObjectPtr<URoundDirectorTuning> Tuning;

	/** Spawned for every archetype that has no class of its own. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Round Director")
	TSubclassOf<AActor> EnemyClass;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Round Director")
	bool bStartAutomatically = true;

	/** Equal seeds plan equal rounds. 0 picks one, which is logged. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Round Director")
	int32 Seed = 0;

	/** In a level without spawn points, use random places on the navigation mesh around the players. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Round Director")
	bool bUseNavMeshWithoutSpawnPoints = true;

	/** Damage the engine reports to player pawns is divided by this for pacing, unless a player caused it. 0 leaves
	 * it to ReportPlayerDamage. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Round Director", meta = (ClampMin = "0"))
	float PlayerMaxHealth = 100.f;

	// ---------------------------------------------------------------- everyone

	UFUNCTION(BlueprintPure, Category = "Round Director")
	FRoundDirectorInfo GetInfo() const { return Info; }

	/** Seconds until the warmup, intermission or automatic restart is over. */
	UFUNCTION(BlueprintPure, Category = "Round Director")
	float GetCountdown() const;

	/** Any part of the info changed. */
	UPROPERTY(BlueprintAssignable, Category = "Round Director")
	FRoundDirectorInfoSignature OnInfoChanged;

	/** Special is the name of the special round, or None. */
	UPROPERTY(BlueprintAssignable, Category = "Round Director")
	FRoundDirectorRoundSignature OnRoundStarted;

	/** The round was survived, or skipped. Respawn dead players here, on the server. Not called for a round that is
	 * played again. */
	UPROPERTY(BlueprintAssignable, Category = "Round Director")
	FRoundDirectorRoundSignature OnRoundEnded;

	/** The coming round is special. Fires when its countdown starts. */
	UPROPERTY(BlueprintAssignable, Category = "Round Director")
	FRoundDirectorRoundSignature OnSpecialRoundAnnounced;

	UPROPERTY(BlueprintAssignable, Category = "Round Director")
	FRoundDirectorGameOverSignature OnGameOver;

	// ---------------------------------------------------------------- server only

	/** The enemy exists. Give it Spawn.Health here. */
	UPROPERTY(BlueprintAssignable, Category = "Round Director")
	FRoundDirectorEnemySignature OnEnemySpawned;

	/** SpawnedActor is null when the drop has no class. */
	UPROPERTY(BlueprintAssignable, Category = "Round Director")
	FRoundDirectorDropSignature OnDrop;

	/** Starts a new match, removes the enemies of the old one and closes the zones in Tuning's ClosedZones. False on a client. */
	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "Round Director")
	bool StartMatch();

	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "Round Director")
	bool StopMatch();

	/** For testing. The current round ends without being won. */
	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "Round Director")
	bool SkipToRound(int32 Round);

	/** A zone's spawn points are used only while it is open. Call it when a door opens. */
	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "Round Director")
	bool SetZoneOpen(FName Zone, bool bOpen);

	/** Needed for Down. A player with a new pawn is Automatic again. Without a pawn, Fighting means Dead. */
	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "Round Director")
	bool SetPlayerCondition(APlayerState* Player, ERoundDirectorPlayerCondition Condition);

	/** For games whose damage does not go through the engine. Fraction of full health, 0 to 1. */
	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "Round Director")
	bool ReportPlayerDamage(APlayerState* Player, float FractionOfHealth);

	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "Round Director")
	bool ReportNearMiss(APlayerState* Player);

	/** 0 is empty, 1 is full. */
	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "Round Director")
	bool SetPlayerAmmo(APlayerState* Player, float Fraction);

	/** Call when an enemy dies, before any death animation. A destroyed enemy that a player just hurt counts too. */
	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "Round Director")
	bool ReportEnemyKilled(AActor* Enemy, AController* Killer);

	/** The enemy is busy on purpose, such as tearing down a barrier, and must not be replaced as stuck. */
	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "Round Director")
	bool ReportEnemyActivity(AActor* Enemy);

	UFUNCTION(BlueprintPure, Category = "Round Director")
	TArray<AActor*> GetLivingEnemies() const;

	/** 0 is calm, 1 is overwhelmed. Always 0 on clients. */
	UFUNCTION(BlueprintPure, Category = "Round Director")
	float GetPlayerIntensity(const APlayerState* Player) const;

	/** The whole match as bytes for a save game. */
	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "Round Director")
	bool SaveMatch(TArray<uint8>& Bytes);

	/** Continues a saved match. Its living enemies are owed again. False, changing nothing, for bytes that do not fit. */
	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "Round Director")
	bool LoadMatch(const TArray<uint8>& Bytes);

	/** Everything the director knows, in lines of text. */
	UFUNCTION(BlueprintPure, Category = "Round Director")
	FString GetReport() const;

	// ---------------------------------------------------------------- for subclasses

	/** Creates the enemy. Override it to use a pool. Null means that it did not work, and it is tried elsewhere. */
	UFUNCTION(BlueprintNativeEvent, Category = "Round Director")
	AActor* SpawnEnemy(const FRoundDirectorSpawn& Spawn);

	/** Takes an enemy that no longer counts out of the world. Override it to use a pool. */
	UFUNCTION(BlueprintNativeEvent, Category = "Round Director")
	void RemoveEnemy(AActor* Enemy);

	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void OnRegister() override;

private:
	class FWorldAnswers;

	struct FTrackedPlayer
	{
		uint64 Id = 0;
		TWeakObjectPtr<APlayerState> State;
		TWeakObjectPtr<APawn> Pawn;
		ERoundDirectorPlayerCondition Reported = ERoundDirectorPlayerCondition::Automatic;
		FVector Location = FVector::ZeroVector;
		FVector Eye = FVector::ZeroVector;
		/** The last place on the navigation mesh, kept while the player jumps or stands on a prop. */
		FVector NavLocation = FVector::ZeroVector;
	};
	struct FTrackedEnemy
	{
		uint64 Id = 0;
		/** Still recognizes an actor that is being destroyed, unlike a weak pointer. */
		TObjectKey<AActor> Actor;
		FVector Location = FVector::ZeroVector;
		uint64 LastAttacker = 0;
		double LastHurtAt = -1000.;
		bool bGone = false;
	};

	reuse::rounddirector::Director Director;

	/** Copies of the tuning's lists. The director's indices point into them, so editing the asset must not move them. */
	UPROPERTY(Transient)
	TArray<FRoundDirectorArchetype> Archetypes;
	UPROPERTY(Transient)
	TArray<FRoundDirectorDrop> Drops;
	TArray<FName> SpecialNames;
	float DropLifeSeconds = 0.f;

	TArray<FTrackedPlayer> Players;
	TArray<FTrackedEnemy> Enemies;
	/** Player states of enemies whose AI controllers have one. They are not players. */
	TArray<TWeakObjectPtr<APlayerState>> EnemyStates;
	TSet<uint64> LevelPoints;
	TArray<uint64> NavMeshPoints;
	uint32 PointRevision = 0;
	uint64 NextNavMeshPoint = 1;
	double NextNavMeshRefresh = 0.;
	/** Waits for the first player, so a dedicated server does not give up while it is empty. */
	bool bWaitingToStart = false;

	UPROPERTY(ReplicatedUsing = OnRep_Info)
	FRoundDirectorInfo Info;

	UFUNCTION()
	void OnRep_Info(const FRoundDirectorInfo& Before);

	UFUNCTION()
	void HandlePlayerDamage(AActor* Damaged, float Damage, const UDamageType* DamageType, AController* InstigatedBy, AActor* Causer);

	UFUNCTION()
	void HandleEnemyDamage(AActor* Damaged, float Damage, const UDamageType* DamageType, AController* InstigatedBy, AActor* Causer);

	UFUNCTION()
	void HandleEnemyEndPlay(AActor* Actor, EEndPlayReason::Type EndPlayReason);

	bool HasServerAuthority() const;
	/** Configures a director and returns the asset it now follows. */
	const URoundDirectorTuning* ApplyTuning(reuse::rounddirector::Director& Target) const;
	void CopyLists(const URoundDirectorTuning& From);
	AGameStateBase* FindGameState() const;
	void SyncPlayers();
	void SyncEnemies();
	void SyncSpawnPoints();
	void RefreshNavMeshPoints();
	void HandleEvents();
	void HandleSpawn(const reuse::rounddirector::Event& Order);
	void HandleDrop(const reuse::rounddirector::Event& Dropped);
	void PublishInfo();
	static uint64 MakePlayerId(const APlayerState* State);
	FTrackedPlayer* FindPlayer(const APlayerState* State);
	const FTrackedPlayer* FindPlayerById(uint64 Id) const;
	int32 FindEnemy(const AActor* Enemy) const;
	/** Stops watching the enemy. Returns what was known about it. */
	FTrackedEnemy Untrack(int32 Index);
	void BindPawn(FTrackedPlayer& Player, APawn* Pawn);
	FName SpecialName(int32 Index) const;
};
