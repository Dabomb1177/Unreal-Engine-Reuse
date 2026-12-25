#pragma once

#include "CoreMinimal.h"
#include "Core/LivingWorldSim.h"
#include "GameFramework/SaveGame.h"
#include "LivingWorldData.h"
#include "Subsystems/WorldSubsystem.h"
#include "LivingWorldSubsystem.generated.h"

class ALivingWorldView;
class APlayerController;
class ULivingWorldRegionComponent;
class ULivingWorldSetup;

DECLARE_DYNAMIC_MULTICAST_DELEGATE(FLivingWorldStarted);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FLivingWorldEventNearPlayers, const FLivingWorldNews&, News);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FLivingWorldNewsHeard, APlayerController*, Player, const FLivingWorldNews&, News);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FLivingWorldQuestOffered, APlayerController*, Player, const FLivingWorldQuest&, Quest);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FLivingWorldQuestGone, APlayerController*, Player, int64, QuestKey);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FLivingWorldRegionEntered, APlayerController*, Player, const FLivingWorldPlace&, Place);

/** A world and what each player knows of it. */
UCLASS()
class LIVINGWORLD_API ULivingWorldSave : public USaveGame
{
	GENERATED_BODY()

public:
	UPROPERTY()
	TArray<uint8> World;

	/** Seconds since 1970, UTC. */
	UPROPERTY()
	int64 SavedAt = 0;

	/** Which place on the map is which region. */
	UPROPERTY()
	TMap<FString, int32> Bindings;

	/** By player key. */
	UPROPERTY()
	TMap<FString, FLivingWorldKnowledge> Players;
};

/**
 * Runs the living world on the server and tells each player what they may know. It starts by itself
 * once the map has a ULivingWorldRegionComponent.
 *
 * Game rules on the server ask this class and get the truth. On a client the same questions are
 * answered from what the local player knows. User interfaces should read the player's
 * ALivingWorldView, which is right everywhere.
 */
