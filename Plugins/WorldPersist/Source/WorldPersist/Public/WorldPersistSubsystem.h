#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "Core/PersistSchema.h"
#include "Core/PersistWorld.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "WorldPersistTypes.h"

#include <map>

#include "WorldPersistSubsystem.generated.h"

class APlayerState;
class FWorldPersistReflection;
class FWorldPersistWorker;
class ULevel;
class UWorldPersistComponent;

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FWorldPersistSavedSignature, const FWorldPersistSaveResult&, Result);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FWorldPersistLoadedSignature, const FWorldPersistLoadResult&, Result);
DECLARE_DYNAMIC_MULTICAST_DELEGATE(FWorldPersistSlotsChangedSignature);

/**
 * Saves and loads the world. Lives as long as the game instance, so it carries state from map to map.
 * Does nothing on clients. Collects changes on the game thread, a little per frame; writes on another thread.
 */
UCLASS()
class WORLDPERSIST_API UWorldPersistSubsystem : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:
	/** The subsystem of the game that Object belongs to. Null outside a running game. */
	static UWorldPersistSubsystem* Get(const UObject* Object);

	/** Saves to a slot without stopping the game. The save is the exact state of one later frame. */
	UFUNCTION(BlueprintCallable, Category = "World Persist")
	EWorldPersistRequest SaveGame(const FString& Slot, const FString& Title);

	/** Saves to the oldest automatic slot, unless nothing changed. */
	UFUNCTION(BlueprintCallable, Category = "World Persist")
	EWorldPersistRequest Autosave();

	/** Saves this frame's state and waits until it is on disk. For closing the game; costs a hitch. */
	UFUNCTION(BlueprintCallable, Category = "World Persist")
	bool SaveGameNow(const FString& Slot, const FString& Title);

	/** Reads a slot, replaces the world's state and travels to the map it was saved in, with all players. */
	UFUNCTION(BlueprintCallable, Category = "World Persist")
	EWorldPersistRequest LoadGame(const FString& Slot);

	/** Forgets the world, not the slots or the players' profiles, and travels to Map. */
	UFUNCTION(BlueprintCallable, Category = "World Persist")
	EWorldPersistRequest NewGame(const FString& Map);

	UFUNCTION(BlueprintCallable, Category = "World Persist")
	EWorldPersistRequest DeleteSlot(const FString& Slot);

	/** All slots, newest first. Kept up to date in memory; On Slots Changed says when. */
	UFUNCTION(BlueprintPure, Category = "World Persist")
	const TArray<FWorldPersistSlot>& GetSlots() const { return Slots; }

	/**
	 * True when this map was played before in the loaded world. Check it before spawning things at the start of
	 * a map: the save already brings back what was spawned then.
	 */
	UFUNCTION(BlueprintPure, Category = "World Persist")
	bool WasMapPlayedBefore() const { return bPlayedBefore; }

	/**
	 * Who a player is, when it should not be their online id. Call it on the server, at the latest in the frame
	 * in which the player joins.
	 */
	UFUNCTION(BlueprintCallable, Category = "World Persist")
	void SetPlayerKey(APlayerState* Player, const FString& Key);

	/**
	 * Where saves go, relative to the project's Saved folder. Call it before the first map starts. Give each server on
	 * one machine its own: only the first that uses a folder can load and save.
	 */
	UFUNCTION(BlueprintCallable, Category = "World Persist")
	void SetFolder(const FString& Folder);

	/** What happened when the game started or LoadGame was last called. */
	UFUNCTION(BlueprintPure, Category = "World Persist")
	const FWorldPersistLoadResult& GetLastLoad() const { return LastLoad; }

	/** Changes are being collected or a slot is being read. Files may still be written after it turns false; On Saved tells. */
	UFUNCTION(BlueprintPure, Category = "World Persist")
	bool IsBusy() const { return bLoading || Memory.IsGathering() || !Requests.IsEmpty(); }

	/** Actors that are being saved. */
	UFUNCTION(BlueprintPure, Category = "World Persist")
	int32 GetTrackedCount() const { return int32(Memory.LiveCount()); }

	/** The live actor with this identity, or null. */
	AActor* FindActor(const reuse::worldpersist::ObjectId& Id) const;
	/** Null id for an actor that is not saved. */
	reuse::worldpersist::ObjectId FindId(const AActor& Actor) const;

	UPROPERTY(BlueprintAssignable, Category = "World Persist")
	FWorldPersistSavedSignature OnSaved;

	/** After LoadGame. When it succeeded, the travel to the slot's map has started. */
	UPROPERTY(BlueprintAssignable, Category = "World Persist")
	FWorldPersistLoadedSignature OnLoaded;

	UPROPERTY(BlueprintAssignable, Category = "World Persist")
	FWorldPersistSlotsChangedSignature OnSlotsChanged;

	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	/** Runs once per frame by itself, also while the game is paused. */
	bool Tick(float DeltaSeconds);
	/** Runs by itself before any actor of World begins play. */
	void StartWorld(UWorld& World);

