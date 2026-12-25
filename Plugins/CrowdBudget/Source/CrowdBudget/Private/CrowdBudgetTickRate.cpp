#include "CrowdBudgetTickRate.h"

#include "Components/ActorComponent.h"
#include "Engine/EngineBaseTypes.h"
#include "GameFramework/Actor.h"

void FCrowdBudgetTickRate::SetTarget(AActor* NewActor, UActorComponent* NewComponent)
{
	if (Actor.Get() == NewActor && Component.Get() == NewComponent)
	{
		return;
	}
	const AActor* Before = Actor.Get();
	const UActorComponent* Part = Component.Get();
	reuse::crowdbudget::TickChange Change;
	if ((Before || Part) && Limiter.Release(Before ? Before->PrimaryActorTick.TickInterval : Part->PrimaryComponentTick.TickInterval, Change))
	{
		Set(Change);
	}
	Limiter = {};
	Actor = NewActor;
	Component = NewComponent;
}

void FCrowdBudgetTickRate::Limit(float Interval, float Spread, double Now, float FrameSeconds)
{
	const AActor* Target = Actor.Get();
	const UActorComponent* Part = Component.Get();
	if (Target || Part)
	{
		const FTickFunction& Tick = Target ? static_cast<const FTickFunction&>(Target->PrimaryActorTick) : Part->PrimaryComponentTick;
		reuse::crowdbudget::TickChange Change;
		if (Limiter.Step(Now, FrameSeconds, Tick.IsTickFunctionRegistered() && Tick.IsTickFunctionEnabled(),
			Tick.TickInterval, Interval, Spread, Change))
		{
			Set(Change);
		}
	}
}

void FCrowdBudgetTickRate::Set(const reuse::crowdbudget::TickChange& Change) const
{
	if (AActor* Target = Actor.Get())
	{
		Target->SetActorTickInterval(Change.Interval);
		if (Change.IsAtOnce() && Target->PrimaryActorTick.IsTickFunctionRegistered() && Target->PrimaryActorTick.IsTickFunctionEnabled())
		{
			// Ends the wait that is running. The next tick then only gets the time of one frame.
			Target->SetActorTickEnabled(false);
			Target->SetActorTickEnabled(true);
		}
	}
	else if (UActorComponent* Part = Component.Get())
	{
		if (Change.First >= 0 && Part->PrimaryComponentTick.IsTickFunctionRegistered())
		{
			Part->SetComponentTickIntervalAndCooldown(Change.First);
		}
		Part->SetComponentTickInterval(Change.Interval); // from the tick after that on
	}
}
