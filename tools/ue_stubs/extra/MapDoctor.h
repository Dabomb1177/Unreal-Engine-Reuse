// Declarations for Plugins/MapDoctor that UEStub.h lacks. Members cannot be added to a class that is
// already declared, so classes are extended and renamed. Where the plugin gets a pointer to the class
// itself, a macro replaces the missing member by one of the same type.
#pragma once

namespace ENavigationDataResolution { enum Type : int { Low, Default, High, Invalid }; } // enum class : uint8 in the engine

struct FCollisionResponseContainer { };
struct FStubCollisionResponseParams : public FCollisionResponseParams { FStubCollisionResponseParams(ECollisionResponse = ECR_Block); FStubCollisionResponseParams(const FCollisionResponseContainer&); };
#define FCollisionResponseParams FStubCollisionResponseParams
struct FStubCollisionQueryParams : public FCollisionQueryParams { using FCollisionQueryParams::FCollisionQueryParams; bool bFindInitialOverlaps; void AddIgnoredComponent(const UPrimitiveComponent*); };
#define FCollisionQueryParams FStubCollisionQueryParams

class UBrushComponent : public UPrimitiveComponent { };
class UStubCapsuleComponent : public UCapsuleComponent { public: const FCollisionResponseContainer& GetCollisionResponseToChannels() const; float GetUnscaledCapsuleHalfHeight() const; FVector GetRelativeScale3D() const; };
#define UCapsuleComponent UStubCapsuleComponent

enum class EAutoPossessAI : uint8 { Disabled, PlacedInWorld, Spawned, PlacedInWorldOrSpawned };
class AStubCharacter : public ACharacter { public: UStubCapsuleComponent* GetCapsuleComponent() const; EAutoPossessAI AutoPossessAI; void SetCanBeDamaged(bool); static UClass* StaticClass(); };
#define ACharacter AStubCharacter

class UStubTickableWorldSubsystem : public UTickableWorldSubsystem { public: virtual bool IsTickableWhenPaused() const; };
#define UTickableWorldSubsystem UStubTickableWorldSubsystem

struct FStubGameplayStatics : public UGameplayStatics { static void OpenLevel(const UObject*, FName, bool = true, FString = FString()); static bool IsGamePaused(const UObject*); static bool SetGamePaused(const UObject*, bool); };
#define UGameplayStatics FStubGameplayStatics

struct FStubApp : public FApp { static void SetFixedDeltaTime(double); static void SetUseFixedTimeStep(bool); };
#define FApp FStubApp
struct FPlatformMisc { static void RequestExitWithStatus(bool Force, uint8 ReturnCode, const TCHAR* CallSite = nullptr); };
bool IsAsyncLoading();

struct FPackageName
{
	static FString ObjectPathToPackageName(const FString&);
	static bool DoesPackageExist(const FString& LongPackageName, FString* OutFilename = nullptr, bool InAllowTextFormats = true);
	static bool TryConvertLongPackageNameToFilename(const FString& LongPackageName, FString& OutFilename, const FString& InExtension = FString());
	static bool TryConvertFilenameToLongPackageName(const FString& Filename, FString& OutPackageName, FString* OutFailureReason = nullptr);
};

class AStaticMeshActor : public AActor { public: UStaticMeshComponent* GetStaticMeshComponent() const; static UClass* StaticClass(); };
namespace EComponentMobility { enum Type : int { Static, Stationary, Movable }; }

#define IsVisible() IsSimulatingPhysics()                                                  // virtual bool USceneComponent::IsVisible() const
#define SetMobility(Value) SetHiddenInGame((Value) == EComponentMobility::Static)          // void USceneComponent::SetMobility(EComponentMobility::Type)
#define FindFilesRecursive(Files, Directory, Pattern, bFiles, bDirectories) FindFiles(Files, Directory, bFiles, bDirectories) // void IFileManager::FindFilesRecursive(TArray<FString>&, const TCHAR*, const TCHAR*, bool, bool, bool = true)
#define STATGROUP_Tickables 0
