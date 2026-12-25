#include "ArenaPlayerComponent.h"

#include "ArenaEconomyComponent.h"
#include "ArenaEconomyConvert.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Controller.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerState.h"
#include "Net/UnrealNetwork.h"

#define LOCTEXT_NAMESPACE "ArenaEconomy"

UArenaPlayerComponent::UArenaPlayerComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
	SetIsReplicatedByDefault(true);
}

void UArenaPlayerComponent::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(UArenaPlayerComponent, Points);
	DOREPLIFETIME(UArenaPlayerComponent, Items);
	DOREPLIFETIME(UArenaPlayerComponent, Stats);
	DOREPLIFETIME_CONDITION(UArenaPlayerComponent, Quotes, COND_OwnerOnly);
	DOREPLIFETIME_CONDITION(UArenaPlayerComponent, LastRequest, COND_OwnerOnly);
}

void UArenaPlayerComponent::EndPlay(const EEndPlayReason::Type Reason)
{
	if (UArenaEconomyComponent* Arena = UArenaEconomyComponent::Get(this))
	{
		Arena->RemovePlayer(*this);
	}
	Super::EndPlay(Reason);
}

UArenaPlayerComponent* UArenaPlayerComponent::Get(const AActor* Player)
{
	const APlayerState* State = Cast<APlayerState>(Player);
	if (const APawn* Pawn = Cast<APawn>(Player))
	{
		State = Pawn->GetPlayerState();
	}
	else if (const AController* Controller = Cast<AController>(Player))
	{
		State = Controller->PlayerState;
	}
	return State ? State->FindComponentByClass<UArenaPlayerComponent>() : nullptr;
}

// ---------------------------------------------------------------- asking

bool UArenaPlayerComponent::Buy(FName Offer, int32 Offered)
{
	FArenaQuote Quote;
	if (Offered <= 0 && GetQuote(Offer, Quote))
	{
		Offered = FMath::Max(Quote.Remaining, 1); // 0 would mean any price
	}
	return Send(EArenaAsk::Buy, Offer, FMath::Max(Offered, 0));
}

bool UArenaPlayerComponent::Withdraw(FName Offer)
{
	return Send(EArenaAsk::Withdraw, Offer, 0);
}

bool UArenaPlayerComponent::PickUp(FName Box)
{
	return Send(EArenaAsk::PickUp, Box, 0);
}

bool UArenaPlayerComponent::IsWaitingFor(FName What) const
{
	for (const TPair<int32, FName>& Each : Waiting)
	{
		if (Each.Value == What)
		{
			return true;
		}
	}
	return false;
}

bool UArenaPlayerComponent::Send(EArenaAsk Ask, FName What, int32 Offered)
{
	if (What.IsNone() || IsWaitingFor(What))
	{
		return false;
	}
	if (GetOwner()->HasAuthority())
	{
		Decide(Ask, What, Offered, 0);
		return true;
	}
	const AController* Controller = Cast<AController>(GetOwner()->GetOwner());
	if (!Controller || !Controller->IsLocalController())
	{
		UE_LOG(LogArenaEconomy, Warning, TEXT("%s: a client can only ask for its own player"), *What.ToString());
		return false;
	}
	LastSent = FMath::Max(LastSent, LastRequest) + 1;
	Waiting.Add(LastSent, What);
	ServerAsk(Ask, What, Offered, LastSent);
	return true;
}

void UArenaPlayerComponent::ServerAsk_Implementation(EArenaAsk Ask, FName What, int32 Offered, int32 Request)
{
	Decide(Ask, What, Offered, Request > 0 ? Request : -1); // only the server itself may leave out the number
}

void UArenaPlayerComponent::Decide(EArenaAsk Ask, FName What, int32 Offered, int32 Request)
{
	FArenaResult Result;
	if (UArenaEconomyComponent* Arena = UArenaEconomyComponent::Get(this))
	{
		Result = Arena->Answer(*this, Ask, What, Offered, Request);
	}
	else
	{
		Result.Why = EArenaRefusal::UnknownPlayer;
	}
	Result.What = What;
	Result.Request = Request;
	const AController* Controller = Cast<AController>(GetOwner()->GetOwner());
	if (Controller && !Controller->IsLocalController())
	{
		ClientAnswer(Result);
	}
	else
	{
		ClientAnswer_Implementation(Result);
	}
}

void UArenaPlayerComponent::ClientAnswer_Implementation(const FArenaResult& Result)
{
	Waiting.Remove(Result.Request);
	OnAnswer.Broadcast(Result);
}

// ---------------------------------------------------------------- what is known

int32 UArenaPlayerComponent::GetItemCount(FName Item) const
{
	const FArenaItemState* Found = Items.FindByPredicate([Item](const FArenaItemState& Each) { return Each.Item == Item; });
	return Found ? Found->Count : 0;
}

int32 UArenaPlayerComponent::GetItemLevel(FName Item) const
{
	const FArenaItemState* Found = Items.FindByPredicate([Item](const FArenaItemState& Each) { return Each.Item == Item; });
	return Found ? Found->Level : 0;
}

