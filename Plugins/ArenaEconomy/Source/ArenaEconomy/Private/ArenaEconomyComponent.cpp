#include "ArenaEconomyComponent.h"

#include "ArenaEconomyConvert.h"
#include "ArenaEconomyData.h"
#include "ArenaEconomySubsystem.h"
#include "ArenaPlayerComponent.h"
#include "ArenaPurchasableComponent.h"
#include "Engine/GameInstance.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"
#include "HAL/IConsoleManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/Paths.h"
#include "Net/UnrealNetwork.h"

namespace Eco = reuse::arenaeconomy;
using ArenaEconomy::FromCore;
using ArenaEconomy::NameFromCore;
using ArenaEconomy::ToCore;

static_assert(int(EArenaRefusal::GameRefused) == int(Eco::Refusal::GameRefused));
static_assert(int(EArenaBoxPhase::Moving) == int(Eco::BoxPhase::Moving));

namespace
{
template <class T> FName NameAt(const TArray<FName>& Names, T Index)
{
	return Names.IsValidIndex(int32(Index)) ? Names[int32(Index)] : FName();
}

/** Replaces a replicated array when it differs, and calls its RepNotify, which Unreal does only on clients. */
template <class T, class TNotify> bool Replace(TArray<T>& Current, const TArray<T>& Next, TNotify&& Notify)
{
	if (Current == Next)
	{
		return false;
	}
	const TArray<T> Before = Current;
	Current = Next;
	Notify(Before);
	return true;
}

void WriteReport(const TArray<FString>& Arguments, UWorld* World)
{
	UArenaEconomyComponent* Arena = UArenaEconomyComponent::Get(World);
	if (!Arena)
	{
		UE_LOG(LogArenaEconomy, Warning, TEXT("This world has no ArenaEconomyComponent"));
		return;
	}
	const auto Number = [&Arguments](int32 Index, int32 Default) { return Arguments.IsValidIndex(Index) ? FCString::Atoi(*Arguments[Index]) : Default; };
	const FString Report = Arena->MakeReport(Number(0, 4), Number(1, 30));
	const FString File = FPaths::ProjectSavedDir() / TEXT("ArenaEconomy/Report.txt");
	const bool bSaved = FFileHelper::SaveStringToFile(Report, *File);
	UE_LOG(LogArenaEconomy, Display, TEXT("%s\n%s %s"), *Report, bSaved ? TEXT("Written to") : TEXT("Could not write"), *File);
}

FAutoConsoleCommandWithWorldAndArgs ReportCommand(TEXT("ArenaEconomy.Report"),
	TEXT("Writes the state of the arena, everything that can never be bought or reached, and the balance to Saved/ArenaEconomy/Report.txt. Only on the server. Arguments: players (4), rounds (30)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&WriteReport));
}

// ---------------------------------------------------------------- setup

UArenaEconomyComponent::UArenaEconomyComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = false;
	PrimaryComponentTick.TickInterval = 0.1f;
	SetIsReplicatedByDefault(true);
}

UArenaEconomyComponent* UArenaEconomyComponent::Get(const UObject* WorldContext)
{
	const UArenaEconomySubsystem* Subsystem = UArenaEconomySubsystem::Get(WorldContext);
	return Subsystem ? Subsystem->Arena.Get() : nullptr;
}

void UArenaEconomyComponent::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(UArenaEconomyComponent, OpenDoors);
	DOREPLIFETIME(UArenaEconomyComponent, ReachedZones);
	DOREPLIFETIME(UArenaEconomyComponent, Variables);
	DOREPLIFETIME(UArenaEconomyComponent, Boxes);
	DOREPLIFETIME(UArenaEconomyComponent, Offers);
}

void UArenaEconomyComponent::BeginPlay()
{
	Super::BeginPlay();
	UArenaEconomySubsystem* Subsystem = UArenaEconomySubsystem::Get(this);
	if (!Subsystem || Subsystem->Arena.IsValid())
	{
		UE_LOG(LogArenaEconomy, Error, TEXT("%s: this world already has an ArenaEconomyComponent, or cannot have one"), *GetPathName());
		return;
	}
	bStarted = true;
	SetComponentTickEnabled(true); // the first news come with the first tick, when everything has begun play and listens
	if (!GetOwner()->HasAuthority())
	{
		Subsystem->SetArena(*this);
		return;
	}

	const FGuid Dice = FGuid::NewGuid();
	Economy = Eco::Economy(Seed != 0 ? uint64(Seed) : (uint64(Dice.A) << 32 | Dice.B));
	const UArenaEconomyData* Used = Data ? Data.Get() : GetDefault<UArenaEconomyData>();
	std::vector<std::string> Problems;
	if (!Economy.Configure(ToCore(*Used), Problems))
	{
		for (const std::string& Problem : Problems)
		{
			UE_LOG(LogArenaEconomy, Error, TEXT("%s: %s"), *Used->GetName(), *FromCore(Problem));
		}
		UE_LOG(LogArenaEconomy, Error, TEXT("%s is not used because of the problems above"), *Used->GetName());
		Problems.clear();
		Economy.Configure({}, Problems);
	}
	for (const FArenaOffer& Offer : Used->Offers)
	{
		if (Offer.bAnywhere)
		{
			SoldAnywhere.Add(Offer.Id);
		}
	}
	RefreshNames();
	bTelling = true;
	Subsystem->SetArena(*this);
}

