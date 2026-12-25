#include "HitRewindTargetComponent.h"

#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Character.h"
#include "GameFramework/Pawn.h"
#include "HitRewindConvert.h"
#include "HitRewindSettings.h"
#include "HitRewindSubsystem.h"
#include "Net/UnrealNetwork.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "PhysicsEngine/SkeletalBodySetup.h"

using HitRewindConvert::ToCore;

namespace
{
constexpr int32 MostTargetShapes = int32(reuse::hitrewind::MostShapes);

FName ZoneOfBone(const FString& Bone)
{
	if (Bone.Contains(TEXT("head")))
	{
		return TEXT("Head");
	}
	for (const TCHAR* Part : {TEXT("arm"), TEXT("hand"), TEXT("elbow"), TEXT("leg"), TEXT("thigh"), TEXT("calf"), TEXT("shin"),
			 TEXT("knee"), TEXT("foot"), TEXT("toe"), TEXT("finger"), TEXT("thumb")})
	{
		if (Bone.Contains(Part))
		{
			return TEXT("Limb");
		}
	}
	return TEXT("Body");
}

/** The capsule along the longest side of a box. */
void FitCapsule(const FVector& Centre, const FRotator& Rotation, const FVector& HalfSize, FHitRewindShape& Out)
{
	FVector Axis = FVector::ForwardVector * HalfSize.X;
	double Longest = HalfSize.X;
	double Rest = (HalfSize.Y + HalfSize.Z) / 2;
	if (HalfSize.Y > Longest)
	{
		Axis = FVector::RightVector * HalfSize.Y;
		Longest = HalfSize.Y;
		Rest = (HalfSize.X + HalfSize.Z) / 2;
	}
	if (HalfSize.Z > Longest)
	{
		Axis = FVector::UpVector * HalfSize.Z;
		Longest = HalfSize.Z;
		Rest = (HalfSize.X + HalfSize.Y) / 2;
	}
	Axis = Rotation.RotateVector(Axis * (FMath::Max(Longest - Rest, 0.0) / FMath::Max(Longest, 0.01)));
	Out.Start = Centre - Axis;
	Out.End = Centre + Axis;
	Out.Radius = float(Rest);
}
}

UHitRewindTargetComponent::UHitRewindTargetComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
	SetIsReplicatedByDefault(true);
}

void UHitRewindTargetComponent::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(UHitRewindTargetComponent, Team);
	DOREPLIFETIME(UHitRewindTargetComponent, bHittable);
}

void UHitRewindTargetComponent::BeginPlay()
{
	Super::BeginPlay();
	ResolveShapes();
	if (UHitRewindSubsystem* Rewind = UHitRewindSubsystem::Get(this))
	{
		Join(*Rewind);
	}
}

void UHitRewindTargetComponent::Join(UHitRewindSubsystem& Rewind)
{
	Stop();
	Handle = {};
	if (UHitRewindSubsystem* Old = Home.Get())
	{
		Old->Targets.Remove(this);
	}
	Home = &Rewind;
	Rewind.Targets.AddUnique(this);
	Start();
}

void UHitRewindTargetComponent::EndPlay(const EEndPlayReason::Type Reason)
{
	Stop();
	if (UHitRewindSubsystem* Rewind = Home.Get())
	{
		Rewind->Targets.Remove(this);
	}
	Home = nullptr;
	Super::EndPlay(Reason);
}

void UHitRewindTargetComponent::SetHittable(bool bNewHittable)
{
	const AActor* Owner = GetOwner();
	if (Owner && Owner->HasAuthority() && bHittable != bNewHittable)
	{
		bHittable = bNewHittable;
		OnRep_Hittable();
	}
}

void UHitRewindTargetComponent::OnRep_Hittable()
{
	// Before BeginPlay there is nothing to change yet: Start looks at bHittable itself.
	if (HasBegunPlay())
	{
		Stop();
		Start();
	}
}

void UHitRewindTargetComponent::RefreshShapes()
{
	if (!HasBegunPlay())
	{
		return;
	}
	const USkeletalMeshComponent* const Before = Mesh.Get();
	const bool bWasAnimated = bAnimated;
	SetAnimatedOnServer(false);
	ResolveShapes();
	SetAnimatedOnServer(bWasAnimated);
	UHitRewindSubsystem* Rewind = Home.Get();
	if (Rewind && (Mesh.Get() != Before || !Rewind->ReshapeTarget(*this)))
	{
		// Its past was relative to something else.
		Stop();
		Start();
	}
}

