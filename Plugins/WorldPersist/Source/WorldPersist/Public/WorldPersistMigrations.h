#pragma once

#include "CoreMinimal.h"
#include "Core/PersistSchema.h"

/**
 * Tells old saves what changed in your C++ classes. Call Add before the first map starts, for instance in
 * your module's StartupModule:
 *
 *   FWorldPersistMigrations::Add([](reuse::worldpersist::SchemaRegistry& Schema)
 *   {
 *       Schema.Rename("/Script/MyGame.Door", 1, "bIsOpen", "bOpen");
 *       Schema.Drop("/Script/MyGame.Door", 2, "OldTimer");
 *   });
 *
 * The number is the version that the step upgrades from. See SchemaRegistry for all steps.
 */
class WORLDPERSIST_API FWorldPersistMigrations
{
public:
	static void Add(TFunction<void(reuse::worldpersist::SchemaRegistry&)> Steps);
	/** Everything added so far, then the steps from the project settings. Problems are logged. */
	static void Collect(reuse::worldpersist::SchemaRegistry& Schema);
};