void UArenaEconomyComponent::TellClient()
{
	bTelling = true;
	OnRep_OpenDoors({});
	OnRep_ReachedZones({});
	OnRep_Variables({});
	OnRep_Boxes({});
	OnRep_Offers({});
	const AGameStateBase* GameState = GetWorld()->GetGameState();
	for (int32 Index = 0; GameState && Index < GameState->PlayerArray.Num(); ++Index)
	{
		APlayerState* Player = GameState->PlayerArray[Index];
		if (const UArenaPlayerComponent* Component = UArenaPlayerComponent::Get(Player))
		{
			TellItemChanges(Player, {}, Component->Items);
		}
	}
}

void UArenaEconomyComponent::EndPlay(const EEndPlayReason::Type Reason)
{
	bStarted = bTelling = false;
	for (const TWeakObjectPtr<UArenaPlayerComponent>& Player : Players)
	{
		if (Player.IsValid())
		{
			Player->Number = INDEX_NONE; // free for the next arena
		}
	}
	if (UArenaEconomySubsystem* Subsystem = UArenaEconomySubsystem::Get(this))
	{
		Subsystem->RemoveArena(*this);
	}
	Super::EndPlay(Reason);
}

void UArenaEconomyComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	if (!bStarted)
	{
		return;
	}
	if (!GetOwner()->HasAuthority())
	{
		if (!bTelling)
		{
			TellClient(); // from now on, replication tells
		}
		SetComponentTickEnabled(IsOwnPlayerMissing(DeltaTime));
		return;
	}
	UseNewOffers();
	ReturnUnsoldParts();
	FindPlayers();
	Economy.Advance(Now());
	if (Economy.Revision() != Published || Now() >= QuotesUntil)
	{
		Publish();
	}
}

/** Whether a client still has to wait for the component with its own points. */
bool UArenaEconomyComponent::IsOwnPlayerMissing(float DeltaTime)
{
	const APlayerController* Controller = GetWorld()->GetFirstPlayerController();
	const APlayerState* Player = Controller ? Controller->PlayerState.Get() : nullptr;
	if (Player && (Player->IsOnlyASpectator() || UArenaPlayerComponent::Get(Player)))
	{
		return false;
	}
	Waited += DeltaTime;
	if (Waited < 10)
	{
		return true;
	}
	UE_LOG(LogArenaEconomy, Error, TEXT("The server has not given this player an ArenaPlayerComponent, so they can buy nothing. The log of the server may say why. ")
		TEXT("If it does not, create the component in the constructor of the player state, see README.md."));
	return false;
}

bool UArenaEconomyComponent::CanDecide(const TCHAR* Action)
{
	if (!bStarted || !GetOwner()->HasAuthority())
	{
		UE_LOG(LogArenaEconomy, Warning, TEXT("%s does nothing on a client or before BeginPlay"), Action);
		return false;
	}
	UseNewOffers();
	return true;
}

double UArenaEconomyComponent::Now() const
{
	return GetWorld()->GetTimeSeconds();
}

double UArenaEconomyComponent::GetServerTime() const
{
	const AGameStateBase* GameState = GetWorld() ? GetWorld()->GetGameState() : nullptr;
	return GameState ? GameState->GetServerWorldTimeSeconds() : GetWorld() ? Now() : 0;
}

// ---------------------------------------------------------------- what is sold

const FArenaOffer* UArenaEconomyComponent::FindOffer(FName Offer) const
{
	return Data ? Data->Offers.FindByPredicate([Offer](const FArenaOffer& Each) { return Each.Id == Offer; }) : nullptr;
}

void UArenaEconomyComponent::AddOffer(const FArenaOffer& Offer, const AActor* From)
{
	if (GetOwner()->HasAuthority())
	{
		FNewOffer& New = NewOffers.AddDefaulted_GetRef();
		New.Offer = ToCore(Offer);
		New.From = From->GetName();
		if (Offer.bAnywhere)
		{
			SoldAnywhere.Add(Offer.Id);
		}
	}
}

void UArenaEconomyComponent::UseNewOffers()
{
	if (NewOffers.IsEmpty() || bPublishing)
	{
		return;
	}
	TArray<FNewOffer> Adding;
	for (const FNewOffer& New : NewOffers)
	{
		const FName Id = NameFromCore(New.Offer.Id);
		if (const Eco::OfferDef* Known = OffersOfActors.Find(Id))
		{
			if (!(*Known == New.Offer))
			{
				UE_LOG(LogArenaEconomy, Error, TEXT("%s sells '%s' with other settings than another actor. Give it another Id, or use one data table row for both."), *New.From, *Id.ToString());
			}
			continue;
		}
		if (OfferNames.Contains(Id))
		{
			UE_LOG(LogArenaEconomy, Error, TEXT("%s sells '%s', which is also in the data of the arena. The data is used."), *New.From, *Id.ToString());
			continue;
		}
		OffersOfActors.Add(Id, New.Offer);
		Adding.Add(New);
	}
	NewOffers.Reset();
	if (Adding.IsEmpty())
	{
		return;
	}

	Eco::Definition All;
	for (const FNewOffer& New : Adding)
	{
		All.Offers.push_back(New.Offer);
	}
	std::vector<std::string> Problems;
	const bool bAllGood = Economy.Extend(All, Problems);

	// Otherwise add those that work, in any order: one can mention what another gives, also what comes with a level that is loaded later.
	const auto AddAlone = [this, &Problems](const FNewOffer& New)
	{
		Eco::Definition One;
		One.Offers.push_back(New.Offer);
		Problems.clear();
		return Economy.Extend(One, Problems);
	};
	TArray<FNewOffer> NewlyBad = bAllGood ? TArray<FNewOffer>() : Adding;
	for (bool bAdded = true; bAdded;)
	{
		bAdded = NewlyBad.RemoveAll(AddAlone) > 0;
		bAdded |= BadOffers.RemoveAll(AddAlone) > 0;
	}
	for (const FNewOffer& Bad : NewlyBad)
	{
		AddAlone(Bad);
		for (const std::string& Problem : Problems)
		{
			UE_LOG(LogArenaEconomy, Error, TEXT("%s sells nothing: %s"), *Bad.From, *FromCore(Problem));
		}
	}
	BadOffers.Append(NewlyBad);
	RefreshNames();
}

