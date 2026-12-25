#pragma once

#include "CoreMinimal.h"
#include "UObject/WeakObjectPtr.h"

class AActor;
class UActorComponent;
struct FTickFunction;

/**
 * The tick of an actor or a component that was taken out of the engine's hands, to run it at a rate and
 * inside a time budget chosen here. Turning the tick on or off and changing its interval still work as
 * usual for the game, because only the registration with the engine is missing.
 */
struct CROWDBUDGET_API FCrowdBudgetHeldTick
{
	/** Takes over this tick and gives the one before back. Call it every frame; null only gives back. */
	void Hold(AActor* NewActor) { Hold(NewActor, nullptr); }
	void Hold(UActorComponent* NewComponent) { Hold(nullptr, NewComponent); }
	void Release() { Hold(nullptr, nullptr); }

	/** Seconds: since the last call. The tick runs if the game left it on and its own interval has passed. */
	void Run(float Seconds, float FrameSeconds);

	/** True if since the last Run the tick was turned on or asked for a shorter interval. */
	bool WokeUp() const;
	bool IsHeld() const { return bHeld; }

private:
	void Hold(AActor* NewActor, UActorComponent* NewComponent);
	/** Null when the target is gone or not in the world now. */
	FTickFunction* Find() const;
	float Wish() const;

	TWeakObjectPtr<AActor> Actor;
	TWeakObjectPtr<UActorComponent> Component;
	bool bHeld = false;
	float Waited = 0;
	float LastWish = -1; // the interval the target asked for after its last tick, below 0: turned off
};
