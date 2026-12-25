#include "WorldPersistComponent.h"

#include "GameFramework/Actor.h"
#include "WorldPersistSubsystem.h"

UWorldPersistComponent::UWorldPersistComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
}

void UWorldPersistComponent::BeginPlay()
{
	Super::BeginPlay();
	if (UWorldPersistSubsystem* Persist = UWorldPersistSubsystem::Get(this))
	{
		Persist->Add(*this);
	}
}

void UWorldPersistComponent::EndPlay(const EEndPlayReason::Type Reason)
{
	if (UWorldPersistSubsystem* Persist = UWorldPersistSubsystem::Get(this))
	{
		// When only the component was removed, the actor is still there and must not be remembered as destroyed.
		Persist->Remove(*this, Reason == EEndPlayReason::Destroyed && GetOwner()->IsActorBeingDestroyed());
	}
	Super::EndPlay(Reason);
}

void UWorldPersistComponent::MarkChanged()
{
	if (Object != 0)
	{
		if (UWorldPersistSubsystem* Persist = UWorldPersistSubsystem::Get(this))
		{
			Persist->MarkChanged(*this);
		}
	}
}
