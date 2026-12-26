#pragma once

#include "Components/ActorComponent.h"
#include "Core/QuestMachine.h"
#include "CoreMinimal.h"
#include "QuestGraphTypes.h"
#include "QuestGraphComponent.generated.h"

class AGameStateBase;
class APawn;
class APlayerState;

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FQuestGraphQuestChanged, const FQuestGraphQuest&, Quest);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FQuestGraphStepChanged, const FQuestGraphStep&, Step);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FQuestGraphFactChanged, const FQuestGraphFact&, Fact);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FQuestGraphStepFailed, FName, Quest, FName, Step);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_FourParams(FQuestGraphReward, FName, Reward, int32, Amount, APlayerState*, Player, FName, Quest);

/**
 * Runs one quest file on the server and shows everyone where it stands. Belongs on the game state, and is put there
 * by itself on every map that has a quest file of the same name.
 */
UCLASS(ClassGroup = (Reuse), meta = (BlueprintSpawnableComponent))
class QUESTGRAPH_API UQuestGraphComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UQuestGraphComponent();

	/** The quests of this world, on the server and on clients. Null where none are running. */
	UFUNCTION(BlueprintPure, Category = "QuestGraph", meta = (WorldContext = "WorldContextObject"))
	static UQuestGraphComponent* GetQuestGraph(const UObject* WorldContextObject);

	/** The player behind a pawn, a controller, or something such a pawn has fired. Null if there is none. */
	static APlayerState* FindPlayer(const AActor* Who);

	/** File in the quest folder, without .quest. Empty means the file with the name of the map. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "QuestGraph")
	FString QuestFile;

	// ---- On the server. Clients are refused.

	/** Starts a quest file from the beginning, in place of the one that was running. */
	UFUNCTION(BlueprintCallable, Category = "QuestGraph")
	bool StartFile(const FString& Name);

	/** The same for quests that are not in a file. Name is only used in messages. */
	UFUNCTION(BlueprintCallable, Category = "QuestGraph")
	bool StartText(const FString& Text, const FString& Name);

	/** Something happened. Who did it can be a pawn, controller or player state, or something such a pawn has fired. */
	UFUNCTION(BlueprintCallable, Category = "QuestGraph")
	EQuestGraphResult RaiseEvent(FName Event, AActor* Who = nullptr);

	/** Sets a `world` fact to a value as written in the quest file: true, 12 or north. Who is for `player` facts. */
	UFUNCTION(BlueprintCallable, Category = "QuestGraph")
	EQuestGraphResult SetFact(FName Fact, FName Value, AActor* Who = nullptr);

	/** The same with a number: 0 or 1, a whole number, or the place in the list of values from 0 on. */
	UFUNCTION(BlueprintCallable, Category = "QuestGraph")
	EQuestGraphResult SetFactNumber(FName Fact, int32 Number, AActor* Who = nullptr);

	/** Everything as text, to be kept in a save game. Empty if no quests are running. */
	UFUNCTION(BlueprintCallable, Category = "QuestGraph")
	FString SaveQuests();

	/** Goes on from SaveQuests, also when the quest file has been edited since. What did not fit is logged. */
	UFUNCTION(BlueprintCallable, Category = "QuestGraph")
	bool LoadQuests(const FString& Save);

	/** Starts QuestFile unless something is running already. Happens by itself, before actors begin play. */
	void StartOwnFile();

	/** Reads the quest file again and goes on from where the players are. */
	UFUNCTION(BlueprintCallable, Category = "QuestGraph")
	bool ReloadFile();

	/**
	 * A hint for the next step this quest needs: first those written in the file, one for each Level from 0 on, then
	 * exactly what to do. Searches ahead, so call it when a player asks and not every frame.
	 */
	UFUNCTION(BlueprintCallable, Category = "QuestGraph")
	FString GetHint(FName Quest, int32 Level);

	/** What still has to happen before this step is done. */
	UFUNCTION(BlueprintCallable, Category = "QuestGraph")
	TArray<FString> Explain(FName Quest, FName Step);

	/** Where everything stands, for people and agents. */
	FString Describe();

	/**
	 * What does not fit between the quest file and the triggers that are on the map now: events, places and values that
	 * only one of the two has. Happens by itself five seconds after the quests start or a trigger appears, and what is
	 * new is logged as a warning.
	 */
	UFUNCTION(BlueprintCallable, Category = "QuestGraph")
	TArray<FString> CheckMap() const;

	/** Called when a trigger has appeared. */
	void CheckMapSoon();

	/** Lets time pass and notices who came and went. Happens ten times a second by itself. */
	UFUNCTION(BlueprintCallable, Category = "QuestGraph")
	void UpdateQuests();

	// ---- On the server and on clients.

	/** Quests that have been started. */
	UPROPERTY(BlueprintReadOnly, ReplicatedUsing = OnRep_Quests, Category = "QuestGraph")
	TArray<FQuestGraphQuest> Quests;

	/** Shared facts that are not `secret`. */
	UPROPERTY(BlueprintReadOnly, ReplicatedUsing = OnRep_Facts, Category = "QuestGraph")
	TArray<FQuestGraphFact> Facts;

	/** Steps that are running or done, in the order of the file. A `hidden` step is here once it is done. */
	UPROPERTY(BlueprintReadOnly, ReplicatedUsing = OnRep_Steps, Category = "QuestGraph")
	TArray<FQuestGraphStep> Steps;

	/** Seconds until the wait, limit or window of this step runs out, or 0. */
	UFUNCTION(BlueprintPure, Category = "QuestGraph")
	double GetSecondsLeft(const FQuestGraphStep& Step) const;

	/**
	 * Reads a fact. The server can read all of them, clients shared facts and those of their own player. Who is for
	 * `player` facts. Returns false if there is no such fact here.
	 */
	UFUNCTION(BlueprintPure, Category = "QuestGraph")
	bool GetFact(FName Fact, const AActor* Who, FQuestGraphFact& Value) const;

	UPROPERTY(BlueprintAssignable, Category = "QuestGraph")
	FQuestGraphQuestChanged OnQuestChanged;

	UPROPERTY(BlueprintAssignable, Category = "QuestGraph")
	FQuestGraphStepChanged OnStepChanged;

	UPROPERTY(BlueprintAssignable, Category = "QuestGraph")
	FQuestGraphFactChanged OnFactChanged;

	/** For a message or a sound. What follows from the failure shows in the steps and quests. */
	UPROPERTY(BlueprintAssignable, Category = "QuestGraph")
	FQuestGraphStepFailed OnStepFailed;

	/**
	 * Server only: the game hands the reward over here. Amount is 1 for a reward without an amount. For a player who is
	 * away this waits until they are back, and SaveQuests keeps it that long.
	 */
	UPROPERTY(BlueprintAssignable, Category = "QuestGraph")
	FQuestGraphReward OnReward;

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

