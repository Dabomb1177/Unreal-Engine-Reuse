#pragma once

#include "CoreMinimal.h"
#include "UObject/ObjectKey.h"

class AActor;
class FProperty;

/**
 * A number or yes/no value that every game keeps in a different place, found by the names it may have. Health also finds
 * "health", GetHealth() and the Health attribute of the gameplay ability system; bIsDead also finds "Is Dead" and IsDead().
 */
class PLAYTESTBOTS_API FPlaytestValue
{
public:
	/** A dot reaches into a struct: Stats.Health. */
	void SetNames(const TArray<FName>& InNames);

	/** The first match on the actor, its components and attribute sets, those of its player state and controller, and what is attached to it. Unset if there is none. */
	TOptional<double> Read(const AActor* Actor);

	/** Class and name of the last match; empty if there never was one. */
	const FString& GetSource() const { return Source; }

private:
	TOptional<double> ReadObject(const UObject* Object);

	/** The way from an object to the value: into a property, step by step, or through a function that returns it. */
	struct FPath
	{
		TArray<const FProperty*> Steps;
		UFunction* Getter = nullptr;
	};
	static FPath FindPath(const UClass* Class, const FName Name);
	TArray<FName> Names;
	TMap<TObjectKey<UClass>, FPath> Paths; // Without steps for classes without a match.
	FString Source;
};

namespace PlaytestBots
{
/** Visits an actor, its components and attribute sets, the same of its player state and controller, and what is attached to it, until Visit returns true. */
PLAYTESTBOTS_API bool VisitParts(const AActor* Actor, TFunctionRef<bool(UObject*)> Visit);

/** The first of these functions, without parameters or result, that a part of the actor has. */
PLAYTESTBOTS_API UFunction* FindFunctionOnParts(const AActor* Actor, const TArray<FName>& Names, UObject*& Owner);
}
