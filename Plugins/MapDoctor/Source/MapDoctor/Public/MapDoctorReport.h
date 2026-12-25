#pragma once

#include "CoreMinimal.h"
#include "MapDoctorReport.generated.h"

UENUM(BlueprintType)
enum class EMapDoctorSeverity : uint8
{
	Minor,
	Major,
	Critical
};

/** One place where AI gets stuck, or a setting that makes it get stuck. */
USTRUCT(BlueprintType)
struct MAPDOCTOR_API FMapDoctorFinding
{
	GENERATED_BODY()

	/** The same in every run in which the finding is still there. */
	UPROPERTY(BlueprintReadOnly, Category = "Map Doctor")
	FString Id;

	/** One of the causes listed in the README, for example "passage-too-narrow". */
	UPROPERTY(BlueprintReadOnly, Category = "Map Doctor")
	FString Cause;

	UPROPERTY(BlueprintReadOnly, Category = "Map Doctor")
	EMapDoctorSeverity Severity = EMapDoctorSeverity::Minor;

	/** Not in the baseline, or in the previous report if there is no baseline. */
	UPROPERTY(BlueprintReadOnly, Category = "Map Doctor")
	bool bNew = true;

	/** About the map as a whole, so it has no position. */
	UPROPERTY(BlueprintReadOnly, Category = "Map Doctor")
	bool bWholeMap = false;

	UPROPERTY(BlueprintReadOnly, Category = "Map Doctor")
	FVector Position = FVector::ZeroVector;

	UPROPERTY(BlueprintReadOnly, Category = "Map Doctor")
	FVector BoundsMin = FVector::ZeroVector;

	UPROPERTY(BlueprintReadOnly, Category = "Map Doctor")
	FVector BoundsMax = FVector::ZeroVector;

	/** What to change: the label of the actor, its component and its mesh. Can be empty. */
	UPROPERTY(BlueprintReadOnly, Category = "Map Doctor")
	FString Object;

	UPROPERTY(BlueprintReadOnly, Category = "Map Doctor")
	TArray<FString> Evidence;

	UPROPERTY(BlueprintReadOnly, Category = "Map Doctor")
	FString Fix;

	/** Share of the routes across the map that this affects, 0 to 1. */
	UPROPERTY(BlueprintReadOnly, Category = "Map Doctor")
	float RouteShare = 0.f;

	UPROPERTY(BlueprintReadOnly, Category = "Map Doctor")
	int32 WalkersStuck = 0;
};

USTRUCT(BlueprintType)
struct MAPDOCTOR_API FMapDoctorReport
{
	GENERATED_BODY()

	/** Package name, for example "/Game/Maps/Barn". */
	UPROPERTY(BlueprintReadOnly, Category = "Map Doctor")
	FString Map;

	/** False when the map could not be examined. Notes say why. */
	UPROPERTY(BlueprintReadOnly, Category = "Map Doctor")
	bool bComplete = false;

	UPROPERTY(BlueprintReadOnly, Category = "Map Doctor")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "Map Doctor")
	TArray<FString> Notes;

	/** Most important first. */
	UPROPERTY(BlueprintReadOnly, Category = "Map Doctor")
	TArray<FMapDoctorFinding> Findings;

	/** Full path of the JSON report. The Markdown summary is next to it. */
	UPROPERTY(BlueprintReadOnly, Category = "Map Doctor")
	FString File;
};