protected:
	/** Identifies a person across visits and saves. Without an online identity this is the name of the player. */
	virtual FString GetPlayerKey(const APlayerState& Player) const;

private:
	struct FMember
	{
		TWeakObjectPtr<APlayerState> State;
		TWeakObjectPtr<APawn> Pawn;
		FString Key;
		int32 Slot = INDEX_NONE;
		bool bHere = false;
		double LeavesAt = 0; // while not bHere
	};
	struct FEarlyFact
	{
		FName Fact;
		int32 Number = 0;
		bool bNeedsPlayer = false;
		TWeakObjectPtr<APlayerState> Player;
	};
	struct FFailure
	{
		FName Quest, Step;
	};
	struct FReadyReward
	{
		TWeakObjectPtr<APlayerState> To;
		FString Key;
		int32 Reward = INDEX_NONE;
	};

	bool IsServer() const;
	const AGameStateBase* GetGameState() const;
	double GetSeconds() const;

	bool Adopt(const std::string& Text, const FString& Name);
	bool IsRunning() const { return Machine.GetProgram() != nullptr; }
	void PassTime();
	void SyncPlayers();
	void Join(APlayerState& State);
	void ClearOwnFacts();
	void WarnAboutMap();
	void Leave(int32 Member);
	int32 FindSlot(const AActor* Who);
	EQuestGraphResult Write(FName Fact, int32 Index, int32 Number, AActor* Who);
	EQuestGraphResult Finish(reuse::questgraph::Result Result);

	void Collect();
	void Publish();
	void HandOver();
	void UpdateViews();
	FQuestGraphFact ViewOf(int32 Fact, int32 Slot) const;

	void Announce(const TArray<FQuestGraphQuest>& Old);
	void Announce(const TArray<FQuestGraphFact>& Old);
	void Announce(const TArray<FQuestGraphStep>& Old);

	UFUNCTION()
	void OnRep_Quests(const TArray<FQuestGraphQuest>& Old) { Announce(Old); }
	UFUNCTION()
	void OnRep_Facts(const TArray<FQuestGraphFact>& Old) { Announce(Old); }
	UFUNCTION()
	void OnRep_Steps(const TArray<FQuestGraphStep>& Old) { Announce(Old); }

	UFUNCTION(NetMulticast, Unreliable)
	void MulticastStepFailed(FName Quest, FName Step);

	std::shared_ptr<const reuse::questgraph::Program> Program;
	reuse::questgraph::Machine Machine; // empty until enough players are here
	FString RunningName;
	double SecondsAtZero = 0; // world time at which the clock of the quests stood at 0
	TArray<FMember> Members;
	TArray<FEarlyFact> EarlyFacts;
	TArray<FFailure> Failures;
	TArray<FReadyReward> Ready; // to be handed over in this moment. What waits for an absent player is in Machine
	TSet<FName> Reported;       // events and facts that the game has used so far
	TSet<FString> Complained;
	double MapCheckAt = 0;
	bool bViewsStale = false, bPublishing = false, bToldFull = false, bToldFew = false, bToldUnbound = false, bMapUnchecked = false;
};