void UArenaEconomyComponent::SellerLeft(FName Offer)
{
	if (bStarted && GetOwner()->HasAuthority())
	{
		LostSellers.Add(Offer); // for the next tick: another actor can take its place, and there is none when the world ends
	}
}

/** What was paid together for something that nobody can complete any more goes back. */
void UArenaEconomyComponent::ReturnUnsoldParts()
{
	const TSet<FName> Lost = MoveTemp(LostSellers);
	LostSellers.Reset();
	for (const FName& Offer : Lost)
	{
		const bool bSold = SoldAnywhere.Contains(Offer) || UArenaEconomySubsystem::Get(this)->Purchasables.ContainsByPredicate(
			[Offer](const TWeakObjectPtr<UArenaPurchasableComponent>& Each) { return Each.IsValid() && Each->GetOffer().Id == Offer; });
		if (!bSold)
		{
			Economy.ReturnShared(OfferNames.Find(Offer), Now());
		}
	}
}

void UArenaEconomyComponent::RefreshNames()
{
	const auto Copy = [](TArray<FName>& To, const auto& From)
	{
		To.Reset();
		for (const auto& Each : From)
		{
			To.Add(NameFromCore(Each.Id));
		}
	};
	const Eco::Definition& Source = Economy.GetRules().Source();
	Copy(ItemNames, Source.Items);
	Copy(DoorNames, Source.Doors);
	Copy(ZoneNames, Source.Zones);
	Copy(VariableNames, Source.Variables);
	Copy(StatNames, Source.Stats);
	Copy(OfferNames, Source.Offers);
	Copy(BoxNames, Source.Boxes);
	if (OfferNames.Num() > MostQuotes && !bToldTooMany)
	{
		bToldTooMany = true;
		UE_LOG(LogArenaEconomy, Error, TEXT("There are more than %d offers. Players see no price for the others."), MostQuotes);
	}
}

// ---------------------------------------------------------------- players

void UArenaEconomyComponent::FindPlayers()
{
	const AGameStateBase* GameState = GetWorld()->GetGameState();
	for (int32 Index = 0; GameState && Index < GameState->PlayerArray.Num(); ++Index)
	{
		APlayerState* Player = GameState->PlayerArray[Index];
		if (IsValid(Player) && !Player->IsOnlyASpectator() && !Player->IsInactive() && (bIncludeBots || !Player->IsABot()))
		{
			AddPlayer(Player);
		}
	}
}

UArenaPlayerComponent* UArenaEconomyComponent::AddPlayer(APlayerState* Player)
{
	if (!IsValid(Player) || !bStarted || !GetOwner()->HasAuthority())
	{
		return nullptr;
	}
	UArenaPlayerComponent* Component = Player->FindComponentByClass<UArenaPlayerComponent>();
	if (Component && (Component->Number != INDEX_NONE || Component->bReplaced))
	{
		return Component->bReplaced ? nullptr : Component;
	}
	if (!Component)
	{
		Component = NewObject<UArenaPlayerComponent>(Player);
		Component->RegisterComponent();
	}

	std::string Key = ToCore(GetPlayerKey(Player));
	Component->bGuest = Key.empty();
	if (Component->bGuest)
	{
		Key = "guest-" + ToCore(FGuid::NewGuid().ToString()); // that nobody ever has again
	}
	UArenaPlayerComponent* Before = FindByKey(Key);
	if (Before)
	{
		// They are back before their old connection has timed out. Two connections must never share one wallet.
		RemovePlayer(*Before);
		Before->bReplaced = true;
	}
	const int32 Number = Economy.AddPlayer(Key, Now());
	if (Number < 0)
	{
		UE_CLOG(!bToldFull, LogArenaEconomy, Error, TEXT("%s cannot take part. Raise RememberedPlayers, or return a key of at most 256 bytes."), *Player->GetPlayerName());
		bToldFull = true;
		return nullptr;
	}
	Component->Number = Number;
	if (Number >= Players.Num())
	{
		Players.SetNum(Number + 1);
	}
	Players[Number] = Component;
	if (Before)
	{
		Show(*Before, 0, {}, {}, {});
	}
	Publish();
	return Component;
}

void UArenaEconomyComponent::RemovePlayer(UArenaPlayerComponent& Player)
{
	if (bStarted && Player.Number != INDEX_NONE)
	{
		Economy.RemovePlayer(Player.Number, Now(), Player.bGuest);
		Players[Player.Number].Reset();
	}
	Player.Number = INDEX_NONE;
}

FString UArenaEconomyComponent::GetPlayerKey_Implementation(APlayerState* Player)
{
	if (!Player || Player->GetUniqueId().IsValid())
	{
		return Player ? Player->GetUniqueId().ToString() : FString();
	}
	const APlayerController* Controller = Player->GetPlayerController();
	ULocalPlayer* Local = Controller ? Controller->GetLocalPlayer() : nullptr;
	const UGameInstance* Game = GetWorld()->GetGameInstance();
	const int32 Index = Local && Game ? Game->GetLocalPlayers().Find(Local) : INDEX_NONE;
	return Index != INDEX_NONE ? FString::Printf(TEXT("local-%d"), Index) : FString();
}

