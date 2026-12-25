#pragma once

#include "BlackBox.h"
#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"

#include "BlackBoxLibrary.generated.h"

class AActor;

/** Black Box for Blueprint. C++ code is shorter with FBlackBox. */
UCLASS()
class BLACKBOX_API UBlackBoxLibrary : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	/**
	 * Records an event about something. Use the same name and value names each time, and put what varies into
	 * the values. Returns the event's number, to be given as the Cause of what follows from it.
	 * @param bImportant Never sampled and kept longest: rounds, deaths, purchases.
	 */
	UFUNCTION(BlueprintCallable, Category = "Black Box", meta = (WorldContext = "WorldContextObject", AutoCreateRefTerm = "Values", AdvancedDisplay = "Cause"))
	static int64 RecordEvent(const UObject* WorldContextObject, FName Event, const UObject* About, const TArray<FBlackBoxValue>& Values,
		bool bImportant = false, int64 Cause = 0);

	/** Records what an AI knew, what it could have done with scores, and the index of what it did, or -1. */
	UFUNCTION(BlueprintCallable, Category = "Black Box", meta = (WorldContext = "WorldContextObject", AutoCreateRefTerm = "Inputs,Options", AdvancedDisplay = "Cause"))
	static int64 RecordDecision(const UObject* WorldContextObject, FName Decision, const UObject* About, const TArray<FBlackBoxValue>& Inputs,
		const TArray<FBlackBoxOption>& Options, int32 Chosen, int64 Cause = 0);

	UFUNCTION(BlueprintPure, Category = "Black Box|Values")
	static FBlackBoxValue NumberValue(FName Name, double Value) { return {Name, Value}; }
	UFUNCTION(BlueprintPure, Category = "Black Box|Values")
	static FBlackBoxValue WholeValue(FName Name, int64 Value) { return {Name, Value}; }
	UFUNCTION(BlueprintPure, Category = "Black Box|Values")
	static FBlackBoxValue BoolValue(FName Name, bool bValue) { return {Name, bValue}; }
	UFUNCTION(BlueprintPure, Category = "Black Box|Values")
	static FBlackBoxValue TextValue(FName Name, const FString& Value) { return {Name, Value}; }
	UFUNCTION(BlueprintPure, Category = "Black Box|Values")
	static FBlackBoxValue ThingValue(FName Name, const UObject* Value) { return {Name, Value}; }
	UFUNCTION(BlueprintPure, Category = "Black Box|Values")
	static FBlackBoxValue PositionValue(FName Name, FVector Value) { return {Name, Value}; }

	/** Follows one more actor: its position, damage and end. Pawns are followed anyway. */
	UFUNCTION(BlueprintCallable, Category = "Black Box")
	static void TrackActor(AActor* Actor);

	/** Gives something a name to ask for, such as "Boss". Player names are removed. */
	UFUNCTION(BlueprintCallable, Category = "Black Box", meta = (WorldContext = "WorldContextObject"))
	static void SetBlackBoxName(const UObject* WorldContextObject, const UObject* Thing, const FString& Name);

	/**
	 * Answers a question about the last minutes with JSON. The README has the language; try "why zombie 41".
	 * May take a noticeable part of a second. Tools/blackbox.py answers from the files, without the game.
	 */
	UFUNCTION(BlueprintCallable, Category = "Black Box", meta = (WorldContext = "WorldContextObject"))
	static FString AskBlackBox(const UObject* WorldContextObject, const FString& Question);
};
