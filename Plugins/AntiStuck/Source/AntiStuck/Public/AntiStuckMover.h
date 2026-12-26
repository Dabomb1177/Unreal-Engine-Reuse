#pragma once

#include "CoreMinimal.h"
#include "UObject/WeakObjectPtr.h"

class AActor;
class UActorComponent;
class UFunction;

/**
 * Whatever moves a character without path following and without input, such as a horde simulation: a component
 * with the functions GetWantedMove and SetMovedByOthers, which the README describes. It is found by them, so that
 * nobody has to know anybody.
 */
class FAntiStuckMover
{
public:
	/** Looks at the components of the character. Call it often: it does nothing while they are the same. */
	void Find(const AActor& Character);
	UActorComponent* Get() const { return Component.Get(); }

	/** Where it wants the character to go now, and how far that is along its route. False when it wants it to stay. */
	bool Ask(FVector& Velocity, FVector& Next, double& Remaining) const;
	/** Whom or what it goes for. Null when it does not say. */
	const AActor* GetTarget() const;
	/** Tells it, when that has changed, whether somebody else moves the character. */
	void SetMovedByOthers(bool bOthers);

private:
	bool Use(UActorComponent& Candidate);

	/** Its class keeps the functions below alive. */
	TWeakObjectPtr<UActorComponent> Component;
	UFunction* WantedMove = nullptr;
	UFunction* MovedByOthers = nullptr;
	/** Optional. */
	UFunction* Target = nullptr;
	int32 NumComponents = -1;
	bool bTold = false;
};