UArenaPlayerComponent* UArenaEconomyComponent::FindByKey(const std::string& Key) const
{
	for (const TWeakObjectPtr<UArenaPlayerComponent>& Each : Players)
	{
		if (Each.IsValid() && Each->Number != INDEX_NONE && Economy.GetKey(Each->Number) == Key)
		{
			return Each.Get();
		}
	}
	return nullptr;
}

int32 UArenaEconomyComponent::NumberOf(const AActor* Player) const
{
	const UArenaPlayerComponent* Component = UArenaPlayerComponent::Get(Player);
	return Component ? Component->Number : INDEX_NONE;
}

// ---------------------------------------------------------------- what players ask for

bool UArenaEconomyComponent::MayBuy_Implementation(APlayerState* Player, FName OfferOrBox, AActor* Seller)
{
	return true;
}

/** What is an offer, or a box for a pick up. */
bool UArenaEconomyComponent::FindSeller(const AActor* Pawn, EArenaAsk Ask, FName What, AActor*& Seller) const
{
	const bool bBox = Ask == EArenaAsk::PickUp;
	for (const FName& Offer : SoldAnywhere)
	{
		const int32 Index = bBox ? OfferNames.Find(Offer) : INDEX_NONE;
		if (Index != INDEX_NONE ? NameAt(BoxNames, Economy.GetRules().Offers[std::size_t(Index)].Box) == What : !bBox && Offer == What)
		{
			return true;
		}
	}
	const UArenaEconomySubsystem* Subsystem = UArenaEconomySubsystem::Get(this);
	for (const TWeakObjectPtr<UArenaPurchasableComponent>& Each : Subsystem->Purchasables)
	{
		const UArenaPurchasableComponent* Purchasable = Each.Get();
		if (Purchasable && (bBox ? Purchasable->GetTarget(EArenaEffect::RollBox) : Purchasable->GetOffer().Id) == What && Purchasable->IsSelling() && Purchasable->IsInReach(Pawn, ExtraReach))
		{
			Seller = Purchasable->GetOwner();
			return true;
		}
	}
	return false;
}

FArenaResult UArenaEconomyComponent::Answer(UArenaPlayerComponent& Player, EArenaAsk Ask, FName What, int32 Offered, int32 Request)
{
	FArenaResult Refused;
	const int32 Who = Player.Number;
	if (!CanDecide(TEXT("A request")) || !Economy.IsActive(Who))
	{
		Refused.Why = EArenaRefusal::UnknownPlayer;
		return Refused;
	}
	if (Request < 0 || Offered < 0 || Ask > EArenaAsk::PickUp)
	{
		Refused.Why = EArenaRefusal::BadRequest;
		return Refused;
	}

	APlayerState* State = Cast<APlayerState>(Player.GetOwner());
	const int32 Index = (Ask == EArenaAsk::PickUp ? BoxNames : OfferNames).Find(What);
	const uint32 Number = uint32(Request); // 0 is the server itself
	const bool bRepeated = Economy.IsRepeat(Who, Number);
	Eco::Refusal Why = Eco::Refusal::None;
	AActor* Seller = nullptr;
	if (Number != 0 && !bRepeated && !Economy.AllowRequest(Who, Now()))
	{
		Why = Eco::Refusal::TooFast;
	}
	else if (Index == INDEX_NONE)
	{
		Why = Eco::Refusal::UnknownOffer;
	}
	else if (Ask != EArenaAsk::Withdraw && !bRepeated)
	{
		Why = !State || !FindSeller(State->GetPawn(), Ask, What, Seller) ? Eco::Refusal::TooFar :
			!MayBuy(State, What, Seller) ? Eco::Refusal::GameRefused : Eco::Refusal::None;
	}
	const Eco::Outcome Outcome = Why != Eco::Refusal::None ? Economy.Refuse(Who, Number, Why) :
		Ask == EArenaAsk::Buy ? Economy.Purchase(Who, Index, Offered, Number, Now()) :
		Ask == EArenaAsk::Withdraw ? Economy.Withdraw(Who, Index, Number, Now()) : Economy.PickUp(Who, Index, Number, Now());
	Player.LastRequest = int32(Economy.LastRequest(Who));
	if (Economy.Revision() != Published) // refusals must stay cheap, because anyone can cause them
	{
		Publish();
	}
	return ToResult(Outcome);
}

FArenaResult UArenaEconomyComponent::ToResult(const Eco::Outcome& Outcome) const
{
	FArenaResult Result;
	Result.Why = EArenaRefusal(Outcome.Why);
	Result.Price = int32(Outcome.Price);
	Result.Paid = int32(Outcome.Paid);
	Result.Purchase = int64(Outcome.Purchase);
	Result.BoxItem = NameAt(ItemNames, Outcome.BoxItem);
	Result.bBoxLeft = Outcome.bBoxLeft;
	return Result;
}

// ---------------------------------------------------------------- what the game reports and changes

void UArenaEconomyComponent::StartRound(int32 Round)
{
	if (CanDecide(TEXT("StartRound")))
	{
		Economy.StartRound(FMath::Max(Round, 1), Now());
		Publish();
	}
}

uint64 UArenaEconomyComponent::TargetOf(const AActor* Actor)
{
	if (!Actor)
	{
		return 0;
	}
	if (Targets.Num() >= CleanTargetsAt)
	{
		for (auto Each = Targets.CreateIterator(); Each; ++Each)
		{
			if (!Each.Key().ResolveObjectPtr())
			{
				Each.RemoveCurrent();
			}
		}
		CleanTargetsAt = FMath::Max(1024, 2 * Targets.Num());
	}
	uint64& Target = Targets.FindOrAdd(TObjectKey<AActor>(Actor));
	Target = Target != 0 ? Target : ++LastTarget;
	return Target;
}

