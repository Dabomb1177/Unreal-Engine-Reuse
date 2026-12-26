#include "TacticalAIComponent.h"

#include "AIController.h"
#include "BrainComponent.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Character.h"
#include "GameFramework/Controller.h"
#include "GameFramework/DamageType.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PawnMovementComponent.h"
#include "Navigation/PathFollowingComponent.h"
#include "Net/UnrealNetwork.h"
#include "TacticalAILog.h"
#include "TacticalAISubsystem.h"

UTacticalAIComponent::UTacticalAIComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
	SetIsReplicatedByDefault(true);
}

void UTacticalAIComponent::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(UTacticalAIComponent, State);
}

void UTacticalAIComponent::BeginPlay()
{
	Super::BeginPlay();
	if (GetOwner()->HasAuthority())
	{
		GetOwner()->OnTakeAnyDamage.AddUniqueDynamic(this, &UTacticalAIComponent::HandleDamage);
		if (bAutoJoin)
		{
			Join();
		}
	}
}

void UTacticalAIComponent::EndPlay(const EEndPlayReason::Type Reason)
{
	UTacticalAISubsystem* Subsystem = UTacticalAISubsystem::Get(this);
	if (Subsystem && IsInFight())
	{
		Subsystem->RemoveAgent(*this, Reason == EEndPlayReason::Destroyed);
	}
	Super::EndPlay(Reason);
}

// ------------------------------------------------------------------ the game speaks

bool UTacticalAIComponent::Join()
{
	UTacticalAISubsystem* Subsystem = UTacticalAISubsystem::Get(this);
	// Only between BeginPlay and EndPlay, so that nobody stays behind in the subsystem.
	if (!Subsystem || !HasBegunPlay() || IsInFight() || !GetOwner()->HasAuthority() || !Subsystem->AddAgent(*this))
	{
		return false;
	}
	bHadController = false;
	DamageTaken = 0.f;
	return true;
}

bool UTacticalAIComponent::Leave(bool bDied)
{
	UTacticalAISubsystem* Subsystem = UTacticalAISubsystem::Get(this);
	if (!Subsystem || !IsInFight())
	{
		return false;
	}
	Subsystem->RemoveAgent(*this, bDied);
	bTreePaused &= !bDied; // the dead need no behavior tree
	Follow(FTacticalOrder(), FTacticalState(), FVector::ZeroVector);
	return true;
}

bool UTacticalAIComponent::FinishAction(int32 Serial, bool bSuccess)
{
	UTacticalAISubsystem* Subsystem = UTacticalAISubsystem::Get(this);
	return Subsystem && IsInFight() && Subsystem->Fight.FinishAction(AgentId, uint32(Serial), bSuccess);
}

bool UTacticalAIComponent::ReportHit(float Damage, AActor* Attacker)
{
	UTacticalAISubsystem* Subsystem = UTacticalAISubsystem::Get(this);
	if (!Subsystem || !IsInFight())
	{
		return false;
	}
	Subsystem->Fight.ReportHit(AgentId, Subsystem->FindTarget(Attacker), Damage);
	return true;
}

void UTacticalAIComponent::HandleDamage(AActor* DamagedActor, float Damage, const UDamageType* DamageType, AController* InstigatedBy, AActor* DamageCauser)
{
	DamageTaken += IsInFight() ? FMath::Max(Damage, 0.f) : 0.f;
	if (DamageTaken >= HealthPoints && Status.Health >= 1.f && !bWarnedAboutDeath)
	{
		bWarnedAboutDeath = true;
		UE_LOG(LogTacticalAI, Warning, TEXT("%s took %.0f damage and fights on in full health. If it is dead, call Leave(true). Otherwise set Health Points to what it can take, and keep Status.Health up to date."),
			*GetOwner()->GetName(), DamageTaken);
	}
	ReportHit(Damage / FMath::Max(HealthPoints, 0.01f), InstigatedBy && InstigatedBy->GetPawn() ? InstigatedBy->GetPawn() : DamageCauser);
}

