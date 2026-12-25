#include "ArenaEconomySubsystem.h"

#include "ArenaEconomyComponent.h"
#include "ArenaPurchasableComponent.h"
#include "Engine/World.h"

UArenaEconomySubsystem* UArenaEconomySubsystem::Get(const UObject* WorldContext)
{
	const UWorld* World = WorldContext ? WorldContext->GetWorld() : nullptr;
	return World ? World->GetSubsystem<UArenaEconomySubsystem>() : nullptr;
}

bool UArenaEconomySubsystem::SetArena(UArenaEconomyComponent& InArena)
{
	if (Arena.IsValid())
	{
		return Arena.Get() == &InArena;
	}
	Arena = &InArena;
	const TArray<TWeakObjectPtr<UArenaPurchasableComponent>> Waiting = Purchasables; // a handler can add more
	for (const TWeakObjectPtr<UArenaPurchasableComponent>& Purchasable : Waiting)
	{
		if (UArenaPurchasableComponent* Found = Purchasable.Get())
		{
			Found->Connect(InArena);
		}
	}
	return true;
}

void UArenaEconomySubsystem::RemoveArena(const UArenaEconomyComponent& InArena)
{
	if (Arena.Get() == &InArena)
	{
		Arena.Reset();
	}
}

void UArenaEconomySubsystem::Add(UArenaPurchasableComponent& Purchasable)
{
	Purchasables.AddUnique(&Purchasable);
	if (UArenaEconomyComponent* Found = Arena.Get())
	{
		Purchasable.Connect(*Found);
	}
}

void UArenaEconomySubsystem::Remove(UArenaPurchasableComponent& Purchasable)
{
	Purchasables.Remove(&Purchasable);
	if (UArenaEconomyComponent* Found = Arena.Get())
	{
		Found->SellerLeft(Purchasable.GetOffer().Id);
	}
}
