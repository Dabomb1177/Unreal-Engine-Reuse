#include "QuestGraphTriggerComponent.h"

#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"
#include "QuestGraphComponent.h"
#include "QuestGraphPlayerComponent.h"
#include "QuestGraphSubsystem.h"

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
	if (UQuestGraphSubsystem* Subsystem = GetWorld()->GetSubsystem<UQuestGraphSubsystem>())
	{
		Subsystem->AddTrigger(this);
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

void UQuestGraphTriggerComponent::EndPlay(const EEndPlayReason::Type Reason)
{
	if (UQuestGraphSubsystem* Subsystem = GetWorld() ? GetWorld()->GetSubsystem<UQuestGraphSubsystem>() : nullptr)
	{
		Subsystem->RemoveTrigger(this);
	}
	if (Reason == EEndPlayReason::Destroyed || Reason == EEndPlayReason::RemovedFromWorld)
	{
		const TArray<FVisitor> Inside = Visitors;
		for (const FVisitor& Mine : Inside)
		{
			if (Mine.Pawn.IsValid())
			{
				Leave(Mine.Pawn.Get()); // where there is no box any more, nobody is in it
			}
		}
	}
	Super::EndPlay(Reason);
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
	const TArray<TWeakObjectPtr<UQuestGraphTriggerComponent>> Around = TriggersAt(To);
	if (To)
	{
		LeaveElsewhere(*To, Around);
	}
	for (const TWeakObjectPtr<UQuestGraphTriggerComponent>& Trigger : Around)
	{
		if (Trigger.IsValid())
		{
			Trigger->Enter(To);
		}
	}
}

/**
 * A player who is new, or whose quests have just been loaded, may be remembered in a box where the new pawn is not.
 * Boxes that the pawn is in report the right value themselves.
 */
void UQuestGraphTriggerComponent::LeaveElsewhere(APawn& Pawn, const TArray<TWeakObjectPtr<UQuestGraphTriggerComponent>>& Around)
{
	const UQuestGraphSubsystem* Subsystem = Pawn.GetWorld()->GetSubsystem<UQuestGraphSubsystem>();
	UQuestGraphComponent* Quests = UQuestGraphComponent::GetQuestGraph(&Pawn);
	if (!Subsystem || !Quests)
	{
		return;
	}
	for (const UQuestGraphTriggerComponent* Other : Subsystem->GetTriggers())
	{
		const bool bReported = Around.ContainsByPredicate([Other](const TWeakObjectPtr<UQuestGraphTriggerComponent>& Mine)
			{ return Mine.IsValid() && Mine->Fact == Other->Fact; });
		FQuestGraphFact Now;
		if (!Other->Fact.IsNone() && !bReported && Quests->GetFact(Other->Fact, &Pawn, Now) && Now.Value == Other->ValueInside)
		{
			Quests->SetFact(Other->Fact, Other->ValueOutside, &Pawn);
		}
	}
}

UQuestGraphTriggerComponent* UQuestGraphTriggerComponent::FindToUse(FName Wanted, const FVector& Where, const AActor* Who)
{
	const UWorld* World = Who ? Who->GetWorld() : nullptr;
	const UQuestGraphSubsystem* Subsystem = World ? World->GetSubsystem<UQuestGraphSubsystem>() : nullptr;
	if (!Subsystem || Wanted.IsNone())
	{
		return nullptr;
	}
	UQuestGraphTriggerComponent* Best = nullptr;
	double BestDistance = 0;
	for (UQuestGraphTriggerComponent* Mine : Subsystem->GetTriggers())
	{
		if (Mine->bInteraction && Mine->Event == Wanted && Mine->IsInReach(Who))
		{
			// Where comes from a client and can be anything. A distance that is no number never beats another trigger.
			const double Distance = FVector::DistSquared(Mine->GetComponentLocation(), Where);
			if (!Best || Distance < BestDistance)
			{
				Best = Mine;
				BestDistance = Distance;
			}
		}
	}
	return Best;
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
		Component->ServerUse(Event, GetComponentLocation());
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
