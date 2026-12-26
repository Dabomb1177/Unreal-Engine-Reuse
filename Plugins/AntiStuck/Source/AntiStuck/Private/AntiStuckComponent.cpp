#include "AntiStuckComponent.h"

#include "AntiStuckSubsystem.h"
#include "AntiStuckSurroundings.h"
#include "Components/CapsuleComponent.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/Controller.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Misc/Crc.h"
#include "NavigationData.h"
#include "Navigation/CrowdFollowingComponent.h"
#include "Navigation/PathFollowingComponent.h"

DEFINE_LOG_CATEGORY_STATIC(LogAntiStuck, Log, All);

namespace Rules = reuse::antistuck;

namespace
{
void IgnoreEachOther(ACharacter& A, ACharacter& B, bool bIgnore)
{
	A.GetCapsuleComponent()->IgnoreActorWhenMoving(&B, bIgnore);
	B.GetCapsuleComponent()->IgnoreActorWhenMoving(&A, bIgnore);
}
}

static_assert(static_cast<int>(EAntiStuckMotion::Jammed) == static_cast<int>(Rules::Motion::Jammed));
static_assert(static_cast<int>(EAntiStuckCause::Unexplained) + 1 == static_cast<int>(Rules::Cause::Count));
static_assert(static_cast<int>(EAntiStuckAction::Relocate) + 1 == static_cast<int>(Rules::Action::Count));

UAntiStuckComponent::UAntiStuckComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	// The movement component waits for this one, so this must not be later than TG_PrePhysics.
	PrimaryComponentTick.TickGroup = TG_PrePhysics;
}

void UAntiStuckComponent::BeginPlay()
{
	Super::BeginPlay();
	ACharacter* Owner = Cast<ACharacter>(GetOwner());
	if (!Owner)
	{
		UE_LOG(LogAntiStuck, Warning, TEXT("%s is not a character, so AntiStuck cannot help it"), *GetOwner()->GetName());
	}
	Shared = GetWorld()->GetSubsystem<UAntiStuckSubsystem>();
	if (!Owner || !Owner->HasAuthority() || !Shared)
	{
		SetComponentTickEnabled(false);
		return;
	}
	Character = Owner;

	Rules::Settings Settings;
	Settings.ConfirmTime = ConfirmTime;
	Settings.MaxAssistedStep = MaxAssistedStep;
	Settings.MaxHopHeight = MaxHopHeight;
	Settings.MaxLocalWalk = MaxLocalWalk;
	Settings.MaxDrop = MaxDrop;
	Settings.bMaySqueeze = bMaySqueeze;
	Settings.bMayRelocate = bMayRelocate;
	Settings.RelocatePlayerDistance = RelocatePlayerDistance;
	Settings.bReturnToNavmesh = bReturnToNavmesh;
	const uint32 Number = Shared->Join();
	Rescue = Rules::Unsticker(Number, Settings);

	// Path following gives its orders, this component may replace them, and then the character moves.
	Character->GetCharacterMovement()->AddTickPrerequisiteComponent(this);
	SetComponentTickInterval(0.01f * (1 + Number % 10)); // Characters that spawn together do not tick together.
}

void UAntiStuckComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	LetGo();
	StopPassing();
	Super::EndPlay(EndPlayReason);
}

void UAntiStuckComponent::SetPaused(bool bInPaused)
{
	bPaused = bInPaused;
	if (bPaused)
	{
		LetGo();
	}
}

void UAntiStuckComponent::LetGo()
{
	Rescue.Reset();
	LastBase = nullptr;
	bOwnInput = false;
	SetStepHeight(0);
	SetAvoidance(true);
	PassThroughCharacters(false);
	Mover.SetMovedByOthers(false);
}

bool UAntiStuckComponent::IsMovedByTheGame() const
{
	const UCharacterMovementComponent* Movement = Character->GetCharacterMovement();
	return bPaused || Character->IsPlayerControlled() || Character->HasAnyRootMotion() || Movement->GetMaxSpeed() < 1
		|| !(Movement->IsMovingOnGround() || Movement->IsFalling())
		|| (PathFollowing.IsValid() && PathFollowing->GetCurrentCustomLinkOb())
		// A short montage is an attack, a flinch or a climb. What was begun before it goes on.
		|| (MontageTime > 0 && MontageTime < LongForAnimation && Rescue.IsWatching());
}