bool UTacticalAIComponent::TellAbout(AActor* Target, FVector Location, float Error)
{
	UTacticalAISubsystem* Subsystem = UTacticalAISubsystem::Get(this);
	return Subsystem && IsInFight() && Subsystem->Tell(AgentId, Target, Location, Error);
}

bool UTacticalAIComponent::SetFact(FName Fact, bool bValue)
{
	UTacticalAISubsystem* Subsystem = UTacticalAISubsystem::Get(this);
	const int32* Number = Subsystem && IsInFight() ? Subsystem->CustomFacts.Find(Fact) : nullptr;
	return Number && Subsystem->Fight.SetFact(AgentId, *Number, bValue);
}

FString UTacticalAIComponent::Explain() const
{
	const UTacticalAISubsystem* Subsystem = UTacticalAISubsystem::Get(this);
	return Subsystem && IsInFight() ? FString(UTF8_TO_TCHAR(Subsystem->Fight.Explain(AgentId).c_str())) : FString(TEXT("not in the fight"));
}

// ------------------------------------------------------------------ others who look after the character

bool UTacticalAIComponent::GetWantedMove(FVector& OutVelocity, FVector& OutNext, float& OutRemaining) const
{
	const APawn* Pawn = GetOwner<APawn>();
	const AAIController* Controller = Pawn ? Pawn->GetController<AAIController>() : nullptr;
	const UPathFollowingComponent* Following = Controller ? Controller->GetPathFollowingComponent() : nullptr;
	const bool bWalks = Following && Following->GetStatus() == EPathFollowingStatus::Moving;
	OutVelocity = OutNext = FVector::ZeroVector;
	OutRemaining = -1.f;
	if (!IsInFight() || (!Order.bActive && bWalks))
	{
		return false; // not our business: the game or a behavior tree moves it, if anybody does
	}
	if (!Order.bMove)
	{
		OutRemaining = 0.f; // it stands on purpose
		return false;
	}
	if (WayLeft < 0.f && bMoveCharacter && !bWalks)
	{
		return false; // it went as far as it could, and there is no way on
	}
	const UPawnMovementComponent* Movement = Pawn->GetMovementComponent();
	OutNext = bWalks && IsOnTheWay() ? Following->GetCurrentTargetLocation() : Order.Destination;
	OutVelocity = (OutNext - Pawn->GetActorLocation()).GetSafeNormal2D() * (Movement ? Movement->GetMaxSpeed() : 0.f);
	OutRemaining = WayLeft < 0.f ? float(FVector::Dist2D(Pawn->GetActorLocation(), Order.Destination)) : WayLeft;
	return true;
}

void UTacticalAIComponent::SetMovedByOthers(bool bOthers) { bMovedByOthers = bOthers; }

bool UTacticalAIComponent::HasLostController()
{
	const bool bHas = GetOwner<APawn>()->GetController() != nullptr;
	bHadController |= bHas;
	return bHadController && !bHas;
}

/** A game that forgot its part sees agents that walk about and do nothing, and has a hard time to find out why. */
void UTacticalAIComponent::CheckAnswers(const FTacticalOrder& NewOrder, int32 Unanswered)
{
	const bool bNeedsGame = NewOrder.bMayFire || (NewOrder.Verb != ETacticalVerb::None && NewOrder.Verb != ETacticalVerb::Fire && NewOrder.Verb != ETacticalVerb::Suppress);
	if (bNeedsGame && !bWarnedAboutOrders && !bOrderRead && !OnOrder.IsBound())
	{
		bWarnedAboutOrders = true;
		UE_LOG(LogTacticalAI, Error, TEXT("%s wants to act (%s), but nobody listens. Bind On Order and carry it out."), *GetOwner()->GetName(), *NewOrder.Action.ToString());
	}
	else if (Unanswered >= 3 && !bWarnedAboutAnswers && !bWarnedAboutOrders)
	{
		bWarnedAboutAnswers = true;
		UE_LOG(LogTacticalAI, Error, TEXT("%s was told to act three times and never heard how it ended. Call FinishAction with the serial of the order when a blow, reload, throw or the like is over."),
			*GetOwner()->GetName());
	}
}

// ------------------------------------------------------------------ carrying out orders

