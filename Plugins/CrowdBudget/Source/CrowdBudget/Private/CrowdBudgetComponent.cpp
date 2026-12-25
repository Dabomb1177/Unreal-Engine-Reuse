#include "CrowdBudgetComponent.h"

#include "AIController.h"
#include "Animation/AnimInstance.h"
#include "BrainComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "CrowdBudgetSubsystem.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Character.h"
#include "GameFramework/Controller.h"
#include "GameFramework/DamageType.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PawnMovementComponent.h"
#include "Navigation/PathFollowingComponent.h"

using namespace reuse::crowdbudget;

UCrowdBudgetComponent::UCrowdBudgetComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
}

void UCrowdBudgetComponent::BeginPlay()
{
	Super::BeginPlay();
	GetOwner()->OnTakeAnyDamage.AddUniqueDynamic(this, &UCrowdBudgetComponent::HandleDamage);
	if (bManaged)
	{
		bManaged = false;
		SetManaged(true);
	}
}

void UCrowdBudgetComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	Stop();
	Super::EndPlay(EndPlayReason);
}

void UCrowdBudgetComponent::SetManaged(bool bNewManaged)
{
	const bool bChanged = bManaged != bNewManaged;
	bManaged = bNewManaged;
	if (bChanged && !bManaged)
	{
		Stop();
	}
	else if (bChanged && HasBegunPlay())
	{
		if (UCrowdBudgetSubsystem* Budget = GetWorld()->GetSubsystem<UCrowdBudgetSubsystem>())
		{
			Start(*Budget);
		}
	}
}

void UCrowdBudgetComponent::Start(UCrowdBudgetSubsystem& NewSubsystem)
{
	Meshes.Reset();
	ACharacter* Character = Cast<ACharacter>(GetOwner());
	TArray<USkeletalMeshComponent*> Found;
	GetOwner()->GetComponents(Found);
	for (USkeletalMeshComponent* Mesh : Found)
	{
		const FManagedMesh Each{Mesh, Mesh->CastShadow != 0, Mesh->GetForcedLOD()};
		const bool bMain = Character && Mesh == Character->GetMesh();
		Meshes.Insert(Each, bMain ? 0 : Meshes.Num());
	}
	bShadows = NewSubsystem.MayChangeShadows();
	Subsystem = &NewSubsystem;
	Id = NewSubsystem.Register(this);
}

void UCrowdBudgetComponent::Stop()
{
	Active = 0;
	ApplyLevels(0);
	Brain.Release();
	Controller.Release();
	PathFollowing.Release();
	Movement.Release();
	if (UCrowdBudgetSubsystem* Budget = Subsystem.Get())
	{
		Budget->Unregister(Id);
	}
	Subsystem.Reset();
	Id = {};
}

// ---------------------------------------------------------------- what the game tells

void UCrowdBudgetComponent::HandleDamage(AActor*, float, const UDamageType*, AController*, AActor*)
{
	NotifyCombat();
}

void UCrowdBudgetComponent::NotifyCombat(float Seconds)
{
	if (const UWorld* World = GetWorld())
	{
		CombatUntil = FMath::Max(CombatUntil, World->GetTimeSeconds() + FMath::Clamp(Seconds, 0.f, 3600.f));
	}
}

bool UCrowdBudgetComponent::SetChannelOverride(ECrowdBudgetChannel Channel, int32 Level)
{
	UCrowdBudgetSubsystem* Budget = Subsystem.Get();
	return Budget && Level >= 0 && Budget->Manager.SetOverride(Id, static_cast<int32>(Channel), Level);
}

void UCrowdBudgetComponent::ClearChannelOverride(ECrowdBudgetChannel Channel)
{
	if (UCrowdBudgetSubsystem* Budget = Subsystem.Get())
	{
		Budget->Manager.SetOverride(Id, static_cast<int32>(Channel), -1);
	}
}

void UCrowdBudgetComponent::RequestUpdate(ECrowdBudgetChannel Channel)
{
	if (UCrowdBudgetSubsystem* Budget = Subsystem.Get())
	{
		Budget->Manager.RequestUpdate(Id, static_cast<int32>(Channel));
	}
}

int32 UCrowdBudgetComponent::GetChannelLevel(ECrowdBudgetChannel Channel) const
{
	const int32 Index = static_cast<int32>(Channel);
	return Index < CrowdBudgetChannels ? Levels[Index] : 0;
}

// ---------------------------------------------------------------- every frame