UCLASS()
class LIVINGWORLD_API ULivingWorldSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	/** Null outside a game world. */
	static ULivingWorldSubsystem* Get(const UObject* InWorld);

	/** Server: a new or loaded world is there, and everything about the one before is forgotten. */
	UPROPERTY(BlueprintAssignable, Category = "Living World")
	FLivingWorldStarted OnWorldStarted;

	/** Server: an event close to a player, on the game day it happens. */
	UPROPERTY(BlueprintAssignable, Category = "Living World")
	FLivingWorldEventNearPlayers OnEventNearPlayers;

	// These four are called on the server for every player, and on a client for its own.

	UPROPERTY(BlueprintAssignable, Category = "Living World")
	FLivingWorldNewsHeard OnNewsHeard;

	UPROPERTY(BlueprintAssignable, Category = "Living World")
	FLivingWorldQuestOffered OnQuestOffered;

	/** Its reason is gone: somebody took care of it, or it is too late. */
	UPROPERTY(BlueprintAssignable, Category = "Living World")
	FLivingWorldQuestGone OnQuestGone;

	UPROPERTY(BlueprintAssignable, Category = "Living World")
	FLivingWorldRegionEntered OnRegionEntered;

	// ---------------------------------------------------------------- running

	/**
	 * Server only. Replaces the world with a new one. Both arguments may be left out: the project settings then decide.
	 * Its past is simulated over the next frames, or at once if the setup has no HistoryDays. Until OnWorldStarted
	 * the world before goes on, or there is none. Call it once the places on the map have begun play: those that
	 * come later take over distant lands.
	 */
	UFUNCTION(BlueprintCallable, Category = "Living World")
	void StartWorld(ULivingWorldSetup* Setup = nullptr, int32 Seed = 0);

	/** Whether there is a world. On a client: whether it has been told about it. */
	UFUNCTION(BlueprintPure, Category = "Living World")
	bool IsRunning() const;

	/** Server only. Lets game time pass at once, for example while players sleep. It is simulated over the next frames. */
	UFUNCTION(BlueprintCallable, Category = "Living World")
	void SkipTime(float Days);

	/** Game days not simulated yet, after a long time offline or a SkipTime. */
	UFUNCTION(BlueprintPure, Category = "Living World")
	float GetDaysBehind() const;

	UFUNCTION(BlueprintPure, Category = "Living World")
	int32 GetDay() const;

	// ---------------------------------------------------------------- questions

	/** The region a point belongs to, or -1 if there is no known region on the map. */
	UFUNCTION(BlueprintPure, Category = "Living World")
	int32 GetRegionAt(const FVector& Location) const;

	/** Who controls a region, and how people live there. */
	UFUNCTION(BlueprintPure, Category = "Living World")
	bool GetPlace(int32 Region, FLivingWorldPlace& Place) const;

	/** What a faction is, and what it thinks of this player. On a client the player is always the local one. */
	UFUNCTION(BlueprintPure, Category = "Living World")
	bool GetFaction(int32 Faction, const APlayerController* Player, FLivingWorldFaction& Info) const;

	UFUNCTION(BlueprintPure, Category = "Living World")
	int32 FindRegion(const FString& Name) const;

	UFUNCTION(BlueprintPure, Category = "Living World")
	int32 FindFaction(const FString& Name) const;

	/** The latest rumours told in a region, newest first. On a client: everything its player has heard, if that is where they are. */
	UFUNCTION(BlueprintCallable, Category = "Living World")
	TArray<FLivingWorldNews> GetNews(int32 Region, int32 Most = 10) const;

	/** What a player knows. On a client: null for every player but its own. */
	UFUNCTION(BlueprintPure, Category = "Living World")
	ALivingWorldView* GetView(const APlayerController* Player) const;

	// The rest is only known to the server.

	/** What holds between two factions. */
	UFUNCTION(BlueprintPure, Category = "Living World")
	ELivingWorldPact GetPact(int32 One, int32 Other) const;

	/** Somebody with a name, and what they feel about this player, who can be null. */
	UFUNCTION(BlueprintPure, Category = "Living World")
	bool GetPerson(int64 Person, const APlayerController* Player, FLivingWorldPerson& Info) const;

	/** Everybody with a name who lives in a region. */
	UFUNCTION(BlueprintCallable, Category = "Living World")
	TArray<int64> GetPeople(int32 Region) const;

	/** Where a caravan or an army is now. Returns false once it is gone. */
	UFUNCTION(BlueprintPure, Category = "Living World")
	bool GetParty(int64 Party, FLivingWorldParty& Info) const;

	/** Everybody on the roads to and from a region. Exact near players; elsewhere one caravan can stand for several. */
	UFUNCTION(BlueprintCallable, Category = "Living World")
	TArray<FLivingWorldParty> GetParties(int32 Region) const;

	/** Every quest in the world, most urgent first. A quest that is not in here any more has lost its reason. */
	UFUNCTION(BlueprintCallable, Category = "Living World")
	TArray<FLivingWorldQuest> GetAllQuests() const;

	/** Feuds, revenge, betrayal, rise and fall. The best first. */
	UFUNCTION(BlueprintCallable, Category = "Living World")
	TArray<FLivingWorldStory> GetStories() const;

	/** One line for each step from an event back to its first cause. */
	UFUNCTION(BlueprintCallable, Category = "Living World")
	FString Explain(int64 Event) const;

	/** The most important events and the stories they form, as a text. */
	UFUNCTION(BlueprintCallable, Category = "Living World")
	FString TellHistory(int32 MostEvents = 30) const;

	// ---------------------------------------------------------------- what players do, server only

	/** Tells the world what a player did. The game has already decided that it happened. */
	UFUNCTION(BlueprintCallable, Category = "Living World")
	FLivingWorldDeedReport ReportDeed(APlayerController* Player, const FLivingWorldDeed& Deed);

	/** How dangerous a region is, from 0 to 1, if the game decides that, for example by its number of monsters. It drifts back within weeks. */
	UFUNCTION(BlueprintCallable, Category = "Living World")
	bool SetDanger(int32 Region, float Danger);

	/** By default a player is recognised by the id of the online platform, or by name without one. */
	UFUNCTION(BlueprintCallable, Category = "Living World")
	void SetPlayerKey(APlayerController* Player, const FString& Key);

	// ---------------------------------------------------------------- saving, server only

	UFUNCTION(BlueprintCallable, Category = "Living World")
	bool SaveToSlot(const FString& Slot);

	/** Replaces the world, and then simulates the time that has passed since. Changes nothing if it fails. */
	UFUNCTION(BlueprintCallable, Category = "Living World")
	bool LoadFromSlot(const FString& Slot);

	/** For games with a save system of their own. Null if there is no world. */
	UFUNCTION(BlueprintCallable, Category = "Living World")
	ULivingWorldSave* MakeSave();

	UFUNCTION(BlueprintCallable, Category = "Living World")
	bool ApplySave(const ULivingWorldSave* Save);

	// ---------------------------------------------------------------- used by the other classes of this plugin

	void AddRegionComponent(ULivingWorldRegionComponent* Component);
	void RemoveRegionComponent(ULivingWorldRegionComponent* Component);
	/** Calls the delegates for what changed in what a player knows. */
	void Announce(APlayerController* Player, const FLivingWorldKnowledge& Old, const FLivingWorldKnowledge& New);

	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual void Deinitialize() override;

