#pragma once

#include "Core/MapDoctorCore.h"
#include "CoreMinimal.h"

class AAIController;
class ACharacter;
class UWorld;

/** Characters that travel the routes of a survey with ordinary pathfinding. Used by UMapDoctorSubsystem. */
class FMapDoctorWalkers
{
public:
	void Start(UWorld& World, UClass& CharacterClass, const reuse::mapdoctor::Survey& Survey, const std::vector<reuse::mapdoctor::NavPoly>& Nav);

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
		FVector Origin, Feet, Goal;
		double Start = 0, NextTry = 0;
		bool bSetOff = false, bNoPath = false;
		reuse::mapdoctor::WalkerWatch Watch;
	};

	void Stop(int32 Index, reuse::mapdoctor::Outcome Result, double Time, const FString& Touching = FString());
	void CrossLink(ACharacter& Character, const AAIController& Controller) const;
	FString FindObstacle(const UWorld& World, const FWalker& One) const;

	TArray<FWalker> Walking;
	/** Ends of the nav links on the map. */
	TArray<TPair<FVector, FVector>> Links;
	reuse::mapdoctor::Body Body;
	std::vector<reuse::mapdoctor::WalkerResult> Results;
};