// Hits come in large numbers, so what they pay is published by the next tick.

int32 UArenaEconomyComponent::ReportHit(const AActor* Player, const AActor* Enemy, float Damage, FName Tag)
{
	return CanDecide(TEXT("ReportHit")) ? int32(Economy.ReportHit(NumberOf(Player), TargetOf(Enemy), Damage, ToCore(Tag), Now())) : 0;
}

int32 UArenaEconomyComponent::ReportKill(const AActor* Player, const AActor* Enemy, FName Tag)
{
	return CanDecide(TEXT("ReportKill")) ? int32(Economy.ReportKill(NumberOf(Player), TargetOf(Enemy), ToCore(Tag), Now())) : 0;
}

int32 UArenaEconomyComponent::Earn(const AActor* Player, FName Earning, const AActor* Target)
{
	if (!CanDecide(TEXT("Earn")))
	{
		return 0;
	}
	const int32 Rule = Economy.GetRules().FindEarning(ToCore(Earning));
	UE_CLOG(Rule < 0, LogArenaEconomy, Error, TEXT("There is no earning rule '%s'"), *Earning.ToString());
	return int32(Economy.Earn(NumberOf(Player), Rule, TargetOf(Target), Now()));
}

void UArenaEconomyComponent::ForgetEnemy(const AActor* Enemy)
{
	uint64 Target = 0;
	if (CanDecide(TEXT("ForgetEnemy")) && Targets.RemoveAndCopyValue(TObjectKey<AActor>(Enemy), Target))
	{
		Economy.ForgetTarget(Target);
	}
}

bool UArenaEconomyComponent::SetHeldItem(const AActor* Player, FName Item)
{
	if (!CanDecide(TEXT("SetHeldItem")) || !Economy.SetHeld(NumberOf(Player), Item.IsNone() ? -1 : ItemNames.Find(Item)))
	{
		return false;
	}
	Publish();
	return true;
}

int32 UArenaEconomyComponent::GivePoints(const AActor* Player, int32 Points, FName Reason)
{
	if (!CanDecide(TEXT("GivePoints")))
	{
		return 0;
	}
	const int32 Given = int32(Economy.GivePoints(NumberOf(Player), Points, ToCore(Reason), Now()));
	Publish();
	return Given;
}

int32 UArenaEconomyComponent::TakePoints(const AActor* Player, int32 Points, FName Reason)
{
	if (!CanDecide(TEXT("TakePoints")))
	{
		return 0;
	}
	const int32 Taken = int32(Economy.TakePoints(NumberOf(Player), Points, ToCore(Reason), Now()));
	Publish();
	return Taken;
}

EArenaRefusal UArenaEconomyComponent::GiveItem(const AActor* Player, FName Item, int32 Count)
{
	if (!CanDecide(TEXT("GiveItem")))
	{
		return EArenaRefusal::GameRefused;
	}
	const Eco::Refusal Why = Economy.GiveItem(NumberOf(Player), ItemNames.Find(Item), Count, Now());
	Publish();
	return EArenaRefusal(Why);
}

EArenaRefusal UArenaEconomyComponent::TakeItem(const AActor* Player, FName Item, int32 Count)
{
	if (!CanDecide(TEXT("TakeItem")))
	{
		return EArenaRefusal::GameRefused;
	}
	const Eco::Refusal Why = Economy.TakeItem(NumberOf(Player), ItemNames.Find(Item), Count, Now());
	Publish();
	return EArenaRefusal(Why);
}

FArenaResult UArenaEconomyComponent::Purchase(const AActor* Player, FName Offer, int32 Points)
{
	FArenaResult Result;
	Result.Why = EArenaRefusal::GameRefused;
	if (CanDecide(TEXT("Purchase")))
	{
		Result = ToResult(Economy.Purchase(NumberOf(Player), OfferNames.Find(Offer), FMath::Max(Points, 0), 0, Now()));
		Publish();
	}
	Result.What = Offer;
	return Result;
}

int32 UArenaEconomyComponent::Refund(int64 PurchaseId)
{
	if (!CanDecide(TEXT("Refund")) || PurchaseId <= 0)
	{
		return 0;
	}
	const int32 Returned = int32(Economy.Refund(uint64(PurchaseId), Now()));
	Publish();
	return Returned;
}

bool UArenaEconomyComponent::OpenDoor(FName Door)
{
	const bool bOpened = CanDecide(TEXT("OpenDoor")) && Economy.OpenDoor(DoorNames.Find(Door), Now());
	if (bOpened)
	{
		Publish();
	}
	return bOpened;
}

bool UArenaEconomyComponent::SetVariable(FName Variable, double Value)
{
	const bool bChanged = CanDecide(TEXT("SetVariable")) && Economy.SetVariable(VariableNames.Find(Variable), Value, Now());
	if (bChanged)
	{
		Publish();
	}
	return bChanged;
}

TArray<uint8> UArenaEconomyComponent::Save()
{
	if (!CanDecide(TEXT("Save")))
	{
		return {};
	}
	const std::vector<std::uint8_t> Bytes = Economy.Save();
	return TArray<uint8>(Bytes.data(), int32(Bytes.size()));
}

bool UArenaEconomyComponent::Load(const TArray<uint8>& Bytes)
{
	if (!CanDecide(TEXT("Load")))
	{
		return false;
	}
	std::vector<std::string> Notes;
	const bool bLoaded = Economy.Restore(std::vector<std::uint8_t>(Bytes.GetData(), Bytes.GetData() + Bytes.Num()), Now(), Notes);
	for (const std::string& Note : Notes)
	{
		UE_LOG(LogArenaEconomy, Warning, TEXT("Load: %s"), *FromCore(Note));
	}
	Publish();
	return bLoaded;
}

