#include "HordeNavAgentComponent.h"

#include "AIController.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PawnMovementComponent.h"
#include "HordeNavSubsystem.h"
#include "Navigation/PathFollowingComponent.h"
#include "Net/UnrealNetwork.h"

UHordeNavAgentComponent::UHordeNavAgentComponent()
{
	PrimaryComponentTick.bCanEverTick = false; // The subsystem moves all agents together.
	SetIsReplicatedByDefault(true);
}

void UHordeNavAgentComponent::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(UHordeNavAgentComponent, Crossing);
}

void UHordeNavAgentComponent::BeginPlay()
{
	Super::BeginPlay();
	Pawn = Cast<APawn>(GetOwner());
	if (!Pawn)
	{
		UE_LOG(LogHordeNav, Error, TEXT("%s is not a pawn: its Horde Nav Agent does nothing"), *GetOwner()->GetName());
	}
	if (bAutoJoin)
	{
		SetInHorde(true);
	}
}

void UHordeNavAgentComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	SetInHorde(false);
	Super::EndPlay(EndPlayReason);
}

void UHordeNavAgentComponent::SetInHorde(bool bJoin)
{
	UHordeNavSubsystem* Horde = UHordeNavSubsystem::Get(this);
	if (!Horde || !Horde->IsServer() || !Pawn || !Pawn->HasAuthority() || bJoin == (Handle != 0))
	{
		return;
	}
	if (bJoin)
	{
		NextMovementCheck = 0.0;
		Horde->Join(*this);
		return;
	}
	Horde->Leave(*this);
	EndCrossing();
	if (State == EHordeNavState::InReach)
	{
		OnReachChanged.Broadcast(false);
	}
	State = EHordeNavState::Idle;
}

void UHordeNavAgentComponent::SetHeld(bool bHold)
{
	bHeld = bHold;
	if (UHordeNavSubsystem* Horde = UHordeNavSubsystem::Get(this))
	{
		Horde->Horde.HoldAgent(Handle, bHold);
	}
}

bool UHordeNavAgentComponent::ChaseOnly(AActor* Target)
{
	UHordeNavSubsystem* Horde = UHordeNavSubsystem::Get(this);
	if (!Horde || !Handle)
	{
		return false;
	}
	Horde->SyncTargets(); // The target may be a player who has just spawned.
	const UHordeNavSubsystem::FTarget* Found = Target ? Horde->FindTarget(Target) : nullptr;
	return (Found || !Target) && Horde->Horde.AssignGoal(Handle, Found ? Found->Handle : 0);
}

AActor* UHordeNavAgentComponent::GetTarget() const
{
	const UHordeNavSubsystem* Horde = UHordeNavSubsystem::Get(this);
	const uint32 Goal = Horde ? Horde->Horde.GoalOf(Handle) : 0;
	const UHordeNavSubsystem::FTarget* Found = Goal ? Horde->Targets.FindByPredicate([Goal](const UHordeNavSubsystem::FTarget& T) { return T.Handle == Goal; }) : nullptr;
	return Found ? Found->Actor.Get() : nullptr;
}

float UHordeNavAgentComponent::GetRemainingDistance() const
{
	const UHordeNavSubsystem* Horde = UHordeNavSubsystem::Get(this);
	return Horde ? Horde->Horde.Remaining(Handle) : 0.f;
}

void UHordeNavAgentComponent::OnRep_Crossing(const FHordeNavCrossingMove& Previous)
{
	if (Previous.bActive && (!Crossing.bActive || Crossing.Number != Previous.Number))
	{
		OnCrossingFinished.Broadcast(Previous);
	}
	if (Crossing.bActive && (!Previous.bActive || Crossing.Number != Previous.Number))
	{
		OnCrossingStarted.Broadcast(Crossing);
	}
}

