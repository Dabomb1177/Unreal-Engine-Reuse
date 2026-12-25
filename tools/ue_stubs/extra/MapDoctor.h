// Classes and functions Plugins/MapDoctor uses that the shared stand-ins lack.
#pragma once

namespace EComponentMobility { enum Type : int { Static, Stationary, Movable }; }
class UBrushComponent : public UPrimitiveComponent { public: static UClass* StaticClass(); };
class AStaticMeshActor : public AActor { public: UStaticMeshComponent* GetStaticMeshComponent() const; static UClass* StaticClass(); };
enum class EAutoPossessAI : uint8 { Disabled, PlacedInWorld, Spawned, PlacedInWorldOrSpawned };

class UWorldPartition : public UObject { public: bool IsStreamingEnabled() const; };

using FTickerDelegate = TStubDelegate<bool, float>;
struct FTSTicker
{
	struct FDelegateHandle { void Reset(); bool IsValid() const; };
	static FTSTicker& GetCoreTicker();
	FDelegateHandle AddTicker(const FTickerDelegate& InDelegate, float InDelay = 0.f);
	static void RemoveTicker(FDelegateHandle Handle);
};

struct FPlatformMisc { static void RequestExitWithStatus(bool Force, uint8 ReturnCode, const TCHAR* CallSite = nullptr); };
bool IsAsyncLoading();

struct FPackageName
{
	static FString ObjectPathToPackageName(const FString& InObjectPath);
	static bool DoesPackageExist(const FString& LongPackageName, FString* OutFilename = nullptr, bool InAllowTextFormats = true);
	static bool TryConvertLongPackageNameToFilename(const FString& InLongPackageName, FString& OutFilename, const FString& InExtension = FString());
	static bool TryConvertFilenameToLongPackageName(const FString& InFilename, FString& OutPackageName, FString* OutFailureReason = nullptr);
};

#define STATGROUP_Tickables 0
#define UE_BUILD_SHIPPING 0