CharacterInput UCrowdBudgetComponent::Describe()
{
	AActor* Owner = GetOwner();
	APawn* Pawn = Cast<APawn>(Owner);
	const ACharacter* Character = Cast<ACharacter>(Owner);
	USkeletalMeshComponent* Mesh = Meshes.Num() > 0 ? Meshes[0].Mesh.Get() : nullptr;
	const UAnimInstance* Anim = Mesh ? Mesh->GetAnimInstance() : nullptr;
	UPawnMovementComponent* Mover = Pawn ? Pawn->GetMovementComponent() : nullptr;

	const bool bServer = Owner->HasAuthority();
	const bool bPlayer = Pawn && Pawn->IsPlayerControlled();
	const bool bDraws = !IsNetMode(NM_DedicatedServer) && !(bPlayer && Pawn->IsLocallyControlled());
	const bool bPhysics = Mesh && Mesh->IsAnySimulatingPhysics();
	const bool bMontage = Anim && Anim->IsAnyMontagePlaying();
	const bool bRootMotion = Character && Character->HasAnyRootMotion();
	AAIController* AI = Pawn && bServer && !bPlayer ? Cast<AAIController>(Pawn->GetController()) : nullptr;

	uint8 Now = 0;
	const auto Manage = [this, &Now](ECrowdBudgetChannel Channel, bool bPossible)
	{
		if (bPossible && Subsystem->IsEnabled(Channel) && !ExcludedChannels.Contains(Channel))
		{
			Now |= 1 << static_cast<uint8>(Channel);
		}
	};
	Manage(ECrowdBudgetChannel::Animation, bDraws && Mesh && !bPhysics && (bPoseHeld || !Mesh->IsUsingExternalTickRateControl()));
	Manage(ECrowdBudgetChannel::AI, AI != nullptr);
	Manage(ECrowdBudgetChannel::Movement, bServer && !bPlayer && Mover && !bPhysics);
	Manage(ECrowdBudgetChannel::Network, bServer && !bPlayer && Owner->GetIsReplicated() && !IsNetMode(NM_Standalone));
	Manage(ECrowdBudgetChannel::Cosmetic, bDraws && Meshes.Num() > 0);
	Manage(ECrowdBudgetChannel::Custom1, true);
	Manage(ECrowdBudgetChannel::Custom2, true);
	Manage(ECrowdBudgetChannel::Custom3, true);
	Active = Now;

	const bool bThink = IsActiveIn(ECrowdBudgetChannel::AI);
	const bool bMove = IsActiveIn(ECrowdBudgetChannel::Movement);
	// The tick of the controller turns such a pawn directly, so it belongs to the movement.
	bTurnsWithController = AI && Pawn->bUseControllerRotationYaw;
	Brain.Hold(bThink ? AI->BrainComponent.Get() : nullptr);
	Controller.Hold((bTurnsWithController ? bMove : bThink) ? AI : nullptr);
	PathFollowing.Hold(bMove && AI ? AI->GetPathFollowingComponent() : nullptr);
	Movement.Hold(bMove ? Mover : nullptr);

	CharacterInput Out;
	const FVector Position = Owner->GetActorLocation();
	const FVector Velocity = Owner->GetVelocity();
	Out.Position = {Position.X, Position.Y, Position.Z};
	Out.Velocity = {Velocity.X, Velocity.Y, Velocity.Z};
	Out.Radius = Character ? Character->GetCapsuleComponent()->GetScaledCapsuleHalfHeight() : Out.Radius;
	Out.Importance = Importance;
	Out.CostWeight = CostWeight;
	Out.Critical = bGameplayCritical;
	Out.InCombat = bMontage || GetWorld()->GetTimeSeconds() < CombatUntil;
	Out.Channels = Active;
	if (bDraws && Meshes.Num() > 0)
	{
		Out.OnLocalScreen = Rendered::No;
		for (const FManagedMesh& Each : Meshes)
		{
			if (Each.Mesh.IsValid() && Each.Mesh->WasRecentlyRendered(0.1f))
			{
				Out.OnLocalScreen = Rendered::Yes;
			}
		}
	}

	// Attacks often hit when their montage says so, and root motion moves the character by its animation.
	if (bRootMotion || (bServer && bMontage))
	{
		Out.BestLevelChannels |= 1 << static_cast<uint8>(ECrowdBudgetChannel::Animation);
	}
	const UPrimitiveComponent* Base = Character ? Character->GetMovementBase() : nullptr;
	if (bRootMotion || (Mover && Mover->IsFalling()) || (Base && Base->Mobility == EComponentMobility::Movable))
	{
		Out.BestLevelChannels |= 1 << static_cast<uint8>(ECrowdBudgetChannel::Movement);
	}
	return Out;
}

void UCrowdBudgetComponent::ApplyLevels(float FrameSeconds)
{
	for (int32 Index = 0; Index < CrowdBudgetChannels; ++Index)
	{
		const ECrowdBudgetChannel Channel = static_cast<ECrowdBudgetChannel>(Index);
		const bool bActive = IsActiveIn(Channel);
		const Decision Now = bActive ? Subsystem->Manager.Decide(Id, Index) : Decision{};
		const Level At = bActive ? Subsystem->Manager.GetConfig().Channels[Index].Levels[Now.Level] : Level{};
		const int32 Old = Levels[Index];
		Levels[Index] = static_cast<uint8>(Now.Level);
		if (Channel == ECrowdBudgetChannel::Animation)
		{
			if (bActive)
			{
				ApplyAnimation(Now, At.IdleCost > 0, FrameSeconds);
			}
			else
			{
				ReleaseAnimation();
			}
		}
		if (Now.Level == Old)
		{
			continue;
		}
		if (Channel == ECrowdBudgetChannel::Cosmetic)
		{
			ApplyCosmetic(Now.Level);
		}
		else if (Channel == ECrowdBudgetChannel::Network)
		{
			ApplyNetwork(Old, Now.Level, At.Interval);
		}
		OnLevelChanged.Broadcast(this, Channel, Old, Now.Level);
		if (!Subsystem.IsValid())
		{
			return; // whoever received the event has released the character
		}
	}
}