void UHordeNavAgentComponent::BeginCrossing(const FHordeNavCrossingMove& Move, float InArcHeight)
{
	const uint8 Number = Crossing.Number + 1;
	Crossing = Move;
	Crossing.Number = Number;
	Crossing.bActive = true;
	CrossingTime = 0.f;
	ArcHeight = InArcHeight;
	FeetToActor = Pawn->GetActorLocation() - Pawn->GetNavAgentLocation();
	UCharacterMovementComponent* Movement = Cast<UCharacterMovementComponent>(Pawn->GetMovementComponent());
	if (Movement && bMoveDuringCrossing)
	{
		ModeBefore = static_cast<uint8>(Movement->MovementMode.GetValue());
		Movement->StopMovementImmediately();
		Movement->DisableMovement();
	}
	Pawn->SetActorRotation(FRotator(0, (Move.End - Move.Start).Rotation().Yaw, 0));
	Pawn->ForceNetUpdate();
	OnCrossingStarted.Broadcast(Crossing);
}

bool UHordeNavAgentComponent::AdvanceCrossing(float DeltaTime)
{
	if (!bMoveDuringCrossing)
	{
		return false;
	}
	CrossingTime += DeltaTime;
	const float T = FMath::Clamp(CrossingTime / FMath::Max(Crossing.Seconds, 0.05f), 0.f, 1.f);
	const FVector Way = Crossing.End - Crossing.Start;
	const bool bDrop = Crossing.Kind == EHordeNavCrossing::Drop;
	const double Height = bDrop ? Way.Z * T * T : Way.Z * T + ArcHeight * 4 * T * (1 - T);
	Pawn->SetActorLocation(Crossing.Start + FeetToActor + FVector(Way.X * T, Way.Y * T, Height));
	return T >= 1.f;
}

void UHordeNavAgentComponent::EndCrossing()
{
	if (!Crossing.bActive)
	{
		return;
	}
	Crossing.bActive = false;
	UCharacterMovementComponent* Movement = Cast<UCharacterMovementComponent>(Pawn->GetMovementComponent());
	if (Movement && Movement->MovementMode == MOVE_None && ModeBefore != MOVE_None)
	{
		Movement->SetMovementMode(static_cast<EMovementMode>(ModeBefore));
	}
	ModeBefore = MOVE_None;
	Pawn->ForceNetUpdate();
	OnCrossingFinished.Broadcast(Crossing);
}

void UHordeNavAgentComponent::FinishCrossing()
{
	UHordeNavSubsystem* Horde = UHordeNavSubsystem::Get(this);
	if (Horde && Horde->Horde.FinishCrossing(Handle))
	{
		EndCrossing();
	}
}

void UHordeNavAgentComponent::Drive(const FVector& Velocity, float DeltaTime)
{
	if (UPawnMovementComponent* Movement = Pawn->GetMovementComponent())
	{
		Movement->RequestDirectMove(Velocity, false);
	}
	const AActor* Target = bFaceTarget && !bHeld && State == EHordeNavState::InReach && Velocity.SizeSquared() < 50 * 50 ? GetTarget() : nullptr;
	if (Target)
	{
		const ACharacter* Character = Cast<ACharacter>(Pawn);
		const float Rate = Character && Character->GetCharacterMovement()->RotationRate.Yaw > 0 ? Character->GetCharacterMovement()->RotationRate.Yaw : 360.f;
		const FRotator Now = Pawn->GetActorRotation();
		const double Turn = FMath::FindDeltaAngleDegrees(Now.Yaw, (Target->GetActorLocation() - Pawn->GetActorLocation()).Rotation().Yaw);
		const double Most = Rate * DeltaTime;
		Pawn->SetActorRotation(FRotator(Now.Pitch, Now.Yaw + FMath::Clamp(Turn, -Most, Most), Now.Roll));
	}
}

void UHordeNavAgentComponent::StopOtherMovement()
{
	AAIController* Controller = Cast<AAIController>(Pawn->GetController());
	if (Controller && Controller->GetMoveStatus() != EPathFollowingStatus::Idle)
	{
		Controller->StopMovement();
		if (!bWarned)
		{
			UE_LOG(LogHordeNav, Warning, TEXT("%s was also moved by its AI controller. Remove its Move To, or call Set In Horde(false) first."), *Pawn->GetName());
		}
		bWarned = true;
	}
}
