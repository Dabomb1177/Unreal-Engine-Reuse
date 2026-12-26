#include "TacticalAIComponent.h"

#include "AIController.h"
#include "BrainComponent.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Character.h"
#include "GameFramework/Controller.h"
#include "GameFramework/DamageType.h"
#include "GameFramework/Pawn.h"
#include "Net/UnrealNetwork.h"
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
	return Subsystem && HasBegunPlay() && !IsInFight() && GetOwner()->HasAuthority() && Subsystem->AddAgent(*this);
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
	Duck(Order.bCrouch);
	if (!Order.bMove)
	{
		if (bMoving)
		{
			Controller->StopMovement();
			bMoving = false;
		}
		return;
	}
	const double Now = GetWorld()->GetTimeSeconds();
	const bool bElsewhere = !bMoving || FVector::Distance(MovingTo, Order.Destination) > 30.;
	const bool bInterrupted = Controller->GetMoveStatus() == EPathFollowingStatus::Idle && Now - MoveAskedAt > 0.5;
	if (bElsewhere || bInterrupted)
	{
		// The corners of the way were chosen for cover, so the character has to reach each of them.
		Controller->MoveToLocation(Order.Destination, 10.f, false, true, true, true);
		bMoving = true;
		MovingTo = Order.Destination;
		MoveAskedAt = Now;
	}
}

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
