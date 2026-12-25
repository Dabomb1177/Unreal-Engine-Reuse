// Declarations for Plugins/HitRewind that UEStub.h lacks. Members cannot be added to a class that is
// already declared, so those classes are extended and renamed.
#pragma once

struct FKShapeElem { }; struct FKSphereElem : FKShapeElem { FVector Center; float Radius; }; struct FKSphylElem : FKShapeElem { FVector Center; FRotator Rotation; float Radius, Length; };
struct FKBoxElem : FKShapeElem { FVector Center; FRotator Rotation; float X, Y, Z; }; struct FKConvexElem : FKShapeElem { FBox ElemBox; };
struct FKAggregateGeom { TArray<FKSphereElem> SphereElems; TArray<FKBoxElem> BoxElems; TArray<FKSphylElem> SphylElems; TArray<FKConvexElem> ConvexElems; };
class UBodySetupCore : public UObject { public: FName BoneName; }; class UBodySetup : public UBodySetupCore { public: FKAggregateGeom AggGeom; }; class USkeletalBodySetup : public UBodySetup { };
class UPhysicsAsset : public UObject { public: TArray<TObjectPtr<USkeletalBodySetup>> SkeletalBodySetups; };

class UStubSkeletalMeshComponent : public USkeletalMeshComponent { public: UPhysicsAsset* GetPhysicsAsset() const; FTransform GetBoneTransform(int32) const; uint8 bEnableUpdateRateOptimizations : 1; static UClass* StaticClass(); };
#define USkeletalMeshComponent UStubSkeletalMeshComponent
class AStubCharacter : public ACharacter { public: UStubSkeletalMeshComponent* GetMesh() const; static UClass* StaticClass(); };
#define ACharacter AStubCharacter

template <class T> struct TObjectIterator { explicit operator bool() const; void operator++(); T* operator*() const; T* operator->() const; };

class AStubAttachedActor : public AActor { public: AActor* GetAttachParentActor() const; };
struct FStubHitResult : FHitResult { FStubHitResult(); FStubHitResult(AActor*, UPrimitiveComponent*, const FVector&, const FVector&); AStubAttachedActor* GetActor() const; };
#define FHitResult FStubHitResult

// AActor::DispatchBeginPlay, called without an object from a class derived from AActor.
void DispatchBeginPlay(bool = false);
