#pragma once

#include "CoreMinimal.h"
#include "Core/PersistDelta.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "Misc/DateTime.h"
#include "UObject/Interface.h"
#include "WorldPersistTypes.generated.h"

/** Whose state an actor holds. */
UENUM(BlueprintType)
enum class EWorldPersistScope : uint8
{
	/** Part of the world: doors, crates, the game state. */
	World,
	/** A player's state in this world, such as their pawn. It waits for them while they are away, and is forgotten when their pawn dies. */
	PlayerInWorld,
	/** A player's own progress, such as unlocks on their player state. The same in every save slot, and never forgotten. */
	PlayerProfile
};

UENUM(BlueprintType)
enum class EWorldPersistTracking : uint8
{
	/** Compared in every save. Nothing to call. Good for up to about a thousand actors. */
	Automatic,
	/** Saved only after Mark Changed. Costs nothing while nothing changes, so use it for thousands of actors. */
	Explicit
};

/** What to do with a field when a player returns and both the saved and the current value count. */
UENUM(BlueprintType)
enum class EWorldPersistMergeRule : uint8
{
	/** The saved value, unless only the current one differs from the default. */
	Saved,
	/** The current value. */
	Current,
	/** Saved, plus what was gained since. For money and experience. Not counted twice when a player state was copied to a new one. */
	Add,
	/** The higher number. */
	Highest,
	/** The lower number. */
	Lowest,
	/** All elements of both arrays or sets, each once. For unlocks. */
	Union
};

/** The immediate answer to a request. After Started, On Saved, On Loaded or On Slots Changed follows; a new game just changes the map. */
UENUM(BlueprintType)
enum class EWorldPersistRequest : uint8
{
	Started,
	/** Only the server saves and loads. */
	NotServer,
	/** A load or a map change is under way. */
	Busy,
	/** Use 1 to 40 letters, digits, '-' and '_'. */
	BadSlotName,
	NoSuchSlot,
	/** The map the slot was saved in does not exist any more. */
	MapMissing
};

USTRUCT(BlueprintType)
struct WORLDPERSIST_API FWorldPersistSlot
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "World Persist")
	FString Slot;

	UPROPERTY(BlueprintReadOnly, Category = "World Persist")
	FString Title;

	/** Package name of the map that was open. */
	UPROPERTY(BlueprintReadOnly, Category = "World Persist")
	FString Map;

	/** UTC. */
	UPROPERTY(BlueprintReadOnly, Category = "World Persist")
	FDateTime SavedAt;

	UPROPERTY(BlueprintReadOnly, Category = "World Persist")
	double PlaySeconds = 0.;

	/** Saved objects, including the ones that are remembered as destroyed. */
	UPROPERTY(BlueprintReadOnly, Category = "World Persist")
	int32 Objects = 0;

	UPROPERTY(BlueprintReadOnly, Category = "World Persist")
	bool bAutosave = false;

	/** False: there are files, but nothing could be recovered from them. */
	UPROPERTY(BlueprintReadOnly, Category = "World Persist")
	bool bUsable = true;
};

USTRUCT(BlueprintType)
struct WORLDPERSIST_API FWorldPersistSaveResult
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "World Persist")
	bool bSucceeded = false;

	UPROPERTY(BlueprintReadOnly, Category = "World Persist")
	FString Slot;

	/** Why it failed. The changes are kept and are part of the next save. */
	UPROPERTY(BlueprintReadOnly, Category = "World Persist")
	FString Problem;

	UPROPERTY(BlueprintReadOnly, Category = "World Persist")
	int32 ChangesWritten = 0;

	UPROPERTY(BlueprintReadOnly, Category = "World Persist")
	int32 BytesWritten = 0;

	/** Frames over which changes were collected. */
	UPROPERTY(BlueprintReadOnly, Category = "World Persist")
	int32 Frames = 0;

	/** Time spent in the one frame whose state was saved. */
	UPROPERTY(BlueprintReadOnly, Category = "World Persist")
	float CutMilliseconds = 0.f;
};

USTRUCT(BlueprintType)
struct WORLDPERSIST_API FWorldPersistLoadResult
{
	GENERATED_BODY()