void UCrowdBudgetComponent::RunUpdate(ECrowdBudgetChannel Channel, float Seconds, float FrameSeconds)
{
	if (Channel == ECrowdBudgetChannel::AI)
	{
		Brain.Run(Seconds, FrameSeconds);
		if (!bTurnsWithController)
		{
			Controller.Run(Seconds, FrameSeconds);
		}
	}
	else if (Channel == ECrowdBudgetChannel::Movement)
	{
		// The AI may have started a montage a moment ago. Movement by root motion needs the real pose.
		const ACharacter* Character = Cast<ACharacter>(GetOwner());
		if (Character && Character->HasAnyRootMotion())
		{
			ReleaseAnimation();
		}
		if (bTurnsWithController)
		{
			Controller.Run(Seconds, FrameSeconds);
		}
		PathFollowing.Run(Seconds, FrameSeconds);
		Movement.Run(Seconds, FrameSeconds);
	}
	else
	{
		OnUpdate.Broadcast(this, Channel, Seconds * GetOwner()->CustomTimeDilation);
	}
}

// ---------------------------------------------------------------- applying levels

void UCrowdBudgetComponent::ApplyAnimation(const Decision& Now, bool bBlend, float FrameSeconds)
{
	USkeletalMeshComponent* Mesh = Meshes[0].Mesh.Get();
	// Coming back to level 0 takes one long step for what was skipped, then the engine takes over again.
	if (!Mesh || (Now.Level == 0 && (!bPoseHeld || Now.Seconds < 1.5 * FrameSeconds)))
	{
		ReleaseAnimation();
		return;
	}
	if (!bPoseHeld)
	{
		if (!Mesh->IsComponentTickEnabled())
		{
			return; // the game has stopped this animation itself
		}
		bPoseHeld = true;
		PoseOption = Mesh->VisibilityBasedAnimTickOption;
		if (PoseOption == EVisibilityBasedAnimTickOption::AlwaysTickPose)
		{
			Mesh->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::OnlyTickMontagesWhenNotRendered;
		}
		Mesh->EnableExternalTickRateControl(true);
		Mesh->EnableExternalEvaluationRateLimiting(true);
	}
	Mesh->EnableExternalUpdate(Now.Update);
	Mesh->SetExternalDeltaTime(static_cast<float>(Now.Seconds) * GetOwner()->CustomTimeDilation);
	Mesh->EnableExternalInterpolation(bBlend);
	Mesh->SetExternalInterpolationAlpha(Now.Blend);
	Mesh->SetComponentTickEnabled(Now.Update || bBlend);
}

void UCrowdBudgetComponent::ReleaseAnimation()
{
	USkeletalMeshComponent* Mesh = bPoseHeld ? Meshes[0].Mesh.Get() : nullptr;
	bPoseHeld = false;
	if (Mesh)
	{
		Mesh->EnableExternalTickRateControl(false);
		Mesh->EnableExternalEvaluationRateLimiting(false);
		Mesh->EnableExternalUpdate(false);
		Mesh->EnableExternalInterpolation(false);
		Mesh->VisibilityBasedAnimTickOption = PoseOption;
		Mesh->SetComponentTickEnabled(true);
	}
}

void UCrowdBudgetComponent::ApplyCosmetic(int32 Level)
{
	for (const FManagedMesh& Each : Meshes)
	{
		if (USkeletalMeshComponent* Mesh = Each.Mesh.Get())
		{
			if (bShadows)
			{
				Mesh->SetCastShadow(Each.bCastShadow && Level < 1);
			}
			Mesh->SetForcedLOD(Level < 2 ? Each.ForcedLod : Mesh->GetNumLODs()); // 1 is the finest
		}
	}
}

void UCrowdBudgetComponent::ApplyNetwork(int32 OldLevel, int32 Level, float Interval)
{
	AActor* Owner = GetOwner();
	if (NetFrequency <= 0)
	{
		NetFrequency = Owner->GetNetUpdateFrequency();
	}
	Owner->SetNetUpdateFrequency(Level == 0 ? NetFrequency : FMath::Min(NetFrequency, 1 / FMath::Max(Interval, 0.001f)));
	if (Level == 0)
	{
		NetFrequency = 0;
	}
	if (Level < OldLevel && !Owner->IsActorBeingDestroyed())
	{
		Owner->ForceNetUpdate(); // its next turn was planned at the old rate
	}
}
