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
#include "UObject/UnrealType.h"

using namespace reuse::crowdbudget;

namespace
{
/** The function of this name, if it takes nothing and returns a bool. */
UFunction* FindQuestion(const UActorComponent& Component, const TCHAR* Name)
{
	UFunction* Function = Component.FindFunction(Name);
	if (!Function || Function->NumParms != 1)
	{
		return nullptr;
	}
	const FProperty* Only = *TFieldIterator<FProperty>(Function);
	return CastField<FBoolProperty>(Only) && Only->HasAnyPropertyFlags(CPF_OutParm) ? Function : nullptr;
}

bool Ask(UActorComponent& Component, UFunction& Question)
{
	uint8 Answer[16] = {};
	Component.ProcessEvent(&Question, Answer);
	const FBoolProperty* Result = CastField<FBoolProperty>(*TFieldIterator<FProperty>(&Question));
	return Result->GetPropertyValue(Result->ContainerPtrToValuePtr<uint8>(Answer));
}
}

UCrowdBudgetComponent::UCrowdBudgetComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
}

void UCrowdBudgetComponent::OnRegister()
{
	Super::OnRegister();
	// A character that comes along to another map (seamless travel) is registered again there.
	UCrowdBudgetSubsystem* Here = HasBegunPlay() && bManaged ? GetWorld()->GetSubsystem<UCrowdBudgetSubsystem>() : nullptr;
	if (Here && Subsystem.Get() != Here)
	{
		CombatUntil = 0; // the time starts anew there
		Start(*Here);
	}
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
	GetOwner()->OnTakeAnyDamage.RemoveDynamic(this, &UCrowdBudgetComponent::HandleDamage);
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
	Stop(); // in case it is still managed
	Meshes.Reset();
	ACharacter* Character = Cast<ACharacter>(GetOwner());
	TArray<USkeletalMeshComponent*> Found;
	GetOwner()->GetComponents(Found);
	for (USkeletalMeshComponent* Mesh : Found)
	{
		const bool bCasts = Mesh->CastShadow != 0;
		const int32 Lod = Mesh->GetForcedLOD();
		const FManagedMesh Each{Mesh, bCasts, bCasts, Lod, Lod};
		const bool bMain = Character && Mesh == Character->GetMesh();
		Meshes.Insert(Each, bMain ? 0 : Meshes.Num());
	}
	Rescuer = nullptr;
	TArray<UActorComponent*> Components;
	GetOwner()->GetComponents(Components);
	for (UActorComponent* Each : Components)
	{
		if (UFunction* Question = FindQuestion(*Each, TEXT("IsRecovering")))
		{
			Rescuer = Each;
			IsRecovering = Question;
		}
	}
	Subsystem = &NewSubsystem;
	Id = NewSubsystem.Register(this);
	bShadows = NewSubsystem.MayChangeShadows(); // known now, the first one to register loads the settings
}

void UCrowdBudgetComponent::Stop()
{
	Active = 0;
	ApplyLevels(0);
	Brain.Release();
	Controller.Release();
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
	if (Channel == ECrowdBudgetChannel::AI)
	{
		Brain.Hurry();
	}
	else if (Channel == ECrowdBudgetChannel::Movement)
	{
		Movement.Hurry();
	}
	else if (UCrowdBudgetSubsystem* Budget = Subsystem.Get())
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
	Brain.SetTarget(bThink ? AI->BrainComponent.Get() : nullptr);
	Controller.SetTarget((bTurnsWithController ? bMove : bThink) ? AI : nullptr);
	Movement.SetTarget(bMove ? Mover : nullptr);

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
	// Whoever steers it around an obstacle decides anew in every frame, and would overshoot between slow steps.
	UActorComponent* Help = Rescuer.Get();
	const bool bBeingFreed = bServer && Help && Ask(*Help, *IsRecovering);
	if (bRootMotion || bBeingFreed || (Mover && Mover->IsFalling()) || (Base && Base->Mobility == EComponentMobility::Movable))
	{
		Out.BestLevelChannels |= 1 << static_cast<uint8>(ECrowdBudgetChannel::Movement);
	}
	return Out;
}