void UAntiStuckComponent::WatchAnimation(float DeltaTime)
{
	const bool bBefore = IsMovedByRootMotion(), bRootMotion = Character->HasAnyRootMotion();
	FVector Velocity, Next;
	double Remaining;
	const bool bAsked = bRootMotion && ((PathFollowing.IsValid() && PathFollowing->GetStatus() == EPathFollowingStatus::Moving)
		|| !GetInput().IsZero() || Mover.Ask(Velocity, Next, Remaining));
	RootMotionTime = bAsked ? RootMotionTime + DeltaTime : 0;
	MontageTime = Character->GetCurrentMontage() ? MontageTime + DeltaTime : 0;
	if (IsMovedByRootMotion() && !bBefore && Shared->IsFirstOf(Character->GetClass(), TEXT("RootMotion")))
	{
		UE_LOG(LogAntiStuck, Warning, TEXT("%s walks by root motion, so AntiStuck cannot steer it and leaves it alone. To get help, open its ")
			TEXT("Animation Blueprint, Class Defaults, and set Root Motion Mode to 'Root Motion from Montages Only'; then turn on ")
			TEXT("Force Root Lock in its walk and run animations, and set Max Walk Speed to the speed they were made for"),
			*Character->GetClass()->GetName());
	}
}

void UAntiStuckComponent::FindController()
{
	AController* Current = Character->GetController();
	if (Current != Controller.Get())
	{
		if (Controller.IsValid())
		{
			RemoveTickPrerequisiteActor(Controller.Get());
		}
		Controller = Current;
		if (Current)
		{
			AddTickPrerequisiteActor(Current); // It may give input or ask for a new path.
		}
	}
	UPathFollowingComponent* Following = Current ? Current->FindComponentByClass<UPathFollowingComponent>() : nullptr;
	if (Following == PathFollowing.Get())
	{
		return;
	}
	if (PathFollowing.IsValid())
	{
		RemoveTickPrerequisiteComponent(PathFollowing.Get());
	}
	PathFollowing = Following;
	// When it ticks in a later group, its orders are for the next frame and are there already.
	if (Following && Following->PrimaryComponentTick.TickGroup <= PrimaryComponentTick.TickGroup)
	{
		AddTickPrerequisiteComponent(Following);
	}
}

void UAntiStuckComponent::FindMover()
{
	const UActorComponent* const Before = Mover.Get();
	Mover.Find(*Character);
	UActorComponent* const Found = Mover.Get();
	if (Found && Found != Before && Found->PrimaryComponentTick.TickGroup <= PrimaryComponentTick.TickGroup)
	{
		AddTickPrerequisiteComponent(Found);
	}
}

FVector UAntiStuckComponent::TakeCarried(const FVector& Feet)
{
	UPrimitiveComponent* Base = Character->GetMovementBase();
	FVector Carried = FVector::ZeroVector;
	if (Base)
	{
		const FTransform Transform = Base->GetComponentTransform();
		if (LastBase.Get() == Base)
		{
			Carried = Transform.TransformPosition(LastBaseTransform.InverseTransformPosition(LastFeet)) - LastFeet;
		}
		LastBaseTransform = Transform;
	}
	LastBase = Base;
	LastFeet = Feet;
	return Carried;
}

FVector UAntiStuckComponent::GetInput() const
{
	const UCharacterMovementComponent* Movement = Character->GetCharacterMovement();
	FVector Input = Movement->GetPendingInputVector();
	if (Input.IsNearlyZero() && !bOwnInput)
	{
		Input = Movement->GetLastInputVector();
	}
	Input.Z = 0;
	return Input.GetSafeNormal();
}

FVector UAntiStuckComponent::FollowPath(AntiStuck::FSurroundings& Around, const FVector& Feet)
{
	const UPathFollowingComponent& Following = *PathFollowing.Get();
	const FNavPathSharedPtr Path = Following.GetPath();
	const TArray<FNavPathPoint>& Points = Path->GetPathPoints();
	if (Points.Num() <= 2 && Following.IsA<UCrowdFollowingComponent>())
	{
		return FollowCrowd(Around, Feet, Path->GetEndLocation());
	}
	CrowdRoute.Reset();
	Around.Ahead.Add(Following.GetCurrentTargetLocation());
	for (int32 I = static_cast<int32>(Following.GetNextPathIndex()) + 1; Points.IsValidIndex(I); ++I)
	{
		Around.Ahead.Add(Points[I].Location);
	}
	return Around.Ahead[0] - Feet;
}

bool UAntiStuckComponent::IsGettingOn(double Speed) const
{
	return Rescue.IsWatching() && Character->GetCharacterMovement()->Velocity.SizeSquared2D() > FMath::Square(0.5 * Speed);
}