TArray<FArenaOdds> UArenaEconomyComponent::GetOdds(const AActor* Player, FName Box, double& MoveChance)
{
	TArray<FArenaOdds> Result;
	MoveChance = 0;
	if (CanDecide(TEXT("GetOdds")))
	{
		const Eco::BoxOdds Odds = Economy.GetOdds(NumberOf(Player), BoxNames.Find(Box));
		MoveChance = Odds.MoveChance;
		for (const Eco::BoxOdds::Entry& Entry : Odds.Entries)
		{
			FArenaOdds& New = Result.AddDefaulted_GetRef();
			New.Item = NameAt(ItemNames, Entry.Item);
			New.Chance = Odds.Total > 0 ? double(Entry.Weight) / double(Odds.Total) : 0;
		}
	}
	return Result;
}

FString UArenaEconomyComponent::MakeReport(int32 NumPlayers, int32 Rounds)
{
	if (!CanDecide(TEXT("MakeReport")))
	{
		return TEXT("Only the server can make a report.");
	}
	FString Text = FString::Printf(TEXT("NOW\nround %d, %d open doors, %d reached zones\n"), Economy.GetState().Round, OpenDoors.Num(), ReachedZones.Num());
	for (const TWeakObjectPtr<UArenaPlayerComponent>& Each : Players)
	{
		if (const UArenaPlayerComponent* Player = Each.Get())
		{
			const APlayerState* State = Cast<APlayerState>(Player->GetOwner());
			Text += FString::Printf(TEXT("%s: %d points"), State ? *State->GetPlayerName() : TEXT("?"), Player->Points);
			for (const FArenaItemState& Item : Player->Items)
			{
				Text += FString::Printf(TEXT(", %s x%d level %d"), *Item.Item.ToString(), Item.Count, Item.Level);
			}
			Text += TEXT("\n");
			for (const FArenaQuote& Quote : Player->Quotes)
			{
				Text += FString::Printf(TEXT("  %s costs %d: %s\n"), *Quote.Offer.ToString(), Quote.Remaining, *FromCore(std::string(Eco::ToText(Eco::Refusal(Quote.Why)))));
			}
		}
	}
	Text += TEXT("\nLAST CHANGES OF POINTS (time, player, change, points afterwards, set aside for shared offers, why)\n");
	const Eco::Ledger& Ledger = Economy.GetLedger();
	const uint64 Last = Ledger.LastId();
	for (uint64 Id = Last > 50 ? Last - 50 + 1 : 1; Id <= Last; ++Id)
	{
		if (const Eco::Transaction* Each = Ledger.Find(Id))
		{
			const APlayerState* State = Players.IsValidIndex(Each->Account) && Players[Each->Account].IsValid() ? Cast<APlayerState>(Players[Each->Account]->GetOwner()) : nullptr;
			Text += FString::Printf(TEXT("%.1f\t%s\t%d\t%d\t%d\t%s\n"), Each->Time, State ? *State->GetPlayerName() : TEXT("?"), int32(Each->Change), int32(Each->Balance),
				int32(Each->HeldChange), *FromCore(std::string(Ledger.SourceName(Each->Source))));
		}
	}
	return Text + TEXT("\n") + ArenaEconomy::MakeReport(Economy.GetRules().Source(), NumPlayers, Rounds);
}

// ---------------------------------------------------------------- what everyone sees

void UArenaEconomyComponent::Publish()
{
	if (bPublishing)
	{
		return; // called by something that was just told about a change. The loop below goes on with it.
	}
	bPublishing = true;
	// A handler that always changes something again gets its next turn with the next tick.
	for (int32 Pass = 0; Pass < 16 && (Pass == 0 || Economy.Revision() != Published); ++Pass)
	{
		Published = Economy.Revision();
		Eco::Events Events = MoveTemp(Happened); // keeps its memory
		Economy.TakeEvents(Events);
		PublishArena();
		QuotesUntil = TNumericLimits<double>::Max();
		for (int32 Number = 0; Number < Players.Num(); ++Number)
		{
			PublishPlayer(Number);
		}
		for (const Eco::Event& Event : Events)
		{
			const UArenaPlayerComponent* Player = Players.IsValidIndex(Event.Player) ? Players[Event.Player].Get() : nullptr;
			APlayerState* State = Player ? Cast<APlayerState>(Player->GetOwner()) : nullptr;
			if (State && Event.Kind == Eco::EventKind::ItemRefilled)
			{
				OnItemChanged.Broadcast(State, NameAt(ItemNames, Event.Index), EArenaItemChange::Refilled, Event.Amount);
			}
			else if (State && Event.Kind == Eco::EventKind::OfferBought)
			{
				OnPurchased.Broadcast(State, NameAt(OfferNames, Event.Index), Event.Amount);
			}
		}
		Happened = MoveTemp(Events);
	}
	bPublishing = false;
}

