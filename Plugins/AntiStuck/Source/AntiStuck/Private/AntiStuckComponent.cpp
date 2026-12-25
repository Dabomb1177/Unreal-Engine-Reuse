#include "AntiStuckComponent.h"

#include "AntiStuckSubsystem.h"
#include "AntiStuckSurroundings.h"
#include "Components/CapsuleComponent.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/Controller.h"
#include "Misc/Crc.h"
#include "NavigationData.h"
#include "Navigation/PathFollowingComponent.h"

DEFINE_LOG_CATEGORY_STATIC(LogAntiStuck, Log, All);

namespace Rules = reuse::antistuck;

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
	Helper = Rules::Unsticker(Number, Settings);

	// Path following gives its orders, this component may replace them, and then the character moves.
	Character->GetCharacterMovement()->AddTickPrerequisiteComponent(this);
	SetComponentTickInterval(0.01f * (1 + Number % 10)); // Characters that spawn together do not tick together.
}

void UAntiStuckComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	LetGo();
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
	Helper.Reset();
	LastBase = nullptr;
	SetStepHeight(0);
	PassThroughCharacters(false);
}

bool UAntiStuckComponent::IsMovedByTheGame() const
{
	const UCharacterMovementComponent* Movement = Character->GetCharacterMovement();
	return bPaused || Character->IsPlayerControlled() || Character->HasAnyRootMotion() || Movement->GetMaxSpeed() < 1
		|| !(Movement->IsMovingOnGround() || Movement->IsFalling())
		|| (PathFollowing.IsValid() && PathFollowing->GetCurrentCustomLinkOb());
}