void UTacticalAIComponent::Follow(const FTacticalOrder& NewOrder, const FTacticalState& NewState, const FVector& LookAt)
{
	const FTacticalOrder Old = Order;
	Order = NewOrder;
	if (bMoveCharacter)
	{
		if (Order.bActive)
		{
			Move(LookAt);
		}
		else if (Old.bActive)
		{
			StopMoving();
		}
	}
	if (bPauseBehaviorTree)
	{
		PauseBehaviorTree(Order.bActive);
	}
	const bool bNews = Order.Serial != Old.Serial || Order.bActive != Old.bActive || Order.Verb != Old.Verb || Order.Target != Old.Target
		|| Order.Ally != Old.Ally || Order.bMayFire != Old.bMayFire || Order.bAimToHit != Old.bAimToHit || Order.bCrouch != Old.bCrouch;
	// The game may do anything in these two, even make us leave.
	if (!(NewState == State))
	{
		State = NewState;
		OnRep_State();
	}
	if (bNews)
	{
		const FTacticalOrder Now = Order;
		OnOrder.Broadcast(this, Now);
	}
}

void UTacticalAIComponent::Move(const FVector& LookAt)
{
	APawn* Pawn = GetOwner<APawn>();
	AAIController* Controller = Pawn ? Pawn->GetController<AAIController>() : nullptr;
	if (!Controller)
	{
		return;
	}
	Controller->SetFocalPoint(LookAt, EAIFocusPriority::Gameplay);
	if (!bMovedByOthers)
	{
		Duck(Order.bCrouch);
	}
	if (!Order.bMove)
	{
		if (bMoving)
		{
			Controller->StopMovement();
			bMoving = false;
		}
		return;
	}
	if (bMovedByOthers)
	{
		return; // the way goes on where they let go of it
	}
	const double Now = GetWorld()->GetTimeSeconds();
	const bool bInterrupted = Controller->GetMoveStatus() == EPathFollowingStatus::Idle && Now - MoveAskedAt > 0.5;
	if (!IsOnTheWay() || bInterrupted)
	{
		// The corners of the way were chosen for cover, so the character has to reach each of them.
		Controller->MoveToLocation(Order.Destination, 10.f, false, true, true, true);
		bMoving = true;
		MovingTo = Order.Destination;
		MoveAskedAt = Now;
	}
}

bool UTacticalAIComponent::IsOnTheWay() const { return bMoving && FVector::Distance(MovingTo, Order.Destination) <= 30.; }

void UTacticalAIComponent::StopMoving()
{
	APawn* Pawn = GetOwner<APawn>();
	if (AAIController* Controller = Pawn ? Pawn->GetController<AAIController>() : nullptr)
	{
		Controller->ClearFocus(EAIFocusPriority::Gameplay);
		if (bMoving)
		{
			Controller->StopMovement();
		}
	}
	Duck(false);
	bMoving = false;
}

void UTacticalAIComponent::Duck(bool bDown)
{
	ACharacter* Character = GetOwner<ACharacter>();
	if (!Character || bDown == bDucking)
	{
		return;
	}
	bDucking = bDown;
	if (bDown)
	{
		Character->Crouch();
	}
	else
	{
		Character->UnCrouch();
	}
}

void UTacticalAIComponent::PauseBehaviorTree(bool bPause)
{
	APawn* Pawn = GetOwner<APawn>();
	AAIController* Controller = Pawn && (bPause || bTreePaused) ? Pawn->GetController<AAIController>() : nullptr;
	UBrainComponent* Brain = Controller ? Controller->BrainComponent.Get() : nullptr;
	if (Brain && bPause && Brain->IsRunning())
	{
		Brain->StopLogic(TEXT("Tactical AI"));
		bTreePaused = true;
	}
	else if (Brain && !bPause)
	{
		Brain->RestartLogic();
		bTreePaused = false;
	}
}

// ------------------------------------------------------------------ what everybody sees

void UTacticalAIComponent::OnRep_State() { OnStateChanged.Broadcast(this, State); }

void UTacticalAIComponent::MulticastCallout_Implementation(ETacticalCallout Callout) { OnCallout.Broadcast(this, Callout); }
