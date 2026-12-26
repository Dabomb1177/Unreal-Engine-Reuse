#pragma once

#include "CoreMinimal.h"
#include "Logging/LogMacros.h"
#include "QuestGraphTypes.generated.h"

QUESTGRAPH_API DECLARE_LOG_CATEGORY_EXTERN(LogQuestGraph, Log, All);

/** What came of an event or a fact. A refusal is a normal answer, not a fault. */
UENUM(BlueprintType)
enum class EQuestGraphResult : uint8
{
	/** Something changed. */
	Applied,
	/** It was allowed, but nothing was waiting for it. */
	NoEffect,
	/** The `if` of the event does not hold now. */
	NotNow,
	/** The fact only rises or only falls, and this is the other way. */
	WrongWay,
	/** The quests own this fact. Only `world` facts are set by the game. */
	NotWorldFact,
	/** The actor belongs to nobody who is playing. */
	NoSuchPlayer,
	/** The quest file has no such event, fact or value. */
	Invalid,
	/** No quest file is running, or not enough players are here yet. */
	NotRunning,
	/** Only the server may do this. */
	NotServer,
	/** There is no trigger for this event that the player could reach from here. */
	OutOfReach,
	/** A client has asked the server. The answer comes in OnUseAnswered of the player's component. */
	Sent
};

UENUM(BlueprintType)
enum class EQuestGraphStatus : uint8
{
	Active,
	Completed,
	Failed
};

UENUM(BlueprintType)
enum class EQuestGraphStepStatus : uint8
{
	/** Players can work on it. */
	Running,
	Done,
	/** Nothing to do any more, or not at the moment: skipped, another choice was made, or it is to be done again later. */
	Gone
};

USTRUCT(BlueprintType)
struct QUESTGRAPH_API FQuestGraphQuest
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "QuestGraph")
	FName Quest;

	UPROPERTY(BlueprintReadOnly, Category = "QuestGraph")
	FString Title;

	UPROPERTY(BlueprintReadOnly, Category = "QuestGraph")
	EQuestGraphStatus Status = EQuestGraphStatus::Active;

	/** How often it has been started. */
	UPROPERTY(BlueprintReadOnly, Category = "QuestGraph")
	int32 Runs = 0;

	bool operator==(const FQuestGraphQuest& Other) const
	{
		return Quest == Other.Quest && Title == Other.Title && Status == Other.Status && Runs == Other.Runs;
	}
};

USTRUCT(BlueprintType)
struct QUESTGRAPH_API FQuestGraphStep
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "QuestGraph")
	FName Quest;

	UPROPERTY(BlueprintReadOnly, Category = "QuestGraph")
	FName Step;

	UPROPERTY(BlueprintReadOnly, Category = "QuestGraph")
	FString Title;

	UPROPERTY(BlueprintReadOnly, Category = "QuestGraph")
	EQuestGraphStepStatus Status = EQuestGraphStepStatus::Running;

	UPROPERTY(BlueprintReadOnly, Category = "QuestGraph")
	bool bOptional = false;

	/** How much of Goal is done: times, or players who have done their part. */
	UPROPERTY(BlueprintReadOnly, Category = "QuestGraph")
	int32 Progress = 0;

	/** 1 for a step with nothing to count. */
	UPROPERTY(BlueprintReadOnly, Category = "QuestGraph")
	int32 Goal = 1;

	/** Server world time in seconds at which its wait, limit or window runs out. 0 if no time is running. */
	UPROPERTY(BlueprintReadOnly, Category = "QuestGraph")
	double EndTime = 0;

	bool operator==(const FQuestGraphStep& Other) const
	{
		return Quest == Other.Quest && Step == Other.Step && Title == Other.Title && Status == Other.Status &&
			bOptional == Other.bOptional && Progress == Other.Progress && Goal == Other.Goal && EndTime == Other.EndTime;
	}
};

USTRUCT(BlueprintType)
struct QUESTGRAPH_API FQuestGraphFact
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "QuestGraph")
	FName Fact;

	/** The words for it in the quest file. Empty if it has none. */
	UPROPERTY(BlueprintReadOnly, Category = "QuestGraph")
	FString Label;

	/** As written in the quest file: true, 12 or north. */
	UPROPERTY(BlueprintReadOnly, Category = "QuestGraph")
	FName Value;

	/** The same as a number: 0 or 1, the number itself, or the place in the list of values from 0 on. */
	UPROPERTY(BlueprintReadOnly, Category = "QuestGraph")
	int32 Number = 0;

	bool operator==(const FQuestGraphFact& Other) const
	{
		return Fact == Other.Fact && Label == Other.Label && Value == Other.Value && Number == Other.Number;
	}
};
