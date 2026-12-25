#include "ArenaPurchasableComponent.h"

#include "ArenaEconomyComponent.h"
#include "ArenaEconomyConvert.h"
#include "ArenaEconomySubsystem.h"
#include "ArenaPlayerComponent.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Net/UnrealNetwork.h"

UArenaPurchasableComponent::UArenaPurchasableComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
	SetIsReplicatedByDefault(true); // only does something when the actor replicates
}

void UArenaPurchasableComponent::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(UArenaPurchasableComponent, Sold);
}

void UArenaPurchasableComponent::BeginPlay()
{
	Super::BeginPlay();
	if (Sold.Id.IsNone()) // otherwise the server has already sent it
	{
		Sold = FindSold();
	}
	Announce();
}

FArenaOffer UArenaPurchasableComponent::FindSold() const
{
	const AActor& Actor = *GetOwner();
	FArenaOffer Result = Offer;
	if (!Row.IsNull())
	{
		if (const FArenaOffer* Found = Row.GetRow<FArenaOffer>(TEXT("ArenaPurchasableComponent")))
		{
			Result = *Found;
			Result.Id = Result.Id.IsNone() ? Row.RowName : Result.Id;
		}
		else
		{
			UE_LOG(LogArenaEconomy, Error, TEXT("%s: there is no row '%s' of the type ArenaOffer"), *Actor.GetName(), *Row.RowName.ToString());
		}
	}
	if (Result.Id.IsNone())
	{
		const bool bSpawned = GetNetMode() != NM_Standalone && !Actor.IsNameStableForNetworking();
		UE_CLOG(bSpawned && !Actor.GetIsReplicated(), LogArenaEconomy, Error,
			TEXT("%s was spawned while playing and does not replicate, so it has another name on each machine. Turn on Replicates and spawn it on the server, or set Offer.Id."),
			*Actor.GetName());
		if (!(bSpawned && GetNetMode() == NM_Client))
		{
			Result.Id = ArenaEconomy::NameOfActor(Actor.GetPathName(), Actor.GetLevel() == GetWorld()->PersistentLevel);
		}
	}
	return Result;
}

void UArenaPurchasableComponent::OnRep_Sold()
{
	if (HasBegunPlay())
	{
		Announce();
	}
}

void UArenaPurchasableComponent::Announce()
{
	UArenaEconomySubsystem* Subsystem = UArenaEconomySubsystem::Get(this);
	if (Subsystem && !Sold.Id.IsNone())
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
