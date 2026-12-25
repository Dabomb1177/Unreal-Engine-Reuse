// Declarations for Plugins/PlaytestBots that UEStub.h lacks. Members cannot be added to a class that is already
// declared, so classes are extended and renamed. Where the plugin gets a pointer to the class itself, a macro
// replaces the missing member by one of the same type; the real declaration stands beside it.
#pragma once

using FTickerDelegate = TStubDelegate<bool, float>;
class FTSTicker { public: struct FDelegateHandle { }; static FTSTicker& GetCoreTicker(); FDelegateHandle AddTicker(const FTickerDelegate&, float = 0.f); static void RemoveTicker(FDelegateHandle); };
struct FPlatformMemoryStats { uint64 UsedPhysical; };
struct FPlatformMemory { static FPlatformMemoryStats GetStats(); };
struct FPlatformMisc { static void RequestExitWithStatus(bool Force, uint8 ReturnCode, const TCHAR* CallSite = nullptr); };
struct FStubApp : FApp { static double GetIdleTime(); static const TCHAR* GetBuildVersion(); };
#define FApp FStubApp

class UWorldPartitionStreamingSourceComponent : public UActorComponent { public: static UClass* StaticClass(); };
class UFunction : public UStruct { public: uint8 NumParms; uint16 ParmsSize; };
class FProperty { public: template <class T> const T* ContainerPtrToValuePtr(const void*, int32 = 0) const; };
class FBoolProperty : public FProperty { public: bool GetPropertyValue(const void*) const; };
class FNumericProperty : public FProperty { public: bool IsFloatingPoint() const; int64 GetSignedIntPropertyValue(const void*) const; double GetFloatingPointPropertyValue(const void*) const; };
class FStructProperty : public FProperty { public: TObjectPtr<UScriptStruct> Struct; };
template <class T> const T* CastField(const FProperty*);
template <class T> T* FindFProperty(const UStruct*, FName);

struct FCollisionResponseContainer { bool SetResponse(ECollisionChannel, ECollisionResponse); };
struct FStubCollisionResponseParams : FCollisionResponseParams { FCollisionResponseContainer CollisionResponse; };
#define FCollisionResponseParams FStubCollisionResponseParams

class AStubAIController : public AAIController { public: uint32 bWantsPlayerState : 1; virtual void UpdateControlRotation(float DeltaTime, bool bUpdatePawn = true); };
#define AAIController AStubAIController

FName CheckSweepArguments(FCollisionQueryParams&, FCollisionResponseParams&);
#define InitSweepCollisionParams(P, R) FindFunction(CheckSweepArguments(P, R)) // virtual void UPrimitiveComponent::InitSweepCollisionParams(FCollisionQueryParams&, FCollisionResponseParams&) const
#define GetSimpleCollisionHalfHeight() GetDistanceTo(nullptr) // float AActor::GetSimpleCollisionHalfHeight() const
#define GetSimpleCollisionRadius() GetDistanceTo(nullptr)     // float AActor::GetSimpleCollisionRadius() const
#define SetCanBeDamaged(b) SetActorHiddenInGame(b)            // void AActor::SetCanBeDamaged(bool)
#define IsMoveInputIgnored() IsPlayerControlled()             // virtual bool APawn::IsMoveInputIgnored() const
#define FaceRotation(R, T) SetActorRotation(R, int(T))        // virtual void APawn::FaceRotation(FRotator, float DeltaTime = 0.f)
#define Crouch() Jump()                                       // virtual void ACharacter::Crouch(bool bClientSimulation = false)
#define UnCrouch() StopJumping()                              // virtual void ACharacter::UnCrouch(bool bClientSimulation = false)
#define GetMaxJumpHeight() GetMaxSpeed()                      // virtual float UCharacterMovementComponent::GetMaxJumpHeight() const
#define GetWalkableFloorZ() GetWalkableFloorAngle()           // float UCharacterMovementComponent::GetWalkableFloorZ() const
#define RestartPlayer(C) Logout(C)                            // virtual void AGameModeBase::RestartPlayer(AController*)
#define SetIsABot(b) SetReplicates(b)                         // void APlayerState::SetIsABot(const bool)
#define IsPartitionedWorld() HasBegunPlay()                   // bool UWorld::IsPartitionedWorld() const
#define IsPaused() HasBegunPlay()                             // bool UWorld::IsPaused() const
#define GetTimeStamp(P) FileSize(P)                           // virtual FDateTime IFileManager::GetTimeStamp(const TCHAR*); FDateTime takes an int64
#define DeleteDirectory(P, E, T) Delete(P, E, T)              // virtual bool IFileManager::DeleteDirectory(const TCHAR* Path, bool RequireExists = false, bool Tree = false)
#define InitializeStandalone() AddToRoot()                    // void UGameInstance::InitializeStandalone(const FName InPackageName = NAME_None, UPackage* InWorldPackage = nullptr)
#define Shutdown() RemoveFromRoot()                           // virtual void UGameInstance::Shutdown()
#define SetGameMode(U) InitializeActorsForPlay(U)             // bool UWorld::SetGameMode(const FURL&)