void UAntiStuckComponent::FindPathFollowing()
{
	const AController* Controller = Character->GetController();
	UPathFollowingComponent* Current = Controller ? Controller->FindComponentByClass<UPathFollowingComponent>() : nullptr;
	if (Current == PathFollowing.Get())
	{
		return;
	}
	if (PathFollowing.IsValid())
	{
		RemoveTickPrerequisiteComponent(PathFollowing.Get());
	}
	PathFollowing = Current;
	// When it ticks in a later group, its orders are for the next frame and are there already.
	if (Current && Current->PrimaryComponentTick.TickGroup <= PrimaryComponentTick.TickGroup)
	{
		AddTickPrerequisiteComponent(Current);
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

Rules::Sample UAntiStuckComponent::Observe()
{
	const UCharacterMovementComponent* Movement = Character->GetCharacterMovement();
	const FVector Feet = AntiStuck::FeetOf(*Character);
	Rules::Sample Now;
	Now.Time = GetWorld()->GetTimeSeconds();
	Now.Feet = AntiStuck::ToCore(Feet);
	Now.Carried = AntiStuck::ToCore(TakeCarried(Feet));
	Now.bGrounded = !Movement->IsFalling();

	const UPathFollowingComponent* Following = PathFollowing.Get();
	FNavPathSharedPtr Path;
	if (Following && Following->GetStatus() == EPathFollowingStatus::Moving)
	{
		Path = Following->GetPath();
	}
	FVector Direction;
	if (Path.IsValid() && Path->GetPathPoints().Num() > 0)
	{
		const TArray<FNavPathPoint>& Points = Path->GetPathPoints();
		const FVector Target = Following->GetCurrentTargetLocation(), End = Path->GetEndLocation();
		Direction = Target - Feet;
		Direction.Z = 0;
		if (Direction.SizeSquared() < 1)
		{
			Direction = Character->GetActorForwardVector(); // The target is right above or below.
		}
		Now.bHasGoal = Now.bHasPath = true;
		Now.Goal = AntiStuck::ToCore(End);
		Now.Target = AntiStuck::ToCore(Target);
		FVector At = Feet;
		for (int32 I = static_cast<int32>(Following->GetNextPathIndex()); Points.IsValidIndex(I); ++I)
		{
			Now.Remaining += (Points[I].Location - At).Size();
			At = Points[I].Location;
		}
		// Unreal updates a path in place, so its address alone does not tell.
		const FVector Ends[] = {Points[0].Location, End};
		Now.PathId = FCrc::MemCrc32(Ends, sizeof(Ends), static_cast<uint32>(Points.Num()));
	}
	else
	{
		const FVector Pending = Movement->GetPendingInputVector();
		Direction = Pending.IsNearlyZero() ? Movement->GetLastInputVector() : Pending;
		Direction.Z = 0;
	}
	Now.Desired = AntiStuck::ToCore(Direction.GetSafeNormal() * Movement->GetMaxSpeed());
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
	FindPathFollowing();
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

	const Rules::Sample Now = Observe();
	AntiStuck::FSurroundings Around(*Character, PathFollowing.Get(), *Shared);
	const Rules::Command Order = Helper.Update(Now, Size, Around, Shared->Places);
	Apply(Order);
	SetComponentTickInterval(Helper.IsRecovering() ? 0.f : Leisurely);
	Report(Order); // Last, because whoever listens may destroy the character.
}

void UAntiStuckComponent::Apply(const Rules::Command& Order)
{
	UCharacterMovementComponent* Movement = Character->GetCharacterMovement();
	SetStepHeight(static_cast<float>(Order.StepHeight));
	PassThroughCharacters(Order.bThroughCharacters);
	if (Order.What != Rules::Command::Kind::Follow)
	{
		Character->ConsumeMovementInputVector();
	}
	switch (Order.What)
	{
	case Rules::Command::Kind::Follow:
		break;
	case Rules::Command::Kind::Steer:
		Movement->RequestDirectMove(AntiStuck::ToUnreal(Order.Velocity), false);
		break;
	case Rules::Command::Kind::Hold:
		if (Movement->IsMovingOnGround())
		{
			// Almost nothing. StopActiveMovement would abort the path, and a zero request is ignored.
			Movement->RequestDirectMove(Character->GetActorForwardVector() * 0.1, false);
		}
		break;
	case Rules::Command::Kind::Launch:
		Character->LaunchCharacter(AntiStuck::ToUnreal(Order.Velocity), true, true);
		break;
	case Rules::Command::Kind::Teleport:
		Character->TeleportTo(AntiStuck::ToUnreal(Order.Destination)
			+ FVector(0, 0, Character->GetCapsuleComponent()->GetScaledCapsuleHalfHeight() + 2), Character->GetActorRotation());
		break;
	}
	if (Order.bRepath && PathFollowing.IsValid())
	{
		const FNavPathSharedPtr Path = PathFollowing->GetPath();
		if (ANavigationData* Nav = Path.IsValid() ? Path->GetNavigationDataUsed() : nullptr)
		{
			Nav->RequestRePath(Path, ENavPathUpdateType::NavigationChanged);
		}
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
	const auto Ignore = [this](ACharacter& Other, bool bIgnore)
	{
		Character->GetCapsuleComponent()->IgnoreActorWhenMoving(&Other, bIgnore);
		Other.GetCapsuleComponent()->IgnoreActorWhenMoving(Character, bIgnore);
	};
	if (bPass)
	{
		AntiStuck::FCharacters Near;
		AntiStuck::FindCharacters(*Character, AntiStuck::FeetOf(*Character), Character->GetCapsuleComponent()->GetScaledCapsuleRadius(), Near);
		for (ACharacter* Other : Near)
		{
			if (!Other->IsPlayerControlled() && !Passing.Contains(Other))
			{
				Passing.Add(Other);
				Ignore(*Other, true);
			}
		}
		return;
	}
	for (const TWeakObjectPtr<ACharacter>& Other : Passing)
	{
		if (ACharacter* Still = Other.Get())
		{
			Ignore(*Still, false);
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
				What, UTF8_TO_TCHAR(Rules::NameOf(Helper.GetCause())), UTF8_TO_TCHAR(Rules::NameOf(Helper.GetAction())));
			Event.Broadcast(this, GetCause(), GetAction());
		}
	};
	Raise(Order.bBecameStuck, TEXT("stuck"), OnStuck);
	Raise(Order.bStartedAction, TEXT("acts"), OnRecoveryStarted);
	Raise(Order.bFreed, TEXT("free"), OnFreed);
	Raise(Order.bGaveUp, TEXT("gave up"), OnGaveUp);
}
