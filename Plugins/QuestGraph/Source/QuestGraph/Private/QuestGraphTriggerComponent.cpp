#include "QuestGraphTriggerComponent.h"

#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"
#include "QuestGraphComponent.h"
#include "QuestGraphPlayerComponent.h"

UQuestGraphTriggerComponent::UQuestGraphTriggerComponent()
{
	InitBoxExtent(FVector(100.0));
	SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	SetCollisionObjectType(ECC_WorldDynamic);
	SetCollisionResponseToAllChannels(ECR_Ignore);
	SetCollisionResponseToChannel(ECC_Pawn, ECR_Overlap);
	SetGenerateOverlapEvents(true);
	SetCanEverAffectNavigation(false);
}

void UQuestGraphTriggerComponent::BeginPlay()
{
	Super::BeginPlay();
	if (GetNetMode() == NM_Client)
	{
		return;
	}
	OnComponentBeginOverlap.AddDynamic(this, &UQuestGraphTriggerComponent::OnBegin);
	OnComponentEndOverlap.AddDynamic(this, &UQuestGraphTriggerComponent::OnEnd);
	if (const AGameStateBase* GameState = GetWorld()->GetGameState())
	{
		TArray<APawn*> Inside;
		for (const APlayerState* State : GameState->PlayerArray)
		{
			APawn* Pawn = State ? State->GetPawn() : nullptr;
			if (Pawn && IsOverlappingActor(Pawn))
			{
				Inside.Add(Pawn);
			}
		}
		for (APawn* Pawn : Inside)
		{
			Enter(Pawn);
		}
	}
}

void UQuestGraphTriggerComponent::OnBegin(UPrimitiveComponent*, AActor* Other, UPrimitiveComponent*, int32, bool, const FHitResult&)
{
	Enter(Cast<APawn>(Other));
}

void UQuestGraphTriggerComponent::OnEnd(UPrimitiveComponent*, AActor* Other, UPrimitiveComponent*, int32)
{
	const APawn* Pawn = Cast<APawn>(Other);
	if (Pawn && !IsOverlappingActor(Pawn)) // another part of the pawn may still be inside
	{
		Leave(Pawn);
	}
}

void UQuestGraphTriggerComponent::PawnTaken(APawn* From, APawn* To)
{
	const auto TriggersAt = [](const APawn* Pawn)
	{
		TArray<UPrimitiveComponent*> Parts;
		if (Pawn)
		{
			Pawn->GetOverlappingComponents(Parts);
		}
		TArray<TWeakObjectPtr<UQuestGraphTriggerComponent>> Found;
		for (UPrimitiveComponent* Part : Parts)
		{
			if (UQuestGraphTriggerComponent* Trigger = Cast<UQuestGraphTriggerComponent>(Part))
			{
				Found.Add(Trigger);
			}
		}
		return Found;
	};
	for (const TWeakObjectPtr<UQuestGraphTriggerComponent>& Trigger : TriggersAt(From))
	{
		if (Trigger.IsValid())
		{
			Trigger->Leave(From);
		}
	}
	for (const TWeakObjectPtr<UQuestGraphTriggerComponent>& Trigger : TriggersAt(To))
	{
		if (Trigger.IsValid())
		{
			Trigger->Enter(To);
		}
	}
}

