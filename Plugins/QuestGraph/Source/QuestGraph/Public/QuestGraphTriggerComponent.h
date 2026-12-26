#pragma once

#include "Components/BoxComponent.h"
#include "CoreMinimal.h"
#include "QuestGraphTypes.h"
#include "QuestGraphTriggerComponent.generated.h"

class APawn;
class APlayerState;

DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FQuestGraphTriggered, APlayerState*, Player, EQuestGraphResult, Result);

/**
 * A box that tells the quests that a player has come in, is inside, or has used something. Everything is decided on
 * the server, so the actor it is on does not need to replicate as long as it is part of the map.
 */
UCLASS(ClassGroup = (Reuse), meta = (BlueprintSpawnableComponent))
class QUESTGRAPH_API UQuestGraphTriggerComponent : public UBoxComponent
{
	GENERATED_BODY()

public:
	UQuestGraphTriggerComponent();

	/** Raised when a player comes in, or by Use if bInteraction is set. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "QuestGraph")
	FName Event;

	/** Only Use raises the event, not walking in. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "QuestGraph")
	bool bInteraction = false;

	/** How far from the box a client may stand when it calls Use, in centimetres. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "QuestGraph", meta = (ClampMin = "0", EditCondition = "bInteraction"))
	float Reach = 250.f;

	/** A `world player` fact that is ValueInside while the player is in the box and ValueOutside after that. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "QuestGraph")
	FName Fact;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "QuestGraph")
	FName ValueInside = TEXT("true");

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "QuestGraph")
	FName ValueOutside = TEXT("false");

	/** On the server, after the event has been raised. For example to remove what was picked up if Result is Applied. */
	UPROPERTY(BlueprintAssignable, Category = "QuestGraph")
	FQuestGraphTriggered OnTriggered;

	/**
	 * Call this where the game handles its interaction key, with the player's pawn. On a client it asks the server and
	 * returns Sent; there Who has to be the pawn or controller of this machine's player.
	 */
	UFUNCTION(BlueprintCallable, Category = "QuestGraph")
	EQuestGraphResult Use(AActor* Who);

	UFUNCTION(BlueprintPure, Category = "QuestGraph")
	bool IsInReach(const AActor* Who) const;

	/** A player has changed from one pawn to another; either can be null. Called by the quests. */
	static void PawnTaken(APawn* From, APawn* To);

	/** Of the triggers that raise this event and that Who can reach and use, the one nearest to Where. Null if there is none. */
	static UQuestGraphTriggerComponent* FindToUse(FName Wanted, const FVector& Where, const AActor* Who);

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
	struct FVisitor
	{
		TWeakObjectPtr<APawn> Pawn;
		TWeakObjectPtr<APlayerState> Player;
		bool bTold = false;
	};

	static void LeaveElsewhere(APawn& Pawn, const TArray<TWeakObjectPtr<UQuestGraphTriggerComponent>>& Around);
	void Enter(APawn* Pawn);
	void Leave(const APawn* Pawn);

	UFUNCTION()
	void OnBegin(UPrimitiveComponent* Mine, AActor* Other, UPrimitiveComponent* OtherPart, int32 BodyIndex, bool bFromSweep,
		const FHitResult& Hit);
	UFUNCTION()
	void OnEnd(UPrimitiveComponent* Mine, AActor* Other, UPrimitiveComponent* OtherPart, int32 BodyIndex);

	TArray<FVisitor> Visitors;
};
