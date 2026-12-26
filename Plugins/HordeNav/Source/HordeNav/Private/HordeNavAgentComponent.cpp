#include "HordeNavAgentComponent.h"

#include "AIController.h"
#include "Components/PrimitiveComponent.h"
#include "Engine/World.h"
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
	DOREPLIFETIME(UHordeNavAgentComponent, bPassesPawns);
}

void UHordeNavAgentComponent::BeginPlay()
{
	Super::BeginPlay();
	Pawn = Cast<APawn>(GetOwner());
	Movement = Pawn ? Pawn->GetMovementComponent() : nullptr;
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
		AloneSince = LostSince = -1.0;
		Horde->Join(*this);
		return;
	}
	Horde->Leave(*this);
	const bool bWasInReach = State == EHordeNavState::InReach;
	State = EHordeNavState::Idle;
	if (bDriven && Movement)
	{
		Movement->StopActiveMovement();
	}
	bDriven = false;
	EndCrossing();
	SetPassesPawns(false);
	if (bWasInReach)
	{
		OnReachChanged.Broadcast(false);
	}
}

void UHordeNavAgentComponent::SetHeld(bool bHold)
{
	bHeld = bHold;
	if (UHordeNavSubsystem* Horde = UHordeNavSubsystem::Get(this))
	{
		Horde->Horde.HoldAgent(Handle, bHold);
	}
}

bool UHordeNavAgentComponent::GetWantedMove(FVector& OutVelocity, FVector& OutNext, float& OutRemaining) const
{
	const UHordeNavSubsystem* Horde = UHordeNavSubsystem::Get(this);
	reuse::hordenav::Vec2 Velocity;
	reuse::hordenav::Vec3 Next;
	OutRemaining = -1.f;
	const bool bWanted = Horde && Handle && !Pawn->IsPlayerControlled() && Horde->Horde.WantedMove(Handle, Velocity, Next, OutRemaining);
	OutVelocity = FVector(Velocity.X, Velocity.Y, 0);
	OutNext = bWanted ? Horde->ToWorld(Next) : FVector::ZeroVector;
	return bWanted;
}