void UArenaEconomyComponent::PublishArena()
{
	const Eco::World& World = Economy.GetState();
	const Eco::Definition& Source = Economy.GetRules().Source();
	TArray<FName> NewDoors, NewZones;
	TArray<FArenaVariableState> NewVariables;
	TArray<FArenaBoxState> NewBoxes;
	TArray<FArenaOfferState> NewStates;
	for (int32 Index = 0; Index < DoorNames.Num(); ++Index)
	{
		if (World.Open[std::size_t(Index)])
		{
			NewDoors.Add(DoorNames[Index]);
		}
	}
	for (int32 Index = 0; Index < ZoneNames.Num(); ++Index)
	{
		if (World.Reached[std::size_t(Index)])
		{
			NewZones.Add(ZoneNames[Index]);
		}
	}
	for (int32 Index = 0; Index < VariableNames.Num(); ++Index)
	{
		FArenaVariableState& State = NewVariables.AddDefaulted_GetRef();
		State.Variable = VariableNames[Index];
		State.Value = World.Variables[std::size_t(Index)];
		State.EndsAt = World.VariableUntil[std::size_t(Index)];
	}
	for (int32 Index = 0; Index < BoxNames.Num(); ++Index)
	{
		const Eco::BoxState& From = Economy.GetBox(Index);
		const std::vector<Eco::BoxPlaceDef>& Places = Source.Boxes[std::size_t(Index)].Places;
		const auto PlaceName = [&Places](std::int32_t Place) { return std::size_t(Place) < Places.size() ? NameFromCore(Places[std::size_t(Place)].Id) : FName(); };
		const UArenaPlayerComponent* Owner = Players.IsValidIndex(From.Owner) ? Players[From.Owner].Get() : nullptr;
		FArenaBoxState& State = NewBoxes.AddDefaulted_GetRef();
		State.Box = BoxNames[Index];
		State.Phase = EArenaBoxPhase(From.Phase);
		State.Place = PlaceName(From.Place);
		State.NextPlace = PlaceName(From.NextPlace);
		State.Item = NameAt(ItemNames, From.Item);
		State.Player = Owner ? Cast<APlayerState>(Owner->GetOwner()) : nullptr;
		State.TakeFrom = From.TakeFrom;
		State.TeamFrom = From.TeamFrom;
		State.EndsAt = From.EndsAt;
	}
	for (int32 Index = 0; Index < OfferNames.Num(); ++Index)
	{
		const Eco::OfferDef& Offer = Source.Offers[std::size_t(Index)];
		if (Offer.Stock > 0 || Offer.bShared)
		{
			FArenaOfferState& State = NewStates.AddDefaulted_GetRef();
			State.Offer = OfferNames[Index];
			State.Stock = Offer.Stock > 0 ? FMath::Max(int32(World.Stock[std::size_t(Index)]), 0) : -1;
			State.Paid = int32(Economy.GetShared(Index).Paid());
		}
	}

	bool bChanged = Replace(OpenDoors, NewDoors, [this](const TArray<FName>& Before) { OnRep_OpenDoors(Before); });
	bChanged |= Replace(ReachedZones, NewZones, [this](const TArray<FName>& Before) { OnRep_ReachedZones(Before); });
	bChanged |= Replace(Variables, NewVariables, [this](const TArray<FArenaVariableState>& Before) { OnRep_Variables(Before); });
	bChanged |= Replace(Boxes, NewBoxes, [this](const TArray<FArenaBoxState>& Before) { OnRep_Boxes(Before); });
	bChanged |= Replace(Offers, NewStates, [this](const TArray<FArenaOfferState>& Before) { OnRep_Offers(Before); });
	if (bChanged)
	{
		GetOwner()->ForceNetUpdate();
	}
}

void UArenaEconomyComponent::PublishPlayer(int32 Number)
{
	UArenaPlayerComponent* Player = Players[Number].Get();
	if (!Player || !Economy.IsActive(Number))
	{
		return;
	}
	const Eco::Buyer& Buyer = Economy.GetBuyer(Number);
	TArray<FArenaItemState> NewItems;
	TArray<FArenaStatState> NewStats;
	TArray<FArenaQuote> NewQuotes;
	for (int32 Index = 0; Index < ItemNames.Num(); ++Index)
	{
		if (const Eco::Holding& Has = Buyer.Items[std::size_t(Index)]; Has.Count > 0)
		{
			FArenaItemState& State = NewItems.AddDefaulted_GetRef();
			State.Item = ItemNames[Index];
			State.Count = Has.Count;
			State.Level = Has.Level;
		}
	}
	for (int32 Index = 0; Index < StatNames.Num(); ++Index)
	{
		FArenaStatState& State = NewStats.AddDefaulted_GetRef();
		State.Stat = StatNames[Index];
		State.Value = Economy.GetRules().Stat(Buyer, Index);
	}
	const double Time = Now();
	const int32 NumQuotes = FMath::Min(OfferNames.Num(), MostQuotes);
	NewQuotes.Reserve(NumQuotes);
	for (int32 Index = 0; Index < NumQuotes; ++Index)
	{
		const Eco::Quote From = Economy.GetQuote(Number, Index, Time);
		FArenaQuote& Quote = NewQuotes.AddDefaulted_GetRef();
		Quote.Offer = OfferNames[Index];
		Quote.Why = EArenaRefusal(From.Why);
		Quote.Price = int32(From.Price);
		Quote.Remaining = int32(From.Remaining);
		Quote.ReadyAt = From.ReadyAt;
		QuotesUntil = From.ReadyAt > Time ? FMath::Min(QuotesUntil, From.ReadyAt) : QuotesUntil;
	}
	Player->LastRequest = int32(Economy.LastRequest(Number));
	Show(*Player, int32(Economy.GetLedger().Balance(Number)), NewItems, NewStats, NewQuotes);
}

