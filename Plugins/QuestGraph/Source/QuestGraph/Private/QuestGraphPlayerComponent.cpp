#include "QuestGraphPlayerComponent.h"

#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Net/UnrealNetwork.h"
#include "QuestGraphTriggerComponent.h"

namespace
{
constexpr int32 MaxUsesPerSecond = 20;
}

UQuestGraphPlayerComponent::UQuestGraphPlayerComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
	SetIsReplicatedByDefault(true);
}

void UQuestGraphPlayerComponent::ServerUse_Implementation(UQuestGraphTriggerComponent* Trigger)
{
	const double Now = GetWorld()->GetTimeSeconds();
	if (Now - SecondStarted >= 1.0)
	{
		SecondStarted = Now;
		UsesThisSecond = 0;
	}
	if (++UsesThisSecond > MaxUsesPerSecond)
	{
		return;
	}
	const APlayerController* Controller = GetOwner<APlayerController>();
	APawn* Pawn = Controller ? Controller->GetPawn() : nullptr;
	ClientUseAnswered(Trigger, !Trigger ? EQuestGraphResult::Invalid :
		!Trigger->IsInReach(Pawn) ? EQuestGraphResult::OutOfReach : Trigger->Use(Pawn));
}

void UQuestGraphPlayerComponent::ClientUseAnswered_Implementation(UQuestGraphTriggerComponent* Trigger, EQuestGraphResult Result)
{
	OnUseAnswered.Broadcast(Trigger, Result);
}

void UQuestGraphPlayerComponent::ClientReward_Implementation(FName Reward, int32 Amount, FName Quest)
{
	OnMyReward.Broadcast(Reward, Amount, Quest);
}

void UQuestGraphPlayerComponent::ShowFacts(const TArray<FQuestGraphFact>& NewFacts)
{
	const TArray<FQuestGraphFact> Old = MoveTemp(Facts);
	Facts = NewFacts;
	OnRep_Facts(Old);
}

void UQuestGraphPlayerComponent::OnRep_Facts(const TArray<FQuestGraphFact>& Old)
{
	const TArray<FQuestGraphFact> New = Facts;
	for (const FQuestGraphFact& Mine : New)
	{
		if (!Old.Contains(Mine))
		{
			OnMyFactChanged.Broadcast(Mine);
		}
	}
}

void UQuestGraphPlayerComponent::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME_CONDITION(UQuestGraphPlayerComponent, Facts, COND_OwnerOnly);
}
