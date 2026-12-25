#pragma once

#include "Components/ActorComponent.h"
#include "Core/PoseHistory.h"
#include "CoreMinimal.h"
#include "HitRewindTypes.h"
#include "HitRewindTargetComponent.generated.h"

class UHitRewindSubsystem;
class USkeletalMeshComponent;

/**
 * Makes its actor something shots can hit. Add it to zombies, players or anything else that moves; no
 * setup is needed. Walls and other things that stand still do not need it.
 */
UCLASS(ClassGroup = (Reuse), meta = (BlueprintSpawnableComponent))
class HITREWIND_API UHitRewindTargetComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UHitRewindTargetComponent();

	/** What can be hit, up to 32 shapes. Empty = from the bodies of the skeletal mesh's physics asset, or
	 *  without one a capsule around the actor. Must be the same on the server and on clients. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "HitRewind")
	TArray<FHitRewindShape> Shapes;

	/** For automatic shapes. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "HitRewind", meta = (ClampMin = "0"))
	float HeadDamageScale = 2.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "HitRewind", meta = (ClampMin = "0"))
	float LimbDamageScale = 0.75f;

	/** Shots of a shooter component with the same team pass through. 0 = no team. Set it on the server. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Replicated, Category = "HitRewind")
	uint8 Team = 0;

	/** Hits are refused once the target has been behind cover for this long. Negative = automatic: the
	 *  project setting for players, never for anything else. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HitRewind")
	float CoverGraceSeconds = -1.f;

	/** Let the server animate this target near players and where they look, so that arms and heads are where
	 *  clients see them. Off saves server time: shapes then keep the last pose the server had. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HitRewind")
	bool bAnimateOnServer = true;

	/** Server only. False when it dies or goes back to a pool, true when it returns. Destroying the actor
	 *  is enough otherwise. Shots fired before that moment still stop at it, without damage. */
	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "HitRewind")
	void SetHittable(bool bNewHittable);

	UFUNCTION(BlueprintPure, Category = "HitRewind")
	bool IsHittable() const { return bHittable; }

	/** Server only. Call right after moving it somewhere else. Jumps of more than about a metre plus 50 m/s
	 *  are recognised without this. */
	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "HitRewind")
	void MarkTeleported() { bTeleported = true; }

	/** Call on every machine after changing the mesh or Shapes. Shots that are under way still count. */
	UFUNCTION(BlueprintCallable, Category = "HitRewind")
	void RefreshShapes();

	/** The shapes in use, automatic or not. */
	UFUNCTION(BlueprintPure, Category = "HitRewind")
	const TArray<FHitRewindShape>& GetActiveShapes() const { return ActiveShapes; }

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
	friend class UHitRewindSubsystem;

	/** Also called for a component that has travelled to another world with its actor. */
	void Join(UHitRewindSubsystem& Rewind);
	void Start();
	void Stop();
	void ResolveShapes();
	void AddPhysicsAssetShapes();
	void AddBodyShapes();
	/** The transform the shapes and the history are relative to. */
	FTransform GetRoot() const;
	/** Shapes assume that it is the same in all directions. */
	double GetScale() const;
	void ReadBones();
	void Record(reuse::hitrewind::PoseHistory& History, double Now, bool bWithBones);
	void SetAnimatedOnServer(bool bAnimated);

	UPROPERTY(ReplicatedUsing = OnRep_Hittable)
	bool bHittable = true;

	UFUNCTION()
	void OnRep_Hittable();

	UPROPERTY(Transient)
	TArray<FHitRewindShape> ActiveShapes;

	UPROPERTY(Transient)
	TObjectPtr<USkeletalMeshComponent> Mesh;

	/** Where this component is registered. Handle means nothing anywhere else. */
	TWeakObjectPtr<UHitRewindSubsystem> Home;

	TArray<int32> BoneIndices;
	std::vector<reuse::hitrewind::Segment> Lines;
	reuse::hitrewind::TargetHandle Handle;
	double NextBones = 0;
	uint8 OriginalAnimTick = 0;
	bool bOriginalRateOptimizations = false;
	bool bAnimated = false;
	bool bTeleported = false;
};
