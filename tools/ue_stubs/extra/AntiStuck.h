// Declarations for Plugins/AntiStuck that UEStub.h lacks. Members cannot be added to a class that is
// already declared, so classes are extended and renamed. Where the plugin gets a pointer to the class
// itself, a macro replaces the missing member by one of the same type.
#pragma once

using UPTRINT = std::uintptr_t;

struct FCollisionResponseContainer { bool SetResponse(ECollisionChannel, ECollisionResponse); };
struct FStubCollisionResponseParams : public FCollisionResponseParams { FCollisionResponseContainer CollisionResponse; FStubCollisionResponseParams(ECollisionResponse = ECR_Block); };
#define FCollisionResponseParams FStubCollisionResponseParams

class UStubCapsuleComponent : public UCapsuleComponent { public: const FCollisionResponseContainer& GetCollisionResponseToChannels() const; void IgnoreActorWhenMoving(AActor*, bool); };
class UStubCharacterMovementComponent : public UCharacterMovementComponent { public: float GetWalkableFloorZ() const; virtual float GetGravityZ() const; FVector GetPendingInputVector() const; bool bRunPhysicsWithNoController; void AddTickPrerequisiteComponent(UActorComponent*); static UClass* StaticClass(); };
class AStubCharacter : public ACharacter { public: UStubCapsuleComponent* GetCapsuleComponent() const; UStubCharacterMovementComponent* GetCharacterMovement() const; UPrimitiveComponent* GetMovementBase() const; bool HasAnyRootMotion() const; static UClass* StaticClass(); };
#define UCapsuleComponent UStubCapsuleComponent
#define UCharacterMovementComponent UStubCharacterMovementComponent
#define ACharacter AStubCharacter

class UStubActorComponent : public UActorComponent { public: void AddTickPrerequisiteComponent(UActorComponent*); void RemoveTickPrerequisiteComponent(UActorComponent*); bool IsComponentTickEnabled() const; };
#define UActorComponent UStubActorComponent

namespace ENavPathUpdateType { enum Type : int { GoalMoved, NavigationChanged, MetaPathUpdate, Custom }; }
AActor* StubRequestRePath(FNavPathSharedPtr, ENavPathUpdateType::Type);
ANavigationData* StubNavigationDataUsed();
FSharedConstNavQueryFilter StubFilter();
#define RequestRePath(Path, Reason) SetOwner(StubRequestRePath(Path, Reason))                    // void ANavigationData::RequestRePath(FNavPathSharedPtr, ENavPathUpdateType::Type)
#define GetNavigationDataUsed() IsValid() ? StubNavigationDataUsed() : nullptr                   // ANavigationData* FNavigationPath::GetNavigationDataUsed() const
#define GetFilter() IsValid() ? StubFilter() : FSharedConstNavQueryFilter()                      // FSharedConstNavQueryFilter FNavigationPath::GetFilter() const
#define GetCurrentCustomLinkOb() GetOwner()                                                      // UObject* UPathFollowingComponent::GetCurrentCustomLinkOb() const