void UCrowdBudgetComponent::ApplyLevels(float FrameSeconds)
{
	const double Time = Active != 0 ? double(GetWorld()->GetTimeSeconds()) : 0;
	const float Spread = Id.Slot * 377 % 610 / 610.f; // golden ratio: even over any number of neighbours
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
			ApplyAnimation(Now, At);
		}
		else if (Channel == ECrowdBudgetChannel::AI && bActive)
		{
			Brain.Limit(At.Interval, Spread, Time, FrameSeconds);
			if (!bTurnsWithController)
			{
				Controller.Limit(At.Interval, Spread, Time, FrameSeconds);
			}
		}
		else if (Channel == ECrowdBudgetChannel::Movement && bActive)
		{
			Movement.Limit(At.Interval, Spread, Time, FrameSeconds);
			if (bTurnsWithController)
			{
				Controller.Limit(At.Interval, Spread, Time, FrameSeconds);
			}
		}
		else if (Channel == ECrowdBudgetChannel::Network)
		{
			ApplyNetwork(At.Interval);
		}
		if (Now.Level != Old)
		{
			if (Channel == ECrowdBudgetChannel::Cosmetic)
			{
				ApplyCosmetic(Now.Level);
			}
			OnLevelChanged.Broadcast(this, Channel, Old, Now.Level); // may call Stop, which turns Active to 0
		}
	}
}

void UCrowdBudgetComponent::RunUpdate(ECrowdBudgetChannel Channel, float Seconds)
{
	OnUpdate.Broadcast(this, Channel, Seconds * GetOwner()->CustomTimeDilation);
}

// ---------------------------------------------------------------- applying levels

void UCrowdBudgetComponent::ApplyAnimation(const Decision& Now, const Level& At)
{
	USkeletalMeshComponent* Mesh = Meshes.Num() > 0 ? Meshes[0].Mesh.Get() : nullptr;
	if (!Mesh || At.Interval <= 0)
	{
		// At once, without a long step for what was skipped, which would cut off the start of a new montage.
		ReleaseAnimation();
		return;
	}
	if ((!bPoseHeld || bPoseTicks) && !Mesh->IsComponentTickEnabled())
	{
		ReleaseAnimation(); // the game has stopped this animation itself
		return;
	}
	if (!bPoseHeld)
	{
		bPoseHeld = true;
		Mesh->EnableExternalTickRateControl(true);
		Mesh->EnableExternalEvaluationRateLimiting(true);
	}
	const bool bBlend = At.IdleCost > 0;
	Mesh->EnableExternalUpdate(Now.Update);
	Mesh->SetExternalDeltaTime(static_cast<float>(Now.Seconds) * GetOwner()->CustomTimeDilation);
	Mesh->EnableExternalInterpolation(bBlend);
	Mesh->SetExternalInterpolationAlpha(Now.Blend);
	bPoseTicks = Now.Update || bBlend;
	Mesh->SetComponentTickEnabled(bPoseTicks);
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
		if (!bPoseTicks)
		{
			Mesh->SetComponentTickEnabled(true);
		}
	}
}

void UCrowdBudgetComponent::ApplyCosmetic(int32 Level)
{
	for (FManagedMesh& Each : Meshes)
	{
		USkeletalMeshComponent* Mesh = Each.Mesh.Get();
		if (!Mesh)
		{
			continue;
		}
		if (bShadows)
		{
			const bool bCasts = Mesh->CastShadow != 0;
			Each.bCastShadow = bCasts != Each.bCastShadowNow ? bCasts : Each.bCastShadow;
			Mesh->SetCastShadow(Each.bCastShadow && Level < 1);
			Each.bCastShadowNow = Mesh->CastShadow != 0;
		}
		const int32 Lod = Mesh->GetForcedLOD();
		Each.ForcedLod = Lod != Each.ForcedLodNow ? Lod : Each.ForcedLod;
		Mesh->SetForcedLOD(Level < 2 ? Each.ForcedLod : Mesh->GetNumLODs()); // 1 is the finest
		Each.ForcedLodNow = Mesh->GetForcedLOD();
	}
}

void UCrowdBudgetComponent::ApplyNetwork(float Interval)
{
	if (Interval == NetInterval)
	{
		return;
	}
	AActor* Owner = GetOwner();
	const float Found = Owner->GetNetUpdateFrequency();
	if (NetInterval <= 0 || Found != NetFrequencyNow)
	{
		NetFrequency = Found;
	}
	Owner->SetNetUpdateFrequency(Interval > 0 ? FMath::Min(NetFrequency, 1 / Interval) : NetFrequency);
	NetFrequencyNow = Owner->GetNetUpdateFrequency();
	if (Interval < NetInterval && !Owner->IsActorBeingDestroyed())
	{
		Owner->ForceNetUpdate(); // its next turn was planned at the old rate
	}
	NetInterval = Interval;
}