void UAntiStuckComponent::FindCrowdRoute(AntiStuck::FSurroundings& Around, const FVector& From, const FVector& End)
{
	const double Time = GetWorld()->GetTimeSeconds();
	if (Time >= NextCrowdRoute && Around.MayLookNow())
	{
		NextCrowdRoute = Time + 1;
		CrowdRoute.Reset();
		std::vector<Rules::Vec> Route;
		if (Around.FindRoute(AntiStuck::ToCore(From), AntiStuck::ToCore(End), Route))
		{
			for (std::size_t I = 1; I < Route.size(); ++I) // The first is where it begins.
			{
				CrowdRoute.Add(AntiStuck::ToUnreal(Route[I]));
			}
		}
	}
}

FVector UAntiStuckComponent::FollowCrowd(AntiStuck::FSurroundings& Around, const FVector& Feet, const FVector& End)
{
	const UCharacterMovementComponent* Movement = Character->GetCharacterMovement();
	if (IsGettingOn(Movement->GetMaxSpeed()))
	{
		CrowdRoute.Reset();
		Around.Ahead.Add(End);
		return Movement->Velocity; // It gets on well, so this is where it is asked to go.
	}
	FindCrowdRoute(Around, Feet, End);
	while (CrowdRoute.Num() > 1 && (CrowdRoute[0] - Feet).SizeSquared2D() < FMath::Square(Character->GetCapsuleComponent()->GetScaledCapsuleRadius()))
	{
		CrowdRoute.RemoveAt(0);
	}
	Around.Ahead.Append(CrowdRoute);
	if (CrowdRoute.IsEmpty())
	{
		Around.Ahead.Add(End);
	}
	return Around.Ahead[0] - Feet;
}

void UAntiStuckComponent::FollowMover(AntiStuck::FSurroundings& Around, const FVector& Next)
{
	const AActor* Target = Mover.GetTarget();
	const APawn* Pawn = Cast<APawn>(Target);
	if (Target)
	{
		Around.Goal = Pawn ? Pawn->GetNavAgentLocation() : Target->GetActorLocation();
	}
	Around.Ahead.Add(Next);
	if (!Target || IsGettingOn(Character->GetCharacterMovement()->GetMaxSpeed()))
	{
		CrowdRoute.Reset();
		return;
	}
	FindCrowdRoute(Around, Next, Around.Goal.GetValue());
	Around.Ahead.Append(CrowdRoute);
}

