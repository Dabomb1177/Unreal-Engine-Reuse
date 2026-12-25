#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "UObject/WeakObjectPtr.h"
#include "ArenaEconomySubsystem.generated.h"

class UArenaEconomyComponent;
class UArenaPurchasableComponent;

/** Brings the arena and everything that sells together, whichever begins play first. */
UCLASS()
class UArenaEconomySubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	static UArenaEconomySubsystem* Get(const UObject* WorldContext);

	/** False when the world already has another arena. */
	bool SetArena(UArenaEconomyComponent& InArena);
	void RemoveArena(const UArenaEconomyComponent& InArena);
	void Add(UArenaPurchasableComponent& Purchasable);
	void Remove(UArenaPurchasableComponent& Purchasable);

	TWeakObjectPtr<UArenaEconomyComponent> Arena;
	TArray<TWeakObjectPtr<UArenaPurchasableComponent>> Purchasables;
};
