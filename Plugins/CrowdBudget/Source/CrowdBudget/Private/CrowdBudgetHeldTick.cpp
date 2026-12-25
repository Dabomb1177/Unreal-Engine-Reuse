#include "CrowdBudgetHeldTick.h"

#include "Components/ActorComponent.h"
#include "Engine/EngineBaseTypes.h"
#include "GameFramework/Actor.h"

/** A tick between two of its intervals has a third state, which the engine does not accept when registering. */
static void ForgetCooldown(FTickFunction& Tick)
{
	Tick.SetTickFunctionEnable(Tick.IsTickFunctionEnabled());
}

FTickFunction* FCrowdBudgetHeldTick::Find() const
{
	if (AActor* Target = Actor.Get())
	{
		return Target->IsActorBeingDestroyed() || !Target->HasActorBegunPlay() ? nullptr : &Target->PrimaryActorTick;
	}
	UActorComponent* Target = Component.Get();
	const AActor* Owner = Target ? Target->GetOwner() : nullptr;
	return !Owner || Owner->IsActorBeingDestroyed() || !Target->IsRegistered() || !Target->HasBegunPlay()
		? nullptr : &Target->PrimaryComponentTick;
}

float FCrowdBudgetHeldTick::Wish() const
{
	const FTickFunction* Tick = Find();
	return Tick && Tick->IsTickFunctionEnabled() ? FMath::Max(Tick->TickInterval, 0.f) : -1.f;
}

void FCrowdBudgetHeldTick::Hold(AActor* NewActor, UActorComponent* NewComponent)
{
	if (Actor.Get() != NewActor || Component.Get() != NewComponent)
	{
		FTickFunction* Tick = Find();
		if (bHeld && Tick && !Tick->IsTickFunctionRegistered())
		{
			const AActor* Owner = Actor.IsValid() ? Actor.Get() : Component->GetOwner();
			ForgetCooldown(*Tick);
			Tick->RegisterTickFunction(Owner->GetLevel());
		}
		Actor = NewActor;
		Component = NewComponent;
		bHeld = false;
		Waited = 0;
		LastWish = -1;
	}
	// The engine registers the tick again when a component is registered again or a level is shown.
	FTickFunction* Tick = Find();
	if (Tick && Tick->IsTickFunctionRegistered())
	{
		Tick->UnRegisterTickFunction();
		ForgetCooldown(*Tick);
		bHeld = true;
	}
}

void FCrowdBudgetHeldTick::Run(float Seconds, float FrameSeconds)
{
	if (!bHeld)
	{
		return;
	}
	const float Interval = Wish();
	if (Interval >= 0)
	{
		// It is not known when a sleeping tick was turned on, only that it was not long ago.
		Waited = LastWish < 0 ? FrameSeconds : Waited + Seconds;
		if (Waited >= Interval - KINDA_SMALL_NUMBER)
		{
			const float Step = Waited;
			Waited = 0;
			if (AActor* Target = Actor.Get())
			{
				Target->Tick(Step * Target->CustomTimeDilation);
			}
			else
			{
				UActorComponent* Part = Component.Get();
				Part->TickComponent(Step * Part->GetOwner()->CustomTimeDilation, LEVELTICK_All, &Part->PrimaryComponentTick);
			}
		}
	}
	LastWish = Wish();
}

bool FCrowdBudgetHeldTick::WokeUp() const
{
	const float Now = bHeld ? Wish() : -1;
	return Now >= 0 && (LastWish < 0 || Now < LastWish - KINDA_SMALL_NUMBER);
}
