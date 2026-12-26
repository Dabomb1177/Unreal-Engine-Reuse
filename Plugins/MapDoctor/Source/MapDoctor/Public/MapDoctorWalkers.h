#pragma once

#include "Core/MapDoctorCore.h"
#include "CoreMinimal.h"
#include "Templates/SubclassOf.h"

class AAIController;
class ACharacter;
class UNavigationQueryFilter;
class UWorld;

/**
 * Plain characters with the body of the game's own that travel the routes of a survey with ordinary pathfinding.
 * Used by UMapDoctorSubsystem.
 */
class FMapDoctorWalkers
{
public:
	/** Sends one walker along every route. Returns how many could be created. */
	int32 Start(UWorld& World, UClass& CharacterClass, const reuse::mapdoctor::Survey& Survey, const std::vector<reuse::mapdoctor::NavPoly>& Nav);

	/** True when nobody is walking any more. */
	bool Update(UWorld& World);

	void Remove();

	const std::vector<reuse::mapdoctor::WalkerResult>& GetResults() const { return Results; }

private:
	struct FWalker
	{
		TWeakObjectPtr<ACharacter> Character;
		TWeakObjectPtr<AAIController> Controller;
		int32 Route = 0;
		FVector Feet, Goal;
		double Start = 0, NextTry = 0;
		bool bNoPath = false;
		reuse::mapdoctor::WalkerWatch Watch;
	};

	void Stop(int32 Index, reuse::mapdoctor::Outcome Result, double Time, const FString& Touching = FString());
	void CrossLink(ACharacter& Character, const AAIController& Controller) const;
	FString FindObstacle(const UWorld& World, const FWalker& One) const;

	TArray<FWalker> Walking;
	/** Ends of the nav links on the map. */
	TArray<TPair<FVector, FVector>> Links;
	/** What the paths of the game's own AI controller avoid. */
	TSubclassOf<UNavigationQueryFilter> Filter;
	reuse::mapdoctor::Body Body;
	std::vector<reuse::mapdoctor::WalkerResult> Results;
};
