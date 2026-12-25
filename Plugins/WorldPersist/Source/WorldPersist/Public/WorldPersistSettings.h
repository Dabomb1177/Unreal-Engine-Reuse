#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "WorldPersistSettings.generated.h"

UENUM()
enum class EWorldPersistMigrationKind : uint8
{
	/** Field is now called New Field. */
	RenameField,
	/** Field keeps its name and becomes a number, whole number, bool or text: see New Type. */
	RetypeField,
	/** The text in Field is cut at Separator into New Fields. An array gives one element to each. */
	SplitField,
	/** Old Fields are joined into New Field, with Separator between them. Without one they become an array. */
	MergeFields,
	/** The default of Field changes in the next version. Saves that relied on the old default get Value. */
	KeepOldDefault,
	/** Field is gone. */
	DropField,
	/** Nothing to do for this version. */
	Nothing,
	/** The class at Type is now at New Name. Not tied to a version. */
	RenameClass,
	/** The placed actor Field in the map Type is now New Name. For a Stable Name, Type is empty. Not tied to a version. */
	RenameActor
};

UENUM()
enum class EWorldPersistFieldType : uint8
{
	Bool,
	Integer,
	Float,
	Double,
	Text
};

/** One change to a class that old saves need to follow. */
USTRUCT()
struct WORLDPERSIST_API FWorldPersistMigration
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = "Migration")
	EWorldPersistMigrationKind Kind = EWorldPersistMigrationKind::RenameField;

	/** Path of the class that declares the field: /Script/MyGame.Door or /Game/BP_Door.BP_Door_C. For an actor, the map: /Game/Maps/Arena. */
	UPROPERTY(EditAnywhere, Category = "Migration")
	FString Type;

	/** The version of Type that this step turns into the next one. A class starts at 1. Steps with the same number run together, in order. */
	UPROPERTY(EditAnywhere, Category = "Migration", meta = (ClampMin = "1"))
	int32 FromVersion = 1;

	/** Fields in nested structs are written with dots: Stats.Health. */
	UPROPERTY(EditAnywhere, Category = "Migration")
	FString Field;

	UPROPERTY(EditAnywhere, Category = "Migration", meta = (EditCondition = "Kind == EWorldPersistMigrationKind::MergeFields", EditConditionHides))
	TArray<FString> OldFields;

	/** The new name of the field, class or actor. */
	UPROPERTY(EditAnywhere, Category = "Migration")
	FString NewName;

	UPROPERTY(EditAnywhere, Category = "Migration", meta = (EditCondition = "Kind == EWorldPersistMigrationKind::SplitField", EditConditionHides))
	TArray<FString> NewFields;

	UPROPERTY(EditAnywhere, Category = "Migration")
	FString Separator;

	/** For Retype Field, and the type of Value. */
	UPROPERTY(EditAnywhere, Category = "Migration")
	EWorldPersistFieldType NewType = EWorldPersistFieldType::Integer;

	UPROPERTY(EditAnywhere, Category = "Migration", meta = (EditCondition = "Kind == EWorldPersistMigrationKind::KeepOldDefault", EditConditionHides))
	FString Value;
};

/** Project Settings, Game, World Persist. */
UCLASS(Config = Game, DefaultConfig, meta = (DisplayName = "World Persist"))
class WORLDPERSIST_API UWorldPersistSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	virtual FName GetCategoryName() const override;

	/** Continue from the newest save when the game or server starts, in whichever map opens. */
	UPROPERTY(Config, EditAnywhere, Category = "Loading")
	bool bLoadAtStart = true;

	/** The same for Play In Editor, which has saves of its own. Off, so that every test starts with a new world. Player profiles are always read. */
	UPROPERTY(Config, EditAnywhere, Category = "Loading")
	bool bLoadAtStartInEditor = false;

	/** Time between automatic saves. 0 turns them off. Nothing is written when nothing changed. */
	UPROPERTY(Config, EditAnywhere, Category = "Saving", meta = (ClampMin = "0", Units = "s"))
	float AutosaveSeconds = 120.f;

	/** Automatic saves take turns in this many slots, autosave-1 and up, so the newest one is never the one being replaced. */
	UPROPERTY(Config, EditAnywhere, Category = "Saving", meta = (ClampMin = "2", ClampMax = "100"))
	int32 AutosaveSlots = 3;

	/** Also save automatically when the map changes and when the game closes. */
	UPROPERTY(Config, EditAnywhere, Category = "Saving")
	bool bSaveWhenLeaving = true;

	/** Time per frame for collecting changes. Smaller spreads a save over more frames. */
	UPROPERTY(Config, EditAnywhere, Category = "Saving", meta = (ClampMin = "0.05", ClampMax = "20", Units = "ms"))
	float FrameBudgetMilliseconds = 0.5f;

	/** What changed in your classes since players made their saves. C++ can use FWorldPersistMigrations instead. */
	UPROPERTY(Config, EditAnywhere, Category = "Game Updates")
	TArray<FWorldPersistMigration> Migrations;
};
