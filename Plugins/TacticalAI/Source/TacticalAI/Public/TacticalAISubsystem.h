#pragma once

#include "Core/TacticalBattle.h"
#include "Core/WalkSampler.h"
#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "TacticalAISubsystem.generated.h"

class APawn;
class APlayerController;
class UTacticalAIComponent;
class UTacticalArchetype;

/** The one who thinks for all agents of a world. Does its work on the server; on clients every function refuses. */
UCLASS()
class TACTICALAI_API UTacticalAISubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	static UTacticalAISubsystem* Get(const UObject* InWorld);

	/**
	 * Makes agents fight this actor. Not needed for the pawns of players, unless the settings say so or RemoveTarget was
	 * called for it. False on a client or without an actor.
	 */
	UFUNCTION(BlueprintCallable, Category = "Tactical AI")
	bool AddTarget(AActor* Target);

	/**
	 * Agents forget about this actor until AddTarget, or until the player has another pawn. For players who are down or
	 * dead. bDied: agents who see it know that they won, the others keep looking. Otherwise all forget it at once.
	 */
	UFUNCTION(BlueprintCallable, Category = "Tactical AI")
	bool RemoveTarget(AActor* Target, bool bDied);

	/**
	 * For a target that is cloaked or in disguise: nobody can see it, but it can be heard, and agents remember where it was.
	 * Actors hidden with Set Actor Hidden In Game are cloaked by themselves. False when the actor is no target.
	 */
	UFUNCTION(BlueprintCallable, Category = "Tactical AI")
	bool SetTargetHidden(AActor* Target, bool bHidden);

	/** A sound made by a target. Range is how many cm it carries in the open; walls and detours shorten that. */
	UFUNCTION(BlueprintCallable, Category = "Tactical AI")
	bool ReportNoise(AActor* Maker, FVector Location, float Range = 3000.f);

	/** A target fired: agents in hearing range hear it, and those close to its path duck. Call it once for each bullet. */
	UFUNCTION(BlueprintCallable, Category = "Tactical AI")
	bool ReportShot(AActor* Shooter, FVector Start, FVector End, float Range = 6000.f);

	/**
	 * A door opened, a barricade broke or was built. Agents see that at once by themselves, but it takes them up to some
	 * minutes to think of it when they choose cover and ways. Not needed when that is soon enough.
	 */
	UFUNCTION(BlueprintCallable, Category = "Tactical AI")
	bool MarkChanged(FVector Location, float Radius = 200.f);

	/** Agents closest to Location first, with their reasons. Also the console command TacticalAI.Explain. */
	UFUNCTION(BlueprintPure, Category = "Tactical AI")
	FString ExplainNearest(FVector Location, int32 Count = 3) const;

	UFUNCTION(BlueprintPure, Category = "Tactical AI")
	int32 GetAgentCount() const { return Agents.Num(); }

	/** How many places the agents know. 0 after a second or two means that there is no navmesh around them. */
	UFUNCTION(BlueprintPure, Category = "Tactical AI")
	int32 GetMapPointCount() const { return Fight.Map().All().Num(); }

	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

protected:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

private:
	friend UTacticalAIComponent;

	struct FTarget
	{
		int32 Id = -1;
		TWeakObjectPtr<AActor> Actor;
		bool bAutomatic = false; // the pawn of a player
		bool bPresent = false;
		bool bHidden = false;
		double NextStep = 0.;
	};

	struct FKind
	{
		TArray<FName> Goals;
		TArray<FName> Actions;
	};

	bool IsServer() const;
	bool AddAgent(UTacticalAIComponent& Agent);
	void RemoveAgent(UTacticalAIComponent& Agent, bool bDied);
	bool Tell(int32 AgentId, const AActor* Target, const FVector& Location, float Error);
	/** -1 when it is none. Also finds the shooter of a projectile. */
	int32 FindTarget(const AActor* Actor) const;
	int32 IdOf(const APlayerController* Player);
	int32 KindOf(const UTacticalArchetype& Archetype);

	void UpdateAgents();
	void UpdateTargets(double Now);
	void GiveOrders();
	void Speak();
	void DrawDebug() const;

	static void HandleMakeNoise(AActor* Maker, float Loudness, APawn* Pawn, const FVector& Location, float MaxRange, FName Tag);

	reuse::tacticalai::Battle Fight;
	reuse::tacticalai::WalkSampler Sampler;

	UPROPERTY(Transient)
	TMap<int32, TObjectPtr<UTacticalAIComponent>> Agents;

	UPROPERTY(Transient)
	TArray<TObjectPtr<const UTacticalArchetype>> Archetypes;
	TArray<FKind> Kinds; // for each of Archetypes, and in the same order as in Fight

	TMap<FName, int32> CustomFacts;
	TArray<FTarget> Targets;
	TArray<TWeakObjectPtr<AActor>> Ignored;
	TMap<TWeakObjectPtr<const APlayerController>, int32> Players;
	TArray<TWeakObjectPtr<UTacticalAIComponent>> Acting; // working memory
	int32 NextTargetId = 0;
	double NextUpdate = 0.;
	bool bWarnedAboutNavmesh = false;
};
