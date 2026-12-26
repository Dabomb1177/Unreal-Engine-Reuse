// Declarations for Plugins/CrowdBudget that UEStub.h lacks. Members cannot be added to a class that is
// already declared, so classes are extended and renamed. Where the plugin gets a pointer to the class
// itself, a macro replaces the missing member by one of the same type.
#pragma once

#define PLATFORM_ANDROID 0
#define PLATFORM_IOS 0
#define PLATFORM_DESKTOP 1

namespace EComponentMobility { enum Type : int { Static, Stationary, Movable }; }
class UStubPrimitiveComponent : public UPrimitiveComponent { public: TEnumAsByte<EComponentMobility::Type> Mobility; };
class UStubAnimInstance : public UAnimInstance { public: bool IsAnyMontagePlaying() const; };
class UStubSkeletalMeshComponent : public USkeletalMeshComponent { public: UStubAnimInstance* GetAnimInstance() const; uint8 CastShadow : 1; void SetCastShadow(bool); bool WasRecentlyRendered(float = 0.2f) const; bool IsAnySimulatingPhysics() const; int32 GetForcedLOD() const; int32 GetNumLODs() const; bool IsComponentTickEnabled() const; bool IsUsingExternalTickRateControl() const; void EnableExternalTickRateControl(bool); void EnableExternalInterpolation(bool); void EnableExternalUpdate(bool); void EnableExternalEvaluationRateLimiting(bool); void SetExternalDeltaTime(float); void SetExternalInterpolationAlpha(float); static UClass* StaticClass(); };
class AStubCharacter : public ACharacter { public: UStubSkeletalMeshComponent* GetMesh() const; bool HasAnyRootMotion() const; UStubPrimitiveComponent* GetMovementBase() const; static UClass* StaticClass(); };
#define UPrimitiveComponent UStubPrimitiveComponent
#define UAnimInstance UStubAnimInstance
#define USkeletalMeshComponent UStubSkeletalMeshComponent
#define ACharacter AStubCharacter

class APlayerCameraManager : public AActor { public: float GetFOVAngle() const; };
class UFloatingPawnMovement : public UPawnMovementComponent { public: float MaxSpeed, Acceleration, Deceleration, TurningBoost; };
class ADefaultPawn : public APawn { public: static UClass* StaticClass(); };
class AWorldSettings : public AInfo { public: virtual void NotifyBeginPlay(); static UClass* StaticClass(); };
struct FWorldDelegates { static TStubMulticast<UWorld*, ELevelTick, float> OnWorldPreActorTick, OnWorldPostActorTick; };

#define IsPaused() HasBegunPlay()                                                                // bool UWorld::IsPaused() const
#define GetNetUpdateFrequency() GetGameTimeSinceCreation()                                       // float AActor::GetNetUpdateFrequency() const
#define bUseControllerRotationYaw bAlwaysRelevant                                                // uint32 APawn::bUseControllerRotationYaw : 1
#define IsTickFunctionRegistered() IsTickFunctionEnabled()                                       // bool FTickFunction::IsTickFunctionRegistered() const
#define SetComponentTickIntervalAndCooldown(Seconds) SetComponentTickInterval(Seconds)           // void UActorComponent::SetComponentTickIntervalAndCooldown(float)

// Reflection, to call a function of a component by its name.
enum EPropertyFlags : uint64 { CPF_Parm = 0x80, CPF_OutParm = 0x100, CPF_ReturnParm = 0x400 };
class FProperty { public: bool HasAnyPropertyFlags(uint64 FlagsToCheck) const; template <class T> const T* ContainerPtrToValuePtr(const void*, int32 = 0) const; };
class FBoolProperty : public FProperty { public: bool GetPropertyValue(const void*) const; };
class UFunction : public UStruct { public: uint8 NumParms; uint16 ParmsSize; };
template <class T> const T* CastField(const FProperty*);
template <class T> class TFieldIterator { public: explicit TFieldIterator(const UStruct*); explicit operator bool() const; TFieldIterator& operator++(); T* operator*() const; T* operator->() const; };