Rules::Sample UAntiStuckComponent::Observe(AntiStuck::FSurroundings& Around)
{
	const UCharacterMovementComponent* Movement = Character->GetCharacterMovement();
	const FVector Feet = AntiStuck::FeetOf(*Character);
	Rules::Sample Now;
	Now.Time = GetWorld()->GetTimeSeconds();
	Now.Feet = AntiStuck::ToCore(Feet);
	Now.Carried = AntiStuck::ToCore(TakeCarried(Feet));
	Now.bGrounded = !Movement->IsFalling();

	const UPathFollowingComponent* Following = PathFollowing.Get();
	const FNavPathSharedPtr Path = Following ? FNavPathSharedPtr(Following->GetPath()) : FNavPathSharedPtr();
	FVector Direction = GetInput(), Wanted, Next;
	bWalksByInput = !Direction.IsZero();
	if (Mover.Ask(Wanted, Next, Now.Remaining))
	{
		FollowMover(Around, Next);
		Wanted.Z = 0;
		Direction = Wanted.GetClampedToMaxSize(Movement->GetMaxSpeed());
		Now.bHasPath = true;
		Now.PathId = 1; // It changes its mind without saying so, and is not to blame for that.
		Now.Target = AntiStuck::ToCore(Next);
	}
	else if (Path.IsValid() && Path->GetPathPoints().Num() > 0 && Following->GetStatus() == EPathFollowingStatus::Moving)
	{
		Direction = FollowPath(Around, Feet);
		Direction.Z = 0;
		if (Direction.SizeSquared() < 1)
		{
			Direction = Character->GetActorForwardVector(); // The target is right above or below.
		}
		Around.Goal = Path->GetEndLocation();
		Now.bHasPath = true;
		Now.Target = AntiStuck::ToCore(Around.Ahead[0]);
		FVector At = Feet;
		for (const FVector& Point : Around.Ahead)
		{
			Now.Remaining += (Point - At).Size();
			At = Point;
		}
		// Unreal updates a path in place, so its address alone does not tell.
		const FVector Ends[] = {Path->GetPathPoints()[0].Location, Around.Goal.GetValue()};
		Now.PathId = FCrc::MemCrc32(Ends, sizeof(Ends), static_cast<uint32>(Path->GetPathPoints().Num())) + (CrowdRoute.IsEmpty() ? 0 : 1);
		Direction = Direction.GetSafeNormal() * Movement->GetMaxSpeed();
	}
	else
	{
		Direction *= Movement->GetMaxSpeed();
	}
	Now.Desired = AntiStuck::ToCore(Direction);

	if (bWalksByInput && !Now.bHasPath)
	{
		// Nobody says where it is going, but if it walks straight towards a player that is no secret.
		double Closest = TNumericLimits<double>::Max();
		for (auto It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
		{
			const APawn* Player = It->IsValid() ? It->Get()->GetPawn() : nullptr;
			const FVector PlayerFeet = Player ? Player->GetNavAgentLocation() : FVector::ZeroVector;
			const double Distance = (PlayerFeet - Feet).SizeSquared();
			if (Player && Distance < Closest && Rules::HeadsFor(Now.Feet, Now.Desired, AntiStuck::ToCore(PlayerFeet)))
			{
				Closest = Distance;
				Around.Goal = PlayerFeet;
			}
		}
	}
	if (Around.Goal.IsSet())
	{
		Now.bHasGoal = true;
		Now.Goal = AntiStuck::ToCore(Around.Goal.GetValue());
	}
	return Now;
}

void UAntiStuckComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	if (!Character)
	{
		return;
	}
	constexpr float Leisurely = 0.1f;
	FindController();
	FindMover();
	WatchAnimation(DeltaTime);
	if (IsMovedByTheGame())
	{
		LetGo();
		SetComponentTickInterval(Leisurely);
		return;
	}

	const UCapsuleComponent* Capsule = Character->GetCapsuleComponent();
	const UCharacterMovementComponent* Movement = Character->GetCharacterMovement();
	Rules::Body Size;
	Size.Radius = Capsule->GetScaledCapsuleRadius();
	Size.Height = 2 * Capsule->GetScaledCapsuleHalfHeight();
	Size.StepHeight = OwnStepHeight >= 0 ? OwnStepHeight : Movement->MaxStepHeight;
	Size.Speed = Movement->GetMaxSpeed();
	Size.Gravity = -Movement->GetGravityZ();

	AntiStuck::FSurroundings Around(*Character, PathFollowing.IsValid() ? FNavPathSharedPtr(PathFollowing->GetPath()) : FNavPathSharedPtr(), *Shared);
	const Rules::Sample Now = Observe(Around);
	const Rules::Command Order = Rescue.Update(Now, Size, Around, Shared->Places);
	Apply(Order);
	if (!Mover.Get() && Rescue.MovedUnasked() > LongForAnimation && Shared->IsFirstOf(Character->GetClass(), TEXT("Unasked")))
	{
		UE_LOG(LogAntiStuck, Warning, TEXT("%s moves, but not by path following or input, so AntiStuck cannot know where it wants to go and does not help it. ")
			TEXT("Give the component that moves it the functions GetWantedMove and SetMovedByOthers, see the README of AntiStuck"), *Character->GetClass()->GetName());
	}
	SetComponentTickInterval(Rescue.IsRecovering() ? 0.f : Leisurely);
	Report(Order); // Last, because whoever listens may destroy the character.
}

void UAntiStuckComponent::Apply(const Rules::Command& Order)
{
	UCharacterMovementComponent* Movement = Character->GetCharacterMovement();
	SetStepHeight(static_cast<float>(Order.StepHeight));
	PassThroughCharacters(Order.bThroughCharacters);
	SetAvoidance(Order.What == Rules::Command::Kind::Follow);
	bOwnInput = Order.What != Rules::Command::Kind::Follow;
	Mover.SetMovedByOthers(bOwnInput || Rescue.IsRecovering()); // Also between two attempts.
	if (bOwnInput)
	{
		Character->ConsumeMovementInputVector();
	}
	switch (Order.What)
	{
	case Rules::Command::Kind::Follow:
		break;
	case Rules::Command::Kind::Steer:
		Steer(AntiStuck::ToUnreal(Order.Velocity));
		break;
	case Rules::Command::Kind::Hold:
		if (Movement->IsMovingOnGround() && !bWalksByInput)
		{
			// Almost nothing. StopActiveMovement would abort the path, and a zero request is ignored.
			Movement->RequestDirectMove(Character->GetActorForwardVector() * 0.1, false);
		}
		break;
	case Rules::Command::Kind::Fly:
		if (Movement->IsFalling())
		{
			// Falling characters may brake (BrakingDecelerationFalling), and would land on the obstacle.
			Movement->Velocity.X = Order.Velocity.X;
			Movement->Velocity.Y = Order.Velocity.Y;
		}
		break;
	case Rules::Command::Kind::Launch:
		Character->LaunchCharacter(AntiStuck::ToUnreal(Order.Velocity), true, true);
		break;
	case Rules::Command::Kind::Teleport:
		Character->TeleportTo(AntiStuck::ToUnreal(Order.Destination)
			+ FVector(0, 0, Character->GetCapsuleComponent()->GetScaledCapsuleHalfHeight() + 2), Character->GetActorRotation());
		Movement->Velocity = FVector::ZeroVector;
		break;
	}
	if (Order.bRepath && PathFollowing.IsValid())
	{
		// The same as when the navmesh under the path changes: it is found again from here, and the move goes on.
		const FNavPathSharedPtr Path = PathFollowing->GetPath();
		if (Path.IsValid() && Path->WillRecalculateOnInvalidation())
		{
			Path->Invalidate();
		}
	}
}