void UHitRewindTargetComponent::Start()
{
	UHitRewindSubsystem* Rewind = Home.Get();
	if (Rewind && bHittable && !ActiveShapes.IsEmpty())
	{
		Rewind->AddTarget(*this);
	}
}

void UHitRewindTargetComponent::Stop()
{
	SetAnimatedOnServer(false);
	if (UHitRewindSubsystem* Rewind = Home.Get())
	{
		Rewind->History.End(Handle, Rewind->Now());
	}
}

void UHitRewindTargetComponent::ResolveShapes()
{
	const ACharacter* Character = Cast<ACharacter>(GetOwner()); // which may carry more meshes, such as arms
	Mesh = Character ? Character->GetMesh() : GetOwner()->FindComponentByClass<USkeletalMeshComponent>();
	ActiveShapes = Shapes;
	if (ActiveShapes.IsEmpty())
	{
		AddPhysicsAssetShapes();
	}
	if (ActiveShapes.IsEmpty())
	{
		Mesh = nullptr; // these follow the actor
		AddBodyShapes();
	}
	if (ActiveShapes.Num() > MostTargetShapes)
	{
		// Fingers and the like go first. The order decides ties, so both sides keep the same shapes.
		ActiveShapes.StableSort([](const FHitRewindShape& A, const FHitRewindShape& B) { return A.Radius > B.Radius; });
		ActiveShapes.SetNum(MostTargetShapes);
	}

	bool bUsesBones = false;
	BoneIndices.Reset();
	for (const FHitRewindShape& Shape : ActiveShapes)
	{
		BoneIndices.Add(Mesh && !Shape.Bone.IsNone() ? Mesh->GetBoneIndex(Shape.Bone) : INDEX_NONE);
		bUsesBones |= BoneIndices.Last() != INDEX_NONE;
		if (BoneIndices.Last() == INDEX_NONE && !Shape.Bone.IsNone())
		{
			UE_LOG(LogTemp, Warning, TEXT("HitRewind: %s has no bone %s; its shape follows the root instead."),
				*GetOwner()->GetName(), *Shape.Bone.ToString());
		}
	}
	if (!bUsesBones)
	{
		Mesh = nullptr;
	}
	Lines.resize(ActiveShapes.Num());
	ReadBones();
}

void UHitRewindTargetComponent::AddPhysicsAssetShapes()
{
	const UPhysicsAsset* Asset = Mesh ? Mesh->GetPhysicsAsset() : nullptr;
	if (!Asset)
	{
		return;
	}
	for (const USkeletalBodySetup* Body : Asset->SkeletalBodySetups)
	{
		if (!Body || Mesh->GetBoneIndex(Body->BoneName) == INDEX_NONE)
		{
			continue;
		}
		FHitRewindShape Shape;
		Shape.Bone = Body->BoneName;
		Shape.Zone = ZoneOfBone(Body->BoneName.ToString());
		Shape.DamageScale = Shape.Zone == FName(TEXT("Head")) ? HeadDamageScale
			: Shape.Zone == FName(TEXT("Limb"))              ? LimbDamageScale
															  : 1.f;
		for (const FKSphylElem& Capsule : Body->AggGeom.SphylElems)
		{
			const FVector Half = Capsule.Rotation.RotateVector(FVector(0, 0, Capsule.Length / 2));
			Shape.Start = Capsule.Center - Half;
			Shape.End = Capsule.Center + Half;
			Shape.Radius = Capsule.Radius;
			ActiveShapes.Add(Shape);
		}
		for (const FKSphereElem& Sphere : Body->AggGeom.SphereElems)
		{
			Shape.Start = Shape.End = Sphere.Center;
			Shape.Radius = Sphere.Radius;
			ActiveShapes.Add(Shape);
		}
		for (const FKBoxElem& Box : Body->AggGeom.BoxElems)
		{
			FitCapsule(Box.Center, Box.Rotation, FVector(Box.X, Box.Y, Box.Z) / 2, Shape);
			ActiveShapes.Add(Shape);
		}
		for (const FKConvexElem& Convex : Body->AggGeom.ConvexElems)
		{
			FitCapsule(Convex.ElemBox.GetCenter(), FRotator::ZeroRotator, Convex.ElemBox.GetExtent(), Shape);
			ActiveShapes.Add(Shape);
		}
	}
}