protected:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

private:
	struct FConnectedPlayer
	{
		TWeakObjectPtr<APlayerController> Controller;
		TWeakObjectPtr<ALivingWorldView> View;
		FString Key;
		FString Account; // the key it takes over as soon as nobody else uses it, or empty
		int32 Index = INDEX_NONE; // in the simulation
	};

	bool IsServer() const;
	void StartFromSettings();
	/** Puts the new world in the place of the old one, once its past is complete. */
	void FinishStart();
	/** Returns false when no time is owed. */
	static bool Simulate(reuse::livingworld::World& World, float Milliseconds);
	/** Forgets everything that belonged to the world before, and tells everybody. */
	void WorldReplaced();
	/** Leaves it without a region if there are more places than lands. */
	void BindRegion(ULivingWorldRegionComponent& Component);
	const ULivingWorldRegionComponent* FindComponent(int32 Region) const;
	void UpdateOwners();
	/** Client: region components learn their region and its owner from what the local player knows. */
	void UpdateLocalRegions();
	void ReportEvents();
	void RefreshPlayers();
	const FConnectedPlayer* FindPlayer(const APlayerController* Player) const;
	bool IsKeyInUse(const FString& Key) const;
	/** Null while the player cannot be recognised yet. */
	FConnectedPlayer* Connect(APlayerController& Player);
	void UpdateKnowledge(const FConnectedPlayer& Player, FLivingWorldKnowledge& Known) const;
	void HearNews(FLivingWorldKnowledge& Known, const TArray<int32>& Close) const;
	/** Where the pawn is, or else where the player was last, or -1. */
	int32 RegionOf(const APlayerController& Player, int32 Last) const;
	/** The region and those one road away. */
	TArray<int32> Around(int32 Region) const;
	bool MakePlace(int32 Region, FLivingWorldPlace& Place) const;
	/** What everybody can know about a place they have heard of: its name, and where on this map it is. */
	void Identify(FLivingWorldPlace& Place) const;
	bool MakeFaction(int32 Faction, int32 PlayerIndex, FLivingWorldFaction& Info) const;
	FLivingWorldNews MakeNews(const reuse::livingworld::Rumour& Story) const;
	FLivingWorldParty MakeParty(const reuse::livingworld::Party& Group) const;
	FLivingWorldQuest MakeQuest(const reuse::livingworld::QuestSeed& Seed) const;

	reuse::livingworld::World Sim;
	/** The world that takes over once its past has been simulated, and the places in it. */
	reuse::livingworld::World NextSim;
	TMap<FString, int32> NextBindings;
	std::vector<reuse::livingworld::QuestSeed> OpenQuests; // of QuestDay
	int64 QuestDay = -1;
	uint32 LastEvent = 0;
	int64 OwnersDay = -1;
	double HoursPending = 0;
	float SinceRefresh = 0.f;
	float SinceSave = 0.f;
	int32 WorldNumber = 0; // of this one, counted since the map was loaded
	bool bRunning = false;
	bool bStarting = false;
	bool bSlotIsUnreadable = false;

	TArray<TWeakObjectPtr<ULivingWorldRegionComponent>> Components;
	TArray<FConnectedPlayer> Players;
	TMap<FString, int32> Bindings;

	/** What everybody who ever played here knows, by player key. */
	UPROPERTY(Transient)
	TMap<FString, FLivingWorldKnowledge> Memory;
};