void UHordeNavAgentComponent::SetMovedByOthers(bool bOthers)
{
	bMovedByOthers = bOthers;
	if (UHordeNavSubsystem* Horde = UHordeNavSubsystem::Get(this))
	{
		Horde->Horde.LendAgent(Handle, bOthers);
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

void UHordeNavAgentComponent::OnRep_PassesPawns()
{
	UPrimitiveComponent* Body = Cast<UPrimitiveComponent>(GetOwner()->GetRootComponent());
	if (!Body || bPassesPawns == bPawnsIgnored)
	{
		return;
	}
	if (bPassesPawns)
	{
		ResponseBefore = static_cast<uint8>(Body->GetCollisionResponseToChannel(ECC_Pawn));
		Body->SetCollisionResponseToChannel(ECC_Pawn, ECR_Ignore);
	}
	else if (Body->GetCollisionResponseToChannel(ECC_Pawn) == ECR_Ignore) // Or the game has changed it meanwhile.
	{
		Body->SetCollisionResponseToChannel(ECC_Pawn, static_cast<ECollisionResponse>(ResponseBefore));
	}
	bPawnsIgnored = bPassesPawns;
}

void UHordeNavAgentComponent::SetPassesPawns(bool bPass)
{
	bPassesPawns = bPass;
	OnRep_PassesPawns();
}

void UHordeNavAgentComponent::BeginCrossing(const FHordeNavCrossingMove& Move, float InArcHeight)
{
	const uint8 Number = Crossing.Number + 1;
	Crossing = Move;
	Crossing.Number = Number;
	Crossing.bActive = true;
	CrossingTime = 0.f;
	ArcHeight = InArcHeight;
	CrossingAt = Move.Start;
	FeetToActor = Pawn->GetActorLocation() - Pawn->GetNavAgentLocation();
	bCarried = bMoveDuringCrossing && Movement != nullptr;
	if (bCarried)
	{
		Movement->StopMovementImmediately();
		if (UCharacterMovementComponent* Walking = Cast<UCharacterMovementComponent>(Movement))
		{
			ModeBefore = static_cast<uint8>(Walking->MovementMode.GetValue());
			Walking->DisableMovement();
		}
		SetPassesPawns(true);
	}
	bDriven = false;
	Pawn->SetActorRotation(FRotator(0, (Move.End - Move.Start).Rotation().Yaw, 0));
	Pawn->ForceNetUpdate();
	OnCrossingStarted.Broadcast(Crossing);
}

bool UHordeNavAgentComponent::AdvanceCrossing(const FVector& Landing, float DeltaTime)
{
	if (!bCarried)
	{
		return true;
	}
	const UCharacterMovementComponent* Walking = Cast<UCharacterMovementComponent>(Movement);
	if (Walking && Walking->MovementMode != MOVE_None)
	{
		return false; // The game has given it another movement mode: possessed, knocked away, killed. It stays where it is.
	}
	const float Seconds = FMath::Max(Crossing.Seconds, 0.05f), Before = Seconds - CrossingTime;
	CrossingTime += DeltaTime;
	const float T = FMath::Clamp(CrossingTime / Seconds, 0.f, 1.f);
	const FVector Left = Landing - CrossingAt;
	const double Share = Before > DeltaTime ? DeltaTime / Before : 1.0;
	CrossingAt.X += Left.X * Share;
	CrossingAt.Y += Left.Y * Share;
	const double Rise = Crossing.End.Z - Crossing.Start.Z;
	const bool bDrop = Crossing.Kind == EHordeNavCrossing::Drop;
	CrossingAt.Z = Crossing.Start.Z + (bDrop ? Rise * T * T : Rise * T + ArcHeight * 4 * T * (1 - T));
	Pawn->SetActorLocation(CrossingAt + FeetToActor);
	return T < 1.f;
}

void UHordeNavAgentComponent::EndCrossing()
{
	if (!Crossing.bActive)
	{
		return;
	}
	Crossing.bActive = false;
	UCharacterMovementComponent* Walking = Cast<UCharacterMovementComponent>(Movement);
	if (bCarried && Walking && Walking->MovementMode == MOVE_None)
	{
		Walking->SetMovementMode(ModeBefore == MOVE_NavWalking ? MOVE_NavWalking : MOVE_Walking); // Which turns into falling where there is no floor.
	}
	bCarried = false;
	State = Handle ? EHordeNavState::Travelling : EHordeNavState::Idle;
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

bool UHordeNavAgentComponent::HasOwnMove() const
{
	const AAIController* Controller = Cast<AAIController>(Pawn->GetController());
	return Controller && Controller->GetMoveStatus() != EPathFollowingStatus::Idle;
}

bool UHordeNavAgentComponent::IsMovedByOthers() const
{
	const bool bFree = bHeld || State == EHordeNavState::Idle || State == EHordeNavState::NoRoute;
	return bMovedByOthers || Pawn->IsPlayerControlled() || (bFree && HasOwnMove());
}

void UHordeNavAgentComponent::Drive(const FVector& Velocity, float DeltaTime)
{
	if (!Movement || IsMovedByOthers())
	{
		bDriven = false;
		return;
	}
	// Next to its target it stands, rather than turning this way and that to give way by a hand's breadth.
	const double Least = State == EHordeNavState::InReach ? 20 : 1;
	if (Velocity.SizeSquared() < Least * Least)
	{
		if (bDriven)
		{
			Movement->StopActiveMovement(); // Or a character that ticks seldom would still use the last velocity.
		}
		bDriven = false;
	}
	else
	{
		const double Now = GetWorld()->GetTimeSeconds();
		if (!bDriven || Now >= NextMovementCheck)
		{
			NextMovementCheck = Now + 0.5;
			StopOtherMovement();
			if (!Handle)
			{
				return; // That ran code of the game, which took it out of the horde.
			}
		}
		bDriven = true;
		Movement->RequestDirectMove(Velocity, false);
	}
	if (bFaceTarget && !bHeld && !bDriven && (State == EHordeNavState::InReach || State == EHordeNavState::OutOfReach))
	{
		FaceTarget(DeltaTime);
	}
}

void UHordeNavAgentComponent::StopOtherMovement()
{
	AAIController* Controller = Cast<AAIController>(Pawn->GetController());
	if (Controller && Controller->GetMoveStatus() != EPathFollowingStatus::Idle)
	{
		// A move from before the horde took over is no mistake. One that begins later is.
		if (bDriven && !bWarned)
		{
			UE_LOG(LogHordeNav, Warning, TEXT("%s was also moved by its AI controller. Remove its Move To, or call Set Held(true) or Set Moved By Others(true) first."), *Pawn->GetName());
			bWarned = true;
		}
		Controller->StopMovement();
	}
}

void UHordeNavAgentComponent::FaceTarget(float DeltaTime)
{
	const AActor* Target = GetTarget();
	if (!Target)
	{
		return;
	}
	const UCharacterMovementComponent* Walking = Cast<UCharacterMovementComponent>(Movement);
	const double Rate = Walking && Walking->RotationRate.Yaw > 0 ? Walking->RotationRate.Yaw : 360.0;
	const FRotator Now = Pawn->GetActorRotation();
	const double Turn = FMath::FindDeltaAngleDegrees(Now.Yaw, (Target->GetActorLocation() - Pawn->GetActorLocation()).Rotation().Yaw);
	const double Most = Rate * DeltaTime;
	if (FMath::Abs(Turn) > 1.0)
	{
		Pawn->SetActorRotation(FRotator(Now.Pitch, Now.Yaw + FMath::Clamp(Turn, -Most, Most), Now.Roll));
	}
}

void UHordeNavAgentComponent::CheckSetup(float NavigationRadius) const
{
	const FString Kind = Pawn->GetClass()->GetName();
	if (!Movement)
	{
		UE_LOG(LogHordeNav, Error, TEXT("%s has no pawn movement component: the horde cannot move it"), *Kind);
	}
	const UCharacterMovementComponent* Walking = Cast<UCharacterMovementComponent>(Movement);
	if (Walking && Walking->bUseRVOAvoidance)
	{
		UE_LOG(LogHordeNav, Warning, TEXT("%s has Use RVO Avoidance on, which works against the horde. Turn it off on its movement component."), *Kind);
	}
	const float Radius = Pawn->GetSimpleCollisionRadius();
	if (NavigationRadius > 0 && Radius > NavigationRadius + 2)
	{
		UE_LOG(LogHordeNav, Log, TEXT("%s has a collision radius of %.0f cm, the navigation mesh was made for %.0f. %s"), *Kind, Radius, NavigationRadius,
			Radius > NavigationRadius + 10 ? TEXT("It uses only ways that are wide enough.") : TEXT("It may scrape along walls."));
	}
}