void UHitRewindTargetComponent::AddBodyShapes()
{
	const FTransform Root = GetRoot();
	const double Scale = GetScale();
	FHitRewindShape Body;
	if (const UCapsuleComponent* Capsule = GetOwner()->FindComponentByClass<UCapsuleComponent>())
	{
		// A character: the head is the top of its capsule.
		const float Radius = float(Capsule->GetScaledCapsuleRadius() / Scale);
		const float Half = float(Capsule->GetScaledCapsuleHalfHeight() / Scale);
		const float HeadRadius = FMath::Min(Radius, Half * 0.15f);
		const FVector Centre = Root.GetRotation().UnrotateVector(Capsule->GetComponentLocation() - Root.GetLocation()) / Scale;
		Body.Radius = Radius * 0.75f; // characters are slimmer than the capsule they collide with
		Body.Start = Centre + FVector(0, 0, FMath::Min(Body.Radius - Half, 0.f));
		Body.End = Centre + FVector(0, 0, FMath::Max(Half - HeadRadius * 2 - Body.Radius, 0.f));
		FHitRewindShape Head;
		Head.Zone = TEXT("Head");
		Head.DamageScale = HeadDamageScale;
		Head.Radius = HeadRadius;
		Head.Start = Head.End = Centre + FVector(0, 0, Half - HeadRadius);
		ActiveShapes.Add(Head);
	}
	else
	{
		FVector Centre;
		FVector HalfSize;
		GetOwner()->GetActorBounds(true, Centre, HalfSize);
		if (HalfSize.IsNearlyZero())
		{
			Centre = Root.GetLocation();
			HalfSize = FVector(25.0);
		}
		// The bounds are aligned with the world, so fit them there and turn the result back.
		FitCapsule(Centre, FRotator::ZeroRotator, HalfSize, Body);
		Body.Start = Root.GetRotation().UnrotateVector(Body.Start - Root.GetLocation()) / Scale;
		Body.End = Root.GetRotation().UnrotateVector(Body.End - Root.GetLocation()) / Scale;
		Body.Radius = float(Body.Radius / Scale);
	}
	ActiveShapes.Add(Body);
}

FTransform UHitRewindTargetComponent::GetRoot() const
{
	return Mesh ? Mesh->GetComponentTransform() : GetOwner()->GetActorTransform();
}

double UHitRewindTargetComponent::GetScale() const
{
	return FMath::Max(FMath::Abs(GetRoot().GetScale3D().X), 0.01);
}

void UHitRewindTargetComponent::ReadBones()
{
	const double Scale = GetScale();
	const reuse::hitrewind::Transform Root = ToCore(GetRoot());
	for (int32 I = 0; I < ActiveShapes.Num(); ++I)
	{
		const FHitRewindShape& Shape = ActiveShapes[I];
		if (BoneIndices[I] == INDEX_NONE)
		{
			Lines[I] = {ToCore(Shape.Start * Scale), ToCore(Shape.End * Scale)};
		}
		else
		{
			const FTransform Bone = Mesh->GetBoneTransform(BoneIndices[I]);
			Lines[I] = {Root.ToLocal(ToCore(Bone.TransformPosition(Shape.Start))), Root.ToLocal(ToCore(Bone.TransformPosition(Shape.End)))};
		}
	}
}

void UHitRewindTargetComponent::Record(reuse::hitrewind::PoseHistory& History, double Now, bool bWithBones)
{
	if (!bHittable || !Handle.IsSet())
	{
		return;
	}
	if (bWithBones && Mesh)
	{
		ReadBones();
	}
	const APawn* Pawn = Cast<APawn>(GetOwner());
	const float PlayerGrace = GetDefault<UHitRewindSettings>()->PlayerCoverGraceSeconds;
	const double Never = std::numeric_limits<double>::infinity();
	History.Configure(Handle, Team, CoverGraceSeconds >= 0 ? CoverGraceSeconds : Pawn && Pawn->IsPlayerControlled() ? PlayerGrace : Never);
	History.Record(Handle, Now, ToCore(GetRoot()), Lines, bTeleported);
	bTeleported = false;
}

void UHitRewindTargetComponent::SetAnimatedOnServer(bool bNewAnimated)
{
	if (!Mesh)
	{
		bAnimated = false; // the mesh may have been destroyed and replaced
	}
	if (!Mesh || bAnimated == bNewAnimated)
	{
		return;
	}
	bAnimated = bNewAnimated;
	if (bAnimated)
	{
		OriginalAnimTick = uint8(Mesh->VisibilityBasedAnimTickOption);
		bOriginalRateOptimizations = Mesh->bEnableUpdateRateOptimizations;
		Mesh->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
		// They evaluate what is not drawn only every few frames, and on a server that is everything.
		Mesh->bEnableUpdateRateOptimizations = false;
	}
	else
	{
		Mesh->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption(OriginalAnimTick);
		Mesh->bEnableUpdateRateOptimizations = bOriginalRateOptimizations;
	}
}