void UArenaEconomyComponent::Show(UArenaPlayerComponent& Player, int32 Points, const TArray<FArenaItemState>& Items, const TArray<FArenaStatState>& Stats, const TArray<FArenaQuote>& Quotes)
{
	// Everything is in place before anyone is told about any of it.
	const int32 PointsBefore = Player.Points;
	const TArray<FArenaItemState> ItemsBefore = Player.Items;
	const bool bPoints = Points != PointsBefore, bItems = !(Items == ItemsBefore), bStats = !(Player.Stats == Stats), bQuotes = !(Player.Quotes == Quotes);
	Player.Points = Points;
	Player.Items = Items;
	Player.Stats = Stats;
	Player.Quotes = Quotes;
	if (bPoints || bItems || bStats || bQuotes)
	{
		Player.GetOwner()->ForceNetUpdate(); // a player state is only sent once a second otherwise
	}
	if (bPoints)
	{
		Player.OnRep_Points(PointsBefore);
	}
	if (bItems)
	{
		Player.OnRep_Items(ItemsBefore);
	}
	else if (bStats)
	{
		Player.OnRep_Stats();
	}
	if (bQuotes)
	{
		Player.OnRep_Quotes();
	}
}

void UArenaEconomyComponent::TellItemChanges(APlayerState* Player, const TArray<FArenaItemState>& Before, const TArray<FArenaItemState>& After)
{
	if (!bTelling)
	{
		return;
	}
	const auto Find = [](const TArray<FArenaItemState>& In, FName Item)
	{
		const FArenaItemState* Found = In.FindByPredicate([Item](const FArenaItemState& Each) { return Each.Item == Item; });
		FArenaItemState None;
		return Found ? *Found : None;
	};
	// What is lost comes first, to make room for what replaces it.
	for (const FArenaItemState& Old : Before)
	{
		if (const int32 Lost = Old.Count - Find(After, Old.Item).Count; Lost > 0)
		{
			OnItemChanged.Broadcast(Player, Old.Item, EArenaItemChange::Removed, Lost);
		}
	}
	for (const FArenaItemState& New : After)
	{
		const FArenaItemState Old = Find(Before, New.Item);
		if (New.Count > Old.Count)
		{
			OnItemChanged.Broadcast(Player, New.Item, EArenaItemChange::Given, New.Count - Old.Count);
		}
		if (New.Level != Old.Level)
		{
			OnItemChanged.Broadcast(Player, New.Item, EArenaItemChange::LevelChanged, New.Level);
		}
	}
}

double UArenaEconomyComponent::GetVariable(FName Variable) const
{
	const FArenaVariableState* Found = Variables.FindByPredicate([Variable](const FArenaVariableState& Each) { return Each.Variable == Variable; });
	return Found ? Found->Value : 0;
}

bool UArenaEconomyComponent::GetBox(FName Box, FArenaBoxState& State) const
{
	const FArenaBoxState* Found = Boxes.FindByPredicate([Box](const FArenaBoxState& Each) { return Each.Box == Box; });
	State = Found ? *Found : FArenaBoxState();
	return Found != nullptr;
}

bool UArenaEconomyComponent::GetOfferState(FName Offer, FArenaOfferState& State) const
{
	const FArenaOfferState* Found = Offers.FindByPredicate([Offer](const FArenaOfferState& Each) { return Each.Offer == Offer; });
	State = Found ? *Found : FArenaOfferState();
	return Found != nullptr;
}

void UArenaEconomyComponent::OnRep_OpenDoors(const TArray<FName>& Before)
{
	if (!bTelling)
	{
		return;
	}
	if (const UArenaEconomySubsystem* Subsystem = UArenaEconomySubsystem::Get(this))
	{
		const TArray<TWeakObjectPtr<UArenaPurchasableComponent>> All = Subsystem->Purchasables; // a handler can destroy some
		for (const TWeakObjectPtr<UArenaPurchasableComponent>& Each : All)
		{
			if (UArenaPurchasableComponent* Purchasable = Each.Get())
			{
				Purchasable->Refresh();
			}
		}
	}
	const TArray<FName> After = OpenDoors;
	for (const FName& Door : Before)
	{
		if (!After.Contains(Door))
		{
			OnDoorChanged.Broadcast(Door, false);
		}
	}
	for (const FName& Door : After)
	{
		if (!Before.Contains(Door))
		{
			OnDoorChanged.Broadcast(Door, true);
		}
	}
}

void UArenaEconomyComponent::OnRep_ReachedZones(const TArray<FName>& Before)
{
	const TArray<FName> After = ReachedZones;
	for (int32 Index = 0; bTelling && Index < After.Num(); ++Index)
	{
		if (!Before.Contains(After[Index]))
		{
			OnZoneReached.Broadcast(After[Index]);
		}
	}
}

void UArenaEconomyComponent::OnRep_Variables(const TArray<FArenaVariableState>& Before)
{
	const TArray<FArenaVariableState> After = Variables;
	for (int32 Index = 0; bTelling && Index < After.Num(); ++Index)
	{
		if (!Before.Contains(After[Index]))
		{
			OnVariableChanged.Broadcast(After[Index].Variable, After[Index].Value);
		}
	}
}

void UArenaEconomyComponent::OnRep_Boxes(const TArray<FArenaBoxState>& Before)
{
	const TArray<FArenaBoxState> After = Boxes;
	for (int32 Index = 0; bTelling && Index < After.Num(); ++Index)
	{
		if (!Before.Contains(After[Index]))
		{
			OnBoxChanged.Broadcast(After[Index]);
		}
	}
}

void UArenaEconomyComponent::OnRep_Offers(const TArray<FArenaOfferState>& Before)
{
	const TArray<FArenaOfferState> After = Offers;
	for (int32 Index = 0; bTelling && Index < After.Num(); ++Index)
	{
		if (!Before.Contains(After[Index]))
		{
			OnOfferChanged.Broadcast(After[Index]);
		}
	}
}
