#pragma once

#include "CoreMinimal.h"
#include "Core/PersistSchema.h"
#include "WorldPersistSettings.h"
#include "WorldPersistTypes.h"

/**
 * Tells old saves what changed in your classes. The same as Migrations in the project settings, for C++.
 * Call these before the first map starts, for instance in your module's StartupModule:
 *
 *   FWorldPersistMigrations::RenameField(TEXT("/Script/MyGame.Door"), 1, TEXT("bIsOpen"), TEXT("bOpen"));
 *
 * Type is the path of the class that declares the field. FromVersion is the version of that class which the step
 * turns into the next one. It starts at 1. Steps with the same number run together, in the order they were added.
 * Fields in nested structs are written with dots: Stats.Health.
 *
 * A save holds only what differed from the default. A step finds nothing to do when the field is not there.
 */
class WORLDPERSIST_API FWorldPersistMigrations
{
public:
	/** Also moves a field into or out of a nested struct. */
	static void RenameField(const FString& Type, int32 FromVersion, const FString& Field, const FString& NewName);
	/** Not needed between numbers that hold the saved value. */
	static void RetypeField(const FString& Type, int32 FromVersion, const FString& Field, EWorldPersistFieldType NewType);
	/** Cuts a text at Separator, or an array into its elements. */
	static void SplitField(const FString& Type, int32 FromVersion, const FString& Field, const TArray<FString>& NewFields, const FString& Separator);
	/** Joins fields to a text, or to an array without a Separator. Give each a KeepOldDefault first. */
	static void MergeFields(const FString& Type, int32 FromVersion, const TArray<FString>& OldFields, const FString& NewName, const FString& Separator);
	/** For a default that changes: objects that had the old one keep it. Without this step they follow the new one. */
	static void KeepOldDefault(const FString& Type, int32 FromVersion, const FString& Field, EWorldPersistFieldType ValueType, const FString& OldDefault);
	static void DropField(const FString& Type, int32 FromVersion, const FString& Field);
	/** Anything else. Use UWorldPersistDataLibrary on the fields. When Step returns false, the object is not loaded and its save is kept as it is. */
	static void Custom(const FString& Type, int32 FromVersion, TFunction<bool(FWorldPersistData&)> Step);
	/** So that no version is left out. */
	static void Nothing(const FString& Type, int32 FromVersion);

	/** These two are not tied to a version. */
	static void RenameClass(const FString& OldPath, const FString& NewPath);
	/** For an actor placed in Map, such as /Game/Maps/Arena. For a Stable Name, Map is empty. */
	static void RenameActor(const FString& Map, const FString& OldName, const FString& NewName);

	/** Everything above, then the steps from the project settings. Problems are logged. Runs by itself. */
	static void Collect(reuse::worldpersist::SchemaRegistry& Schema);
};
