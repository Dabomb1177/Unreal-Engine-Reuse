#pragma once

#include "CoreMinimal.h"
#include "UObject/ObjectKey.h"

class AActor;
class FProperty;

/** A number or yes/no value that every game keeps in a different place, found by the names it may have. */
class PLAYTESTBOTS_API FPlaytestValue
{
public:
	/** A dot reaches into a C++ struct: Stats.Health. */
	void SetNames(const TArray<FName>& InNames);

	/** The first match on the actor, its components, its player state and controller, and what is attached to it. Unset if there is none. */
	TOptional<double> Read(const AActor* Actor);

	/** Class and name of the last match; empty if there never was one. */
	const FString& GetSource() const { return Source; }

private:
	TOptional<double> ReadObject(const UObject* Object);

	using FPath = TArray<const FProperty*>;
	TArray<FName> Names;
	TMap<TObjectKey<UClass>, FPath> Paths; // Empty for classes without a match.
	FString Source;
};

namespace PlaytestBots
{
/** Visits an actor, its components, its player state and controller, and what is attached to it, until Visit returns true. */
PLAYTESTBOTS_API bool VisitParts(const AActor* Actor, TFunctionRef<bool(UObject*)> Visit);

/** The first of these functions, without parameters or result, that a part of the actor has. */
PLAYTESTBOTS_API UFunction* FindFunctionOnParts(const AActor* Actor, const TArray<FName>& Names, UObject*& Owner);
}
