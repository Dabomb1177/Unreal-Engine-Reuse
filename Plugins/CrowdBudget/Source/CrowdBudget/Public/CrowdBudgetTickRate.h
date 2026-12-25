#pragma once

#include "Core/TickLimiter.h"
#include "CoreMinimal.h"
#include "UObject/WeakObjectPtr.h"

class AActor;
class UActorComponent;

/**
 * Limits how often the engine ticks an actor or a component, only through its tick interval. The engine
 * still runs the tick, with its prerequisites, its group and the exact time since the last one.
 */
struct FCrowdBudgetTickRate
{
	/** Chooses the target and gives the one before back. Null is no target. */
	void SetTarget(AActor* NewActor) { SetTarget(NewActor, nullptr); }
	void SetTarget(UActorComponent* NewComponent) { SetTarget(nullptr, NewComponent); }
	void Release() { SetTarget(nullptr, nullptr); }

	/** Call it in every frame before the actors tick. Interval 0 is no limit. */
	void Limit(float Interval, float Spread, double Now, float FrameSeconds);

	/** Lets one tick come at once. */
	void Hurry() { Limiter.Hurry(); }

private:
	void SetTarget(AActor* NewActor, UActorComponent* NewComponent);
	void Set(const reuse::crowdbudget::TickChange& Change) const;

	TWeakObjectPtr<AActor> Actor;
	TWeakObjectPtr<UActorComponent> Component;
	reuse::crowdbudget::TickLimiter Limiter;
};
