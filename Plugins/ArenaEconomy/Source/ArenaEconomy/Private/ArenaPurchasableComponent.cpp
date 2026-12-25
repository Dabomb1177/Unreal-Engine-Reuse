#include "ArenaPurchasableComponent.h"

#include "ArenaEconomyComponent.h"
#include "ArenaEconomyConvert.h"
#include "ArenaEconomySubsystem.h"
#include "ArenaPlayerComponent.h"
#include "GameFramework/Actor.h"

UArenaPurchasableComponent::UArenaPurchasableComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
}

void UArenaPurchasableComponent::BeginPlay()
{
	Super::BeginPlay();
	Sold = Offer;
	if (!Row.IsNull())
	{
		if (const FArenaOffer* Found = Row.GetRow<FArenaOffer>(TEXT("ArenaPurchasableComponent")))
		{
			Sold = *Found;
			Sold.Id = Sold.Id.IsNone() ? Row.RowName : Sold.Id;
		}
		else
		{
			UE_LOG(LogArenaEconomy, Error, TEXT("%s: there is no row '%s' of the type ArenaOffer"), *GetOwner()->GetName(), *Row.RowName.ToString());
		}
	}
	if (Sold.Id.IsNone())
	{
		Sold.Id = GetOwner()->GetFName();
		UE_CLOG(GetNetMode() != NM_Standalone && !GetOwner()->IsNameStableForNetworking(), LogArenaEconomy, Error,
			TEXT("%s was spawned while playing, so it has another name on each machine. Set Offer.Id."), *GetOwner()->GetName());
	}
	if (UArenaEconomySubsystem* Subsystem = UArenaEconomySubsystem::Get(this))
	{
		Subsystem->Add(*this);
	}
}

void UArenaPurchasableComponent::EndPlay(const EEndPlayReason::Type Reason)
{
	if (UArenaEconomySubsystem* Subsystem = UArenaEconomySubsystem::Get(this))
	{
		Subsystem->Remove(*this);
	}
	Super::EndPlay(Reason);
}

void UArenaPurchasableComponent::Connect(UArenaEconomyComponent& InArena)
{
	Arena = &InArena;
	if (Sold.Effects.Num() > 0)
	{
		InArena.AddOffer(Sold, GetOwner());
	}
	else if (const FArenaOffer* Found = InArena.FindOffer(Sold.Id))
	{
		Sold = *Found;
	}
	else
	{
		UE_LOG(LogArenaEconomy, Error, TEXT("%s sells '%s', which has no effects and is not in the data of the arena"), *GetOwner()->GetName(), *Sold.Id.ToString());
	}
	Refresh();
}

void UArenaPurchasableComponent::Refresh()
{
	const FName Door = GetTarget(EArenaEffect::OpenDoor);
	const bool bNow = Arena.IsValid() && !Door.IsNone() && Arena->IsDoorOpen(Door);
	if (bNow == bOpen)
	{
		return;
	}
	bOpen = bNow;
	if (bHideWhenOpen)
	{
		GetOwner()->SetActorHiddenInGame(bOpen);
		GetOwner()->SetActorEnableCollision(!bOpen);
	}
	OnDoorChanged.Broadcast(bOpen);
}

FName UArenaPurchasableComponent::GetTarget(EArenaEffect Kind) const
{
	const FArenaEffect* Found = Sold.Effects.FindByPredicate([Kind](const FArenaEffect& Each) { return Each.Kind == Kind; });
	return !Found ? FName() : Kind == EArenaEffect::OpenDoor && Found->Target.IsNone() ? Sold.Id : Found->Target;
}

bool UArenaPurchasableComponent::Interact(const AActor* Player, int32 Offered)
{
	UArenaPlayerComponent* Buyer = UArenaPlayerComponent::Get(Player);
	if (!Buyer)
	{
		return false;
	}
	const FName Box = GetTarget(EArenaEffect::RollBox);
	FArenaBoxState State;
	const bool bItemWaits = !Box.IsNone() && Arena.IsValid() && Arena->GetBox(Box, State) && State.Phase == EArenaBoxPhase::Rolled;
	return bItemWaits ? Buyer->PickUp(Box) : Buyer->Buy(Sold.Id, Offered);
}

bool UArenaPurchasableComponent::GetQuote(const AActor* Player, FArenaQuote& Quote) const
{
	const UArenaPlayerComponent* Buyer = UArenaPlayerComponent::Get(Player);
	return Buyer && Buyer->GetQuote(Sold.Id, Quote);
}

bool UArenaPurchasableComponent::IsInReach(const AActor* Pawn, float Extra) const
{
	if (!Pawn || !GetOwner())
	{
		return false;
	}
	const FVector Location = Pawn->GetActorLocation();
	const FBox Bounds = GetOwner()->GetComponentsBoundingBox(true);
	const FVector Closest = Bounds.IsValid ? Bounds.GetClosestPointTo(Location) : GetOwner()->GetActorLocation();
	return FVector::Dist(Location, Closest) <= Reach + Extra;
}

bool UArenaPurchasableComponent::IsSelling() const
{
	const FName Box = GetTarget(EArenaEffect::RollBox);
	FArenaBoxState State;
	return Box.IsNone() || BoxPlace.IsNone() || !Arena.IsValid() || !Arena->GetBox(Box, State) || State.Place == BoxPlace;
}
