#pragma once

#include "CoreMinimal.h"
#include "Templates/SharedPointer.h"
#include "UObject/ObjectPtr.h"

#include <initializer_list>

#include "BlackBox.generated.h"

/** Shipping builds record nothing unless the game's Target.cs adds BLACKBOX_IN_SHIPPING=1 to ProjectDefinitions. */
#ifndef BLACKBOX_IN_SHIPPING
#define BLACKBOX_IN_SHIPPING 0
#endif
#define BLACKBOX_ENABLED (!UE_BUILD_SHIPPING || BLACKBOX_IN_SHIPPING)

UENUM()
enum class EBlackBoxKind : uint8
{
	Number,
	Whole,
	Bool,
	Text,
	Thing,
	Position
};

/** A named value: {"distance", 120.5}, {"reason", "blocked"}, {"target", Player}. Positions are in cm. */
USTRUCT(BlueprintType)
struct BLACKBOX_API FBlackBoxValue
{
	GENERATED_BODY()

	FBlackBoxValue() = default;
	FBlackBoxValue(FName InName, bool bInValue) : Name(InName), Kind(EBlackBoxKind::Bool), Whole(bInValue) {}
	FBlackBoxValue(FName InName, int32 InValue) : Name(InName), Kind(EBlackBoxKind::Whole), Whole(InValue) {}
	FBlackBoxValue(FName InName, uint32 InValue) : Name(InName), Kind(EBlackBoxKind::Whole), Whole(InValue) {}
	FBlackBoxValue(FName InName, int64 InValue) : Name(InName), Kind(EBlackBoxKind::Whole), Whole(InValue) {}
	FBlackBoxValue(FName InName, uint64 InValue) : Name(InName), Kind(EBlackBoxKind::Whole), Whole(int64(InValue)) {}
	FBlackBoxValue(FName InName, float InValue) : Name(InName), Kind(EBlackBoxKind::Number), Vector(InValue, 0, 0) {}
	FBlackBoxValue(FName InName, double InValue) : Name(InName), Kind(EBlackBoxKind::Number), Vector(InValue, 0, 0) {}
	FBlackBoxValue(FName InName, const FVector& Position) : Name(InName), Kind(EBlackBoxKind::Position), Vector(Position) {}
	FBlackBoxValue(FName InName, const FString& InText) : Name(InName), Kind(EBlackBoxKind::Text), Text(InText) {}
	FBlackBoxValue(FName InName, const TCHAR* InText) : Name(InName), Kind(EBlackBoxKind::Text), Text(InText) {}
	FBlackBoxValue(FName InName, const ANSICHAR* InText) : Name(InName), Kind(EBlackBoxKind::Text), Text(InText) {}
	FBlackBoxValue(FName InName, FName InText) : Name(InName), Kind(EBlackBoxKind::Text), Text(InText.ToString()) {}
	/** An actor, or anything else that events can be about. */
	FBlackBoxValue(FName InName, const UObject* InThing) : Name(InName), Kind(EBlackBoxKind::Thing), Thing(InThing) {}
	/** Any other pointer would become a bool. If this is an actor, include its header. */
	FBlackBoxValue(FName InName, const void* InOther) = delete;

	UPROPERTY()
	FName Name;
	UPROPERTY()
	EBlackBoxKind Kind = EBlackBoxKind::Number;
	UPROPERTY()
	int64 Whole = 0;
	UPROPERTY()
	FVector Vector = FVector::ZeroVector;
	UPROPERTY()
	FString Text;
	UPROPERTY()
	TObjectPtr<const UObject> Thing;
};

/** Something an AI could have done. */
USTRUCT(BlueprintType)
struct BLACKBOX_API FBlackBoxOption
{
	GENERATED_BODY()

	FBlackBoxOption() = default;
	FBlackBoxOption(const FString& InName, double InScore) : Name(InName), Score(InScore) {}
	FBlackBoxOption(const FString& InName, double InScore, const TMap<FName, double>& InWeights)
		: Name(InName), Score(InScore), Weights(InWeights) {}

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Black Box")
	FString Name;

	/** The higher the better. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Black Box")
	double Score = 0;

	/** False when the AI could not have done it this time. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Black Box")
	bool bAvailable = true;

	/** Optional: how much the score changes for one unit of an input, by its name. Makes "explain" exact. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Black Box")
	TMap<FName, double> Weights;
};

class FBlackBoxSession;

/**
 * Records events. Get one on the game thread; it is cheap to copy and its copies may be used on any thread.
 * Does nothing while recording is off, so callers need not ask.
 *
 *   FBlackBox::For(this).Event("door_opened", Door, {{"cost", 750}, {"by", Player}});
 *
 * About and Thing values may be any object: for a component its actor is recorded, for a controller its pawn.
 * Every function returns a number for the event, to be given as the Cause of what follows from it, or 0.
 */
class BLACKBOX_API FBlackBox
{
public:
	using FValues = std::initializer_list<FBlackBoxValue>;

	FBlackBox() = default;
	explicit FBlackBox(const TSharedPtr<FBlackBoxSession>& InSession) : Session(InSession) {}
	static FBlackBox For(const UObject* WorldContext);
	explicit operator bool() const { return Session.IsValid(); }

	/** Detail: sampled when there is very much of it, and the first to be deleted. */
	int64 Event(FName Name, const UObject* About, FValues Values = FValues(), int64 Cause = 0) const
	{
		return Record(Name, About, TConstArrayView<FBlackBoxValue>(Values.begin(), int32(Values.size())), false, Cause);
	}
	/** Never sampled, and kept longest: rounds, deaths, purchases. */
	int64 Important(FName Name, const UObject* About, FValues Values = FValues(), int64 Cause = 0) const
	{
		return Record(Name, About, TConstArrayView<FBlackBoxValue>(Values.begin(), int32(Values.size())), true, Cause);
	}
	/** What an AI knew, what it could have done, and what it did: an index into Options, or INDEX_NONE. */
	int64 Decision(FName Name, const UObject* About, FValues Inputs, const TArray<FBlackBoxOption>& Options, int32 Chosen, int64 Cause = 0) const
	{
		return Decide(Name, About, TConstArrayView<FBlackBoxValue>(Inputs.begin(), int32(Inputs.size())), Options, Chosen, Cause);
	}

	/** The same for values in an array. The first use of a name with these values decides if it is important. */
	int64 Record(FName Name, const UObject* About, TConstArrayView<FBlackBoxValue> Values, bool bImportant, int64 Cause = 0) const;
	int64 Decide(FName Name, const UObject* About, TConstArrayView<FBlackBoxValue> Inputs, const TArray<FBlackBoxOption>& Options, int32 Chosen,
		int64 Cause = 0) const;

	/** Gives something a name to ask for, such as "Boss". Player names are removed. */
	void SetName(const UObject* Thing, const FString& Name) const;

private:
	TSharedPtr<FBlackBoxSession> Session;
};

/** While this exists, what the thread records without a cause gets this one, including automatic events such as damage. */
class BLACKBOX_API FBlackBoxCause
{
public:
	explicit FBlackBoxCause(int64 Event);
	~FBlackBoxCause();
	FBlackBoxCause(const FBlackBoxCause&) = delete;
	FBlackBoxCause& operator=(const FBlackBoxCause&) = delete;
	static int64 Current();

private:
	int64 Before;
};