double UArenaPlayerComponent::GetStat(FName Stat, double IfUnknown) const
{
	const FArenaStatState* Found = Stats.FindByPredicate([Stat](const FArenaStatState& Each) { return Each.Stat == Stat; });
	return Found ? Found->Value : IfUnknown;
}

bool UArenaPlayerComponent::GetQuote(FName Offer, FArenaQuote& Quote) const
{
	const FArenaQuote* Found = Quotes.FindByPredicate([Offer](const FArenaQuote& Each) { return Each.Offer == Offer; });
	if (Found)
	{
		Quote = *Found;
	}
	return Found != nullptr;
}

FText UArenaPlayerComponent::Describe(EArenaRefusal Why)
{
	switch (Why)
	{
	case EArenaRefusal::None: return FText::GetEmpty();
	case EArenaRefusal::UnknownPlayer: return LOCTEXT("UnknownPlayer", "You are not taking part");
	case EArenaRefusal::UnknownOffer: return LOCTEXT("UnknownOffer", "This is not for sale");
	case EArenaRefusal::BadRequest:
	case EArenaRefusal::StaleRequest:
	case EArenaRefusal::RequestReused: return LOCTEXT("BadRequest", "That did not work, try again");
	case EArenaRefusal::TooFast: return LOCTEXT("TooFast", "Not so fast");
	case EArenaRefusal::NotEnoughPoints: return LOCTEXT("NotEnoughPoints", "Not enough points");
	case EArenaRefusal::PriceChanged: return LOCTEXT("PriceChanged", "The price has changed");
	case EArenaRefusal::PriceInvalid: return LOCTEXT("PriceInvalid", "Not for sale now");
	case EArenaRefusal::ConditionNotMet: return LOCTEXT("ConditionNotMet", "Something else is needed first");
	case EArenaRefusal::SoldOut: return LOCTEXT("SoldOut", "Sold out");
	case EArenaRefusal::PlayerLimit: return LOCTEXT("PlayerLimit", "You cannot buy more of this");
	case EArenaRefusal::TeamLimit: return LOCTEXT("TeamLimit", "Your team cannot have more of this");
	case EArenaRefusal::CoolingDown: return LOCTEXT("CoolingDown", "Not ready yet");
	case EArenaRefusal::AlreadyOwned: return LOCTEXT("AlreadyOwned", "You already have this");
	case EArenaRefusal::SlotsFull: return LOCTEXT("SlotsFull", "You have no room for this");
	case EArenaRefusal::MissingItem: return LOCTEXT("MissingItem", "You are missing an item");
	case EArenaRefusal::NothingHeld: return LOCTEXT("NothingHeld", "Hold the item to upgrade");
	case EArenaRefusal::FullyUpgraded: return LOCTEXT("FullyUpgraded", "This cannot get any better");
	case EArenaRefusal::AlreadyOpen: return LOCTEXT("AlreadyOpen", "Already open");
	case EArenaRefusal::NothingToGain: return LOCTEXT("NothingToGain", "This would do nothing now");
	case EArenaRefusal::BoxBusy: return LOCTEXT("BoxBusy", "Someone else is using it");
	case EArenaRefusal::BoxMoving: return LOCTEXT("BoxMoving", "It is moving to another place");
	case EArenaRefusal::BoxEmpty: return LOCTEXT("BoxEmpty", "It has nothing for you");
	case EArenaRefusal::BoxNotReady: return LOCTEXT("BoxNotReady", "Not ready yet");
	case EArenaRefusal::NotYours: return LOCTEXT("NotYours", "This belongs to someone else");
	case EArenaRefusal::NothingThere: return LOCTEXT("NothingThere", "There is nothing to take");
	case EArenaRefusal::NothingPaid: return LOCTEXT("NothingPaid", "You have paid nothing yet");
	case EArenaRefusal::TooFar: return LOCTEXT("TooFar", "Too far away");
	case EArenaRefusal::GameRefused: return LOCTEXT("GameRefused", "Not now");
	}
	return FText::GetEmpty();
}

// ---------------------------------------------------------------- changes. The arena calls these on the server.

void UArenaPlayerComponent::OnRep_Points(int32 Before)
{
	OnPointsChanged.Broadcast(Points, Points - Before);
}

void UArenaPlayerComponent::OnRep_Items(const TArray<FArenaItemState>& Before)
{
	if (UArenaEconomyComponent* Arena = UArenaEconomyComponent::Get(this))
	{
		Arena->TellItemChanges(Cast<APlayerState>(GetOwner()), Before, Items);
	}
	OnItemsChanged.Broadcast();
}

void UArenaPlayerComponent::OnRep_Stats()
{
	OnItemsChanged.Broadcast();
}

void UArenaPlayerComponent::OnRep_Quotes()
{
	OnQuotesChanged.Broadcast();
}

#undef LOCTEXT_NAMESPACE
