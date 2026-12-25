#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "Core/PersistWorld.h"
#include "WorldPersistTypes.h"
#include "WorldPersistComponent.generated.h"

class APlayerState;
class UWorldPersistComponent;

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FWorldPersistRestoredSignature, UWorldPersistComponent*, Component);

/**
 * One per actor. Makes it persistent: its SaveGame variables, those of its components, its transform, whether it was
 * destroyed, and the actor itself when it was spawned during play. Everything happens on the server.
 * Clients see the result through the actor's normal replication.
 */
UCLASS(ClassGroup = (Gameplay), meta = (BlueprintSpawnableComponent))
class WORLDPERSIST_API UWorldPersistComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UWorldPersistComponent();

	/** Whose state this is. A player state or player controller with World counts as Player In World. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "World Persist")
	EWorldPersistScope Scope = EWorldPersistScope::World;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "World Persist")
	EWorldPersistTracking Tracking = EWorldPersistTracking::Automatic;

	/**
	 * Only for actors that your game creates itself every time the map starts, for actors in level instances
	 * that are loaded at runtime, and to tell apart several actors of one player. Must be unique in the game,
	 * or per player. Such an actor gets its state back but is never spawned by the save.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "World Persist")
	FName StableName;

	/** Never used with Player Profile, which has to fit every map. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "World Persist")
	bool bSaveTransform = true;

	/** Save where components are relative to their parent, such as the wing of a door. Not used for pawns. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "World Persist")
	bool bSaveComponentTransforms = true;

	/** For fields that may have changed between a player's return and the moment their state arrives. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "World Persist")
	TMap<FName, EWorldPersistMergeRule> RejoinRules;

	/** Server. This actor and everything loaded with it has its state. Rep notifies do not run on the server, so update visuals here. */
	UPROPERTY(BlueprintAssignable, Category = "World Persist")
	FWorldPersistRestoredSignature OnRestored;

	/** With Explicit tracking, call this after every change. Cheap enough to call often. */
	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "World Persist")
	void MarkChanged();

	/** True when a save changed this actor. Already correct in the actor's Begin Play, except for players. */
	UFUNCTION(BlueprintPure, Category = "World Persist")
	bool WasRestored() const { return bRestored; }

	/** True once the actor is being saved. A player's actor has to wait until the player is known. */
	UFUNCTION(BlueprintPure, Category = "World Persist")
	bool IsTracked() const { return Object != 0; }

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
	friend class UWorldPersistSubsystem;
	friend class FWorldPersistReflection;

	/** Kept after the actor left, because pointers to it may outlive it. */
	reuse::worldpersist::ObjectId Id;
	reuse::worldpersist::Handle Object = 0;
	TWeakObjectPtr<APlayerState> Player;
	/** Of a placed actor that left and may return, as it is, with a level that was only hidden or by seamless travel. */
	reuse::worldpersist::PartList Defaults;
	bool bRestored = false;
	bool bReadOnly = false;
	bool bHasPointers = false;
	/** Made during play. The engine calls it a part of the map once its level was hidden and shown again. */
	bool bSpawned = false;
	/** Came along from the last map, with values that the state of this one replaces. */
	bool bCarried = false;
};