/** Also called again for a pawn that is inside already, when its player or the quests are new. */
void UQuestGraphTriggerComponent::Enter(APawn* Pawn)
{
	APlayerState* Player = Pawn ? Pawn->GetPlayerState() : nullptr;
	UQuestGraphComponent* Quests = UQuestGraphComponent::GetQuestGraph(this);
	if (!Player || !Quests)
	{
		return; // The quests call PawnTaken as soon as they know who this is.
	}
	const auto IsMine = [=](const FVisitor& Mine) { return Mine.Pawn.Get() == Pawn && Mine.Player.Get() == Player; };
	FVisitor* Visitor = Visitors.FindByPredicate(IsMine);
	if (!Visitor)
	{
		Visitors.RemoveAll([=](const FVisitor& Mine) { return !Mine.Pawn.IsValid() || Mine.Pawn.Get() == Pawn; });
		Visitor = &Visitors.AddDefaulted_GetRef();
		Visitor->Pawn = Pawn;
		Visitor->Player = Player;
	}
	const bool bTell = !Visitor->bTold && !bInteraction && !Event.IsNone();
	Visitor->bTold = true;
	if (!Fact.IsNone())
	{
		Quests->SetFact(Fact, ValueInside, Player);
	}
	if (bTell && IsValid(Quests))
	{
		const EQuestGraphResult Result = Quests->RaiseEvent(Event, Player);
		if (Result == EQuestGraphResult::NotRunning || Result == EQuestGraphResult::NoSuchPlayer)
		{
			Visitor = Visitors.FindByPredicate(IsMine);
			if (Visitor)
			{
				Visitor->bTold = false;
			}
			return;
		}
		OnTriggered.Broadcast(Player, Result);
	}
}

void UQuestGraphTriggerComponent::Leave(const APawn* Pawn)
{
	const FVisitor* Visitor = Visitors.FindByPredicate([Pawn](const FVisitor& Mine) { return Mine.Pawn.Get() == Pawn; });
	if (!Visitor)
	{
		return;
	}
	APlayerState* Player = Visitor->Player.Get();
	Visitors.RemoveAll([Pawn](const FVisitor& Mine) { return !Mine.Pawn.IsValid() || Mine.Pawn.Get() == Pawn; });
	UQuestGraphComponent* Quests = UQuestGraphComponent::GetQuestGraph(this);
	FQuestGraphFact Now;
	// Where two boxes meet, the next one may have set its own value already. Before the quests begin nothing can be
	// read, but then every box a player is in reports again at the beginning.
	if (Player && Quests && !Fact.IsNone() && (!Quests->GetFact(Fact, Player, Now) || Now.Value == ValueInside))
	{
		Quests->SetFact(Fact, ValueOutside, Player);
	}
}

EQuestGraphResult UQuestGraphTriggerComponent::Use(AActor* Who)
{
	if (!bInteraction || Event.IsNone())
	{
		return EQuestGraphResult::Invalid;
	}
	if (GetNetMode() == NM_Client)
	{
		const APawn* Pawn = Cast<APawn>(Who);
		const APlayerController* Controller = Cast<APlayerController>(Pawn ? Pawn->GetController() : Who);
		UQuestGraphPlayerComponent* Component = Controller ? Controller->FindComponentByClass<UQuestGraphPlayerComponent>() : nullptr;
		if (!Component)
		{
			return EQuestGraphResult::NoSuchPlayer;
		}
		Component->ServerUse(this);
		return EQuestGraphResult::Sent;
	}
	UQuestGraphComponent* Quests = UQuestGraphComponent::GetQuestGraph(this);
	if (!Quests)
	{
		return EQuestGraphResult::NotRunning;
	}
	const TWeakObjectPtr<APlayerState> Player = UQuestGraphComponent::FindPlayer(Who);
	const EQuestGraphResult Result = Quests->RaiseEvent(Event, Who);
	OnTriggered.Broadcast(Player.Get(), Result);
	return Result;
}

bool UQuestGraphTriggerComponent::IsInReach(const AActor* Who) const
{
	if (!Who)
	{
		return false;
	}
	const FVector Extent = GetScaledBoxExtent();
	const FVector Local = GetComponentQuat().UnrotateVector(Who->GetActorLocation() - GetComponentLocation());
	const FVector Outside(FMath::Max(0.0, FMath::Abs(Local.X) - Extent.X), FMath::Max(0.0, FMath::Abs(Local.Y) - Extent.Y),
		FMath::Max(0.0, FMath::Abs(Local.Z) - Extent.Z));
	return Outside.SizeSquared() <= FMath::Square(double(Reach));
}