void UAntiStuckComponent::Steer(const FVector& Velocity)
{
	UCharacterMovementComponent* Movement = Character->GetCharacterMovement();
	if (bWalksByInput)
	{
		// Animation Blueprints often look at the acceleration, which only input causes at once.
		Character->AddMovementInput(Velocity.GetSafeNormal(), static_cast<float>(Velocity.Size() / Movement->GetMaxSpeed()), true);
	}
	else
	{
		Movement->RequestDirectMove(Velocity, false);
	}
}

void UAntiStuckComponent::SetAvoidance(bool bAllow)
{
	if (!Character || bAllow != bAvoidanceOff)
	{
		return;
	}
	UCharacterMovementComponent* Movement = Character->GetCharacterMovement();
	if (bAllow || Movement->bUseRVOAvoidance)
	{
		Movement->SetAvoidanceEnabled(bAllow);
		bAvoidanceOff = !bAllow;
	}
}

void UAntiStuckComponent::SetStepHeight(float Height)
{
	if (!Character || (Height <= 0 && OwnStepHeight < 0))
	{
		return;
	}
	float& Current = Character->GetCharacterMovement()->MaxStepHeight;
	if (Height > 0)
	{
		OwnStepHeight = OwnStepHeight < 0 ? Current : OwnStepHeight;
		Current = Height;
	}
	else
	{
		Current = OwnStepHeight;
		OwnStepHeight = -1;
	}
}

void UAntiStuckComponent::PassThroughCharacters(bool bPass)
{
	if (!bPass && Passing.IsEmpty())
	{
		return;
	}
	AntiStuck::FCharacters Near;
	const float Reach = bPass ? Character->GetCapsuleComponent()->GetScaledCapsuleRadius() : 1.f;
	AntiStuck::FindCharacters(*Character, AntiStuck::FeetOf(*Character), Reach, Near);
	if (bPass)
	{
		for (ACharacter* Other : Near)
		{
			if (!Other->IsPlayerControlled())
			{
				Passing.AddUnique(Other);
				IgnoreEachOther(*Character, *Other, true);
			}
		}
		return;
	}
	// Whoever still overlaps it would be pushed out at once, perhaps into a wall.
	for (int32 I = Passing.Num() - 1; I >= 0; --I)
	{
		ACharacter* Other = Passing[I].Get();
		if (Other && !Near.Contains(Other))
		{
			IgnoreEachOther(*Character, *Other, false);
		}
		if (!Other || !Near.Contains(Other))
		{
			Passing.RemoveAtSwap(I);
		}
	}
}

void UAntiStuckComponent::StopPassing()
{
	for (const TWeakObjectPtr<ACharacter>& Other : Passing)
	{
		if (Other.IsValid())
		{
			IgnoreEachOther(*Character, *Other.Get(), false);
		}
	}
	Passing.Reset();
}

void UAntiStuckComponent::Report(const Rules::Command& Order)
{
	const auto Raise = [this](bool bHappened, const TCHAR* What, const FAntiStuckEvent& Event)
	{
		if (bHappened)
		{
			Shared->NoteChange();
			UE_LOG(LogAntiStuck, Log, TEXT("%s at %s: %s, cause %s, action %s"), *Character->GetName(), *Character->GetActorLocation().ToCompactString(),
				What, UTF8_TO_TCHAR(Rules::NameOf(Rescue.GetCause())), UTF8_TO_TCHAR(Rules::NameOf(Rescue.GetAction())));
			Event.Broadcast(this, GetCause(), GetAction());
		}
	};
	Raise(Order.bBecameStuck, TEXT("stuck"), OnStuck);
	Raise(Order.bStartedAction, TEXT("acts"), OnRecoveryStarted);
	Raise(Order.bFreed, TEXT("free"), OnFreed);
	Raise(Order.bGaveUp, TEXT("gave up"), OnGaveUp);
}