	/** False also when there was nothing to load. */
	UPROPERTY(BlueprintReadOnly, Category = "World Persist")
	bool bSucceeded = false;

	UPROPERTY(BlueprintReadOnly, Category = "World Persist")
	FString Slot;

	/** The files were damaged and the state is older than the last save. Report says by how much. */
	UPROPERTY(BlueprintReadOnly, Category = "World Persist")
	bool bLostSomething = false;

	/** What was found on disk, for people. */
	UPROPERTY(BlueprintReadOnly, Category = "World Persist")
	FString Report;

	UPROPERTY(BlueprintReadOnly, Category = "World Persist")
	int32 Objects = 0;
};

/** Named values an actor saves on its own, next to its SaveGame variables. Written and read with UWorldPersistDataLibrary, also in C++. */
USTRUCT(BlueprintType)
struct WORLDPERSIST_API FWorldPersistData
{
	GENERATED_BODY()

	reuse::worldpersist::Value Content = reuse::worldpersist::Value::MakeStruct();
};

UCLASS()
class WORLDPERSIST_API UWorldPersistDataLibrary : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	UFUNCTION(BlueprintCallable, Category = "World Persist|Data")
	static void SetNumber(UPARAM(ref) FWorldPersistData& Data, FName Name, double Value);

	UFUNCTION(BlueprintCallable, Category = "World Persist|Data")
	static void SetInteger(UPARAM(ref) FWorldPersistData& Data, FName Name, int64 Value);

	UFUNCTION(BlueprintCallable, Category = "World Persist|Data")
	static void SetBool(UPARAM(ref) FWorldPersistData& Data, FName Name, bool bValue);

	UFUNCTION(BlueprintCallable, Category = "World Persist|Data")
	static void SetString(UPARAM(ref) FWorldPersistData& Data, FName Name, const FString& Value);

	/** The actor needs a World Persist component. */
	UFUNCTION(BlueprintCallable, Category = "World Persist|Data")
	static void SetActor(UPARAM(ref) FWorldPersistData& Data, FName Name, const AActor* Value);

	/** Reading a name that is missing or holds something else gives the default. */
	UFUNCTION(BlueprintPure, Category = "World Persist|Data")
	static double GetNumber(const FWorldPersistData& Data, FName Name, double Default = 0.);

	UFUNCTION(BlueprintPure, Category = "World Persist|Data")
	static int64 GetInteger(const FWorldPersistData& Data, FName Name, int64 Default = 0);

	UFUNCTION(BlueprintPure, Category = "World Persist|Data")
	static bool GetBool(const FWorldPersistData& Data, FName Name, bool bDefault = false);

	UFUNCTION(BlueprintPure, Category = "World Persist|Data")
	static FString GetString(const FWorldPersistData& Data, FName Name, const FString& Default);

	/** Null while the actor is not loaded. Look again in After Persistent Load. */
	UFUNCTION(BlueprintPure, Category = "World Persist|Data", meta = (WorldContext = "WorldContext"))
	static AActor* GetActor(const UObject* WorldContext, const FWorldPersistData& Data, FName Name);
};

UINTERFACE(BlueprintType, Blueprintable)
class WORLDPERSIST_API UWorldPersistCustom : public UInterface
{
	GENERATED_BODY()
};

/** Optional. For actors with a World Persist component, and for the components next to it. Called on the server. */
class WORLDPERSIST_API IWorldPersistCustom
{
	GENERATED_BODY()

public:
	/** Add what should be saved. Called whenever the actor is looked at, so keep it quick and change nothing. */
	UFUNCTION(BlueprintNativeEvent, BlueprintCallable, Category = "World Persist")
	void GatherPersistentData(UPARAM(ref) FWorldPersistData& Data) const;

	/** Take back what was added. Called before Begin Play of the actor's Blueprint. Other actors may not be ready yet. */
	UFUNCTION(BlueprintNativeEvent, BlueprintCallable, Category = "World Persist")
	void ApplyPersistentData(const FWorldPersistData& Data);

	/** The actor and everything else that was loaded in this frame has its state, and references are connected. */
	UFUNCTION(BlueprintNativeEvent, BlueprintCallable, Category = "World Persist")
	void AfterPersistentLoad();
};