private:
	friend class UWorldPersistComponent;

	struct FRequest
	{
		FString Slot;
		FString Title;
		bool bAutosave = false;
	};

	void Add(UWorldPersistComponent& Component);
	void Remove(UWorldPersistComponent& Component, bool bDestroyed);
	void MarkChanged(const UWorldPersistComponent& Component);

	bool AddPlayer(UWorldPersistComponent& Component);
	void Register(UWorldPersistComponent& Component, const reuse::worldpersist::ObjectInfo& Info);
	void Forget(UWorldPersistComponent& Component, bool bDestroyed);
	/** Pointers become null when their target goes, so remember who they mean first. */
	void NotePointers(bool bDestroyed);
	void SpawnSaved(ULevel* Level);
	void AnnounceRestored();
	void WarnAboutMissingMark();
	/** Makes WasMapPlayedBefore true from the next start on. */
	void MarkMapPlayed();

	EWorldPersistRequest CheckServer() const;
	EWorldPersistRequest Request(FRequest&& Wanted);
	void Look(reuse::worldpersist::Handle Object);
	/** Takes the save in this frame and hands it to the other thread. */
	void FinishGather();
	void Open();
	/** Gives the world another state, for the next map. Returns how many objects it has. */
	int32 ReplaceWorld(const reuse::worldpersist::StateMap& State);
	void UpdateSlots();
	bool TravelTo(const FString& Map);
	void OnLevelAdded(ULevel* Level, UWorld* World);
	void OnWorldEnding(UWorld* World);
	void EndWorld();

	FString LevelName(const ULevel* Level) const;
	reuse::worldpersist::ObjectInfo InfoFor(const UWorldPersistComponent& Component, reuse::worldpersist::ObjectKind Kind) const;

	reuse::worldpersist::SchemaRegistry Schema;
	reuse::worldpersist::PersistentWorld Memory{Schema};
	TSharedPtr<FWorldPersistReflection> Reflection;
	/** Exists on servers, from the start of the first map. */
	TSharedPtr<FWorldPersistWorker> Worker;

	TMap<uint64, TWeakObjectPtr<UWorldPersistComponent>> Components;
	TArray<TWeakObjectPtr<UWorldPersistComponent>> WaitingPlayers;
	TArray<TWeakObjectPtr<UWorldPersistComponent>> Restored;
	TMap<TWeakObjectPtr<APlayerState>, FString> PlayerKeys;
	/** The same by the engine's number for a player, which a seamless travel copies to their new player state. */
	TMap<int32, FString> PlayerKeysByNumber;
	/** The player states that were saved in this process, and how many worlds had been loaded by then. */
	std::map<reuse::worldpersist::ObjectId, int32> PlayerStates;
	int32 LoadedWorlds = 0;
	/** The world that was started last, as long as it goes on. */
	TWeakObjectPtr<UWorld> Playing;
	/** Levels that were there before their world started. */
	TArray<TWeakObjectPtr<ULevel>> EarlyLevels;

	/** What was saved in the last world. Those that a seamless travel brings along do not begin play again. */
	TArray<TWeakObjectPtr<UWorldPersistComponent>> Carried;
	/** Actors made from the save that did not begin play yet. */
	TMap<TWeakObjectPtr<AActor>, reuse::worldpersist::ObjectId> Respawned;

	TArray<FRequest> Requests;
	TArray<FWorldPersistSlot> Slots;
	FWorldPersistLoadResult LastLoad;
	FString Root;
	FString MapName;
	FTSTicker::FDelegateHandle Ticker;
	double PlaySeconds = 0.;
	float SinceAutosave = 0.f;
	uint64 PointersNotedInFrame = MAX_uint64;
	TArray<uint64> AuditQueue;
	int32 GatherFrames = 0;
	bool bPlayedBefore = false;
	bool bLoading = false;
	bool bLastSaveWorked = false;
	/** The other thread knows changes that are in no file yet. */
	bool bUnwritten = false;
	/** No world of ours is running: before the first map, and from a load until its map starts. */
	bool bAway = true;
	bool bReportMissing = false;
	bool bPlayerNameWarned = false;
	bool bLevelInstanceWarned = false;
};
