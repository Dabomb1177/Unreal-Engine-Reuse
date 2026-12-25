#include "LivingWorldSubsystem.h"

#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Kismet/GameplayStatics.h"
#include "LivingWorldConvert.h"
#include "LivingWorldRegionComponent.h"
#include "LivingWorldSettings.h"
#include "LivingWorldSetup.h"
#include "LivingWorldView.h"
#include "Misc/DateTime.h"
#include "Misc/Guid.h"

#include <algorithm>
#include <utility>

namespace core = reuse::livingworld;

DEFINE_LOG_CATEGORY_STATIC(LogLivingWorld, Log, All);

static_assert(int32(ELivingWorldGood::Comforts) == int32(core::Good::Comforts));
static_assert(int32(ELivingWorldPact::War) == int32(core::PactKind::War));
static_assert(int32(ELivingWorldQuestKind::ClearRoad) == int32(core::QuestKind::ClearRoad));
static_assert(int32(ELivingWorldPartyKind::Troops) == int32(core::PartyKind::Troops));
static_assert(int32(ELivingWorldRole::Steward) == int32(core::Role::Steward));
static_assert(int32(ELivingWorldStoryKind::Betrayal) == int32(core::ArcKind::Betrayal));
static_assert(int32(ELivingWorldDeedKind::RaiseRebellion) == int32(core::DeedKind::RaiseRebellion));
static_assert(int32(ELivingWorldDeedResult::Refused) == int32(core::DeedResult::Refused));

namespace
{
constexpr int32 MostNews = 40;
constexpr int32 MostQuests = 32;

/** Every slot has a copy with this added to its name. */
const TCHAR* const CopyOfSlot = TEXT("_Copy");

FAutoConsoleCommandWithWorldAndArgs TellHistoryCommand(TEXT("LivingWorld.History"), TEXT("Server: writes the history of the world to the log. Optional: how many events."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		if (const ULivingWorldSubsystem* Subsystem = ULivingWorldSubsystem::Get(World))
		{
			UE_LOG(LogLivingWorld, Display, TEXT("Day %d, %.1f days behind.\n%s"), Subsystem->GetDay(), Subsystem->GetDaysBehind(),
				*Subsystem->TellHistory(Args.Num() > 0 ? FCString::Atoi(*Args[0]) : 30));
		}
	}));

/** 0, which is nothing, if it cannot be one. */
core::Id ToId(int64 Value) { return Value > 0 && Value <= int64(TNumericLimits<uint32>::Max()) ? core::Id(Value) : core::Id(0); }

/** Puts an item in the place of the one with the same id, or at the end. */
template <class T>
void Put(TArray<T>& List, const T& New, int32 T::* Id)
{
	if (T* Old = List.FindByPredicate([&](const T& One) { return One.*Id == New.*Id; }))
	{
		*Old = New;
	}
	else
	{
		List.Add(New);
	}
}
}

// ------------------------------------------------------------------ running

ULivingWorldSubsystem* ULivingWorldSubsystem::Get(const UObject* InWorld)
{
	const UWorld* World = InWorld ? InWorld->GetWorld() : nullptr;
	return World ? World->GetSubsystem<ULivingWorldSubsystem>() : nullptr;
}

bool ULivingWorldSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const { return WorldType == EWorldType::Game || WorldType == EWorldType::PIE; }

TStatId ULivingWorldSubsystem::GetStatId() const { RETURN_QUICK_DECLARE_CYCLE_STAT(ULivingWorldSubsystem, STATGROUP_Tickables); }

bool ULivingWorldSubsystem::IsServer() const
{
	const UWorld* World = GetWorld();
	return World && World->GetNetMode() != NM_Client;
}

void ULivingWorldSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (!IsServer())
	{
		return;
	}
	const ULivingWorldSettings* Settings = GetDefault<ULivingWorldSettings>();
	// By now every region component that came with the map has registered.
	if (!bRunning && !bStarting && GetWorld()->HasBegunPlay() && (!Components.IsEmpty() || Settings->bStartWithoutRegions))
	{
		StartFromSettings();
	}
	if (bStarting && !Simulate(NextSim, Settings->StartMsPerFrame))
	{
		FinishStart();
	}
	if (!bRunning)
	{
		return;
	}

	HoursPending += DeltaTime * double(FMath::Max(Settings->DaysPerHour, 0.f)) * core::kHoursPerDay / 3600.0;
	const int64 Whole = int64(HoursPending);
	HoursPending -= double(Whole);
	Sim.AddHours(Whole);
	Simulate(Sim, Settings->MaxMsPerFrame);
	ReportEvents();
	if (OwnersDay != Sim.Get().Day())
	{
		UpdateOwners();
	}
	SinceRefresh += DeltaTime;
	if (SinceRefresh >= Settings->RefreshSeconds)
	{
		SinceRefresh = 0.f;
		RefreshPlayers();
	}
	SinceSave += DeltaTime;
	if (SinceSave >= Settings->SaveSeconds && !Settings->SaveSlot.IsEmpty() && !bSlotIsUnreadable)
	{
		SinceSave = 0.f;
		SaveToSlot(Settings->SaveSlot);
	}
}

bool ULivingWorldSubsystem::Simulate(core::World& World, float Milliseconds)
{
	const double End = FPlatformTime::Seconds() + Milliseconds / 1000.0;
	while (World.StepOne())
	{
		if (FPlatformTime::Seconds() >= End)
		{
			return true;
		}
	}
	return false;
}

/** The end of the map, of the game, or of playing in the editor. The places are gone by now, but nothing here needs them. */
void ULivingWorldSubsystem::Deinitialize()
{
	const FString& Slot = GetDefault<ULivingWorldSettings>()->SaveSlot;
	if (bRunning && !Slot.IsEmpty() && !bSlotIsUnreadable)
	{
		SaveToSlot(Slot);
	}
	bRunning = bStarting = false;
	Super::Deinitialize();
}

void ULivingWorldSubsystem::StartFromSettings()
{
	const FString& Slot = GetDefault<ULivingWorldSettings>()->SaveSlot;
	if (!Slot.IsEmpty() && UGameplayStatics::DoesSaveGameExist(Slot, 0))
	{
		if (LoadFromSlot(Slot))
		{
			return;
		}
		bSlotIsUnreadable = true; // whatever is in there is not overwritten
		UE_LOG(LogLivingWorld, Error, TEXT("The slot %s holds no usable world. A new one begins, and it is only saved when the game calls SaveToSlot."), *Slot);
	}
	StartWorld();
}

void ULivingWorldSubsystem::StartWorld(ULivingWorldSetup* Setup, int32 Seed)
{
	if (!IsServer())
	{
		return;
	}
	const ULivingWorldSettings* Settings = GetDefault<ULivingWorldSettings>();
	const ULivingWorldSetup* Asset = Setup ? Setup : Settings->Setup.LoadSynchronous();
	core::Setup Wanted = LivingWorld::ToCore(Asset ? *Asset : *GetDefault<ULivingWorldSetup>());
	if (!Asset)
	{
		Wanted.RegionCount = Wanted.MoreRegions = Settings->DistantRegions;
	}
	Seed = Seed ? Seed : Asset && Asset->Seed ? Asset->Seed : Settings->Seed ? Settings->Seed : int32(FGuid::NewGuid().A);
	Wanted.Seed = uint32(Seed);

	// Every place on the map is one of the regions of the asset, or a new one. Sorted, because
	// the order in which actors begin play is not always the same.
	TArray<const ULivingWorldRegionComponent*> Sorted;
	for (const TWeakObjectPtr<ULivingWorldRegionComponent>& Component : Components)
	{
		if (const ULivingWorldRegionComponent* Place = Component.Get())
		{
			Sorted.Add(Place);
		}
	}
	Sorted.Sort([](const ULivingWorldRegionComponent& L, const ULivingWorldRegionComponent& R) { return L.GetKey() < R.GetKey(); });
	NextBindings.Reset();
	for (const ULivingWorldRegionComponent* Place : Sorted)
	{
		const FString Key = Place->GetKey();
		const std::string Name = LivingWorld::FromText(Place->RegionName);
		const int32* Same = NextBindings.Find(Key);
		int32 Region = Same ? *Same : INDEX_NONE;
		for (int32 R = 0; Region == INDEX_NONE && !Name.empty() && R < int32(Wanted.Regions.size()); ++R)
		{
			Region = Wanted.Regions[size_t(R)].Name == Name ? R : INDEX_NONE;
		}
		if (Region == INDEX_NONE)
		{
			Region = int32(Wanted.Regions.size());
			Wanted.Regions.emplace_back().Name = Name;
		}
		core::RegionSetup& New = Wanted.Regions[size_t(Region)];
		const FVector Location = Place->GetPlaceLocation() / 100.0;
		New.X = int32(FMath::Clamp(Location.X, -1.e8, 1.e8));
		New.Y = int32(FMath::Clamp(Location.Y, -1.e8, 1.e8));
		New.People = Place->People > 0 ? Place->People : New.People;
		NextBindings.Add(Key, Region);
	}
	UE_LOG(LogLivingWorld, Log, TEXT("Making a world with seed %d."), Seed);
	NextSim.Begin(Wanted);
	bStarting = true;
	if (NextSim.HoursOwed() == 0)
	{
		FinishStart();
	}
}

void ULivingWorldSubsystem::FinishStart()
{
	Sim = std::exchange(NextSim, core::World());
	Bindings = MoveTemp(NextBindings);
	Memory.Reset();
	UE_LOG(LogLivingWorld, Log, TEXT("The world begins on day %d, with %d regions and %d factions."), GetDay(), int32(Sim.Get().Regions.size()), int32(Sim.Get().Factions.size()));
	WorldReplaced();
}

void ULivingWorldSubsystem::WorldReplaced()
{
	bRunning = true;
	bStarting = false;
	++WorldNumber;
	HoursPending = 0;
	OpenQuests.clear();
	QuestDay = OwnersDay = -1;
	LastEvent = Sim.Get().Events.empty() ? 0 : Sim.Get().Events.back().Self;
	SinceSave = 0.f;
	SinceRefresh = GetDefault<ULivingWorldSettings>()->RefreshSeconds;
	for (const TWeakObjectPtr<ULivingWorldRegionComponent>& Component : Components)
	{
		if (ULivingWorldRegionComponent* Place = Component.Get())
		{
			BindRegion(*Place);
		}
	}
	for (FConnectedPlayer& Player : Players)
	{
		Player.Index = INDEX_NONE; // was somebody of the world before
	}
	UpdateOwners();
	OnWorldStarted.Broadcast();
}

bool ULivingWorldSubsystem::IsRunning() const
{
	if (IsServer())
	{
		return bRunning;
	}
	const ALivingWorldView* Local = GetView(nullptr);
	return Local && Local->GetKnowledge().World != 0;
}

void ULivingWorldSubsystem::SkipTime(float Days)
{
	if (bRunning && FMath::IsFinite(Days) && Days > 0.f)
	{
		Sim.AddHours(int64(FMath::Min(double(Days), 100000.0) * core::kHoursPerDay));
	}
}

float ULivingWorldSubsystem::GetDaysBehind() const { return float(Sim.HoursOwed()) / core::kHoursPerDay; }

int32 ULivingWorldSubsystem::GetDay() const
{
	const ALivingWorldView* Local = IsServer() ? nullptr : GetView(nullptr);
	return Local ? Local->GetKnowledge().Day : int32(Sim.Get().Day());
}

// ------------------------------------------------------------------ places

void ULivingWorldSubsystem::AddRegionComponent(ULivingWorldRegionComponent* Component)
{
	Components.AddUnique(Component);
	if (!IsServer())
	{
		UpdateLocalRegions();
	}
	else if (bRunning)
	{
		BindRegion(*Component);
		OwnersDay = -1;
	}
}

void ULivingWorldSubsystem::RemoveRegionComponent(ULivingWorldRegionComponent* Component) { Components.Remove(Component); }

void ULivingWorldSubsystem::BindRegion(ULivingWorldRegionComponent& Component)
{
	const int32 Count = int32(Sim.Get().Regions.size());
	const FString Key = Component.GetKey();
	const int32* Known = Bindings.Find(Key);
	int32 Region = Known && *Known >= 0 && *Known < Count ? *Known : FindRegion(Key);
	if (Region == INDEX_NONE)
	{
		// Its level came later, or it is on another map than those played so far. It takes over the nearest
		// distant land, so that the places of one map stay neighbours, and next to the maps before.
		std::vector<int32> Near, Taken;
		for (const auto& [Other, Used] : Bindings)
		{
			Taken.push_back(Used);
		}
		for (const TWeakObjectPtr<ULivingWorldRegionComponent>& Other : Components)
		{
			const int32* Land = Other.IsValid() ? Bindings.Find(Other->GetKey()) : nullptr;
			if (Land)
			{
				Near.push_back(*Land);
			}
		}
		Region = Sim.ChooseLand(Near.empty() ? Taken : Near, Taken);
		if (Region == INDEX_NONE)
		{
			UE_LOG(LogLivingWorld, Warning, TEXT("%s is no part of the world, because there are more places than lands. New worlds need more DistantRegions."), *Key);
			Component.Bind(INDEX_NONE);
			Component.SetOwnerFaction(INDEX_NONE);
			return;
		}
		const FString Before = LivingWorld::ToText(Sim.Get().Regions[size_t(Region)].Name);
		Sim.NameRegion(Region, LivingWorld::FromText(Component.RegionName));
		UE_LOG(LogLivingWorld, Log, TEXT("The distant land %s is the place %s on this map from now on."), *Before, *Key);
	}
	Bindings.Add(Key, Region);
	Component.Bind(Region);
}

const ULivingWorldRegionComponent* ULivingWorldSubsystem::FindComponent(int32 Region) const
{
	for (const TWeakObjectPtr<ULivingWorldRegionComponent>& Component : Components)
	{
		if (const ULivingWorldRegionComponent* Place = Component.Get(); Place && Place->GetRegion() == Region)
		{
			return Place;
		}
	}
	return nullptr;
}

void ULivingWorldSubsystem::UpdateOwners()
{
	OwnersDay = Sim.Get().Day();
	const TArray<TWeakObjectPtr<ULivingWorldRegionComponent>> All = Components; // the game can react by adding or removing some
	for (const TWeakObjectPtr<ULivingWorldRegionComponent>& Component : All)
	{
		ULivingWorldRegionComponent* Place = Component.Get();
		const auto& Regions = Sim.Get().Regions;
		if (Place && Place->GetRegion() >= 0 && Place->GetRegion() < int32(Regions.size()))
		{
			Place->SetOwnerFaction(Regions[size_t(Place->GetRegion())].Owner);
		}
	}
}

void ULivingWorldSubsystem::UpdateLocalRegions()
{
	const ALivingWorldView* Local = GetView(nullptr);
	if (!Local)
	{
		return;
	}
	const TArray<TWeakObjectPtr<ULivingWorldRegionComponent>> All = Components;
	for (const TWeakObjectPtr<ULivingWorldRegionComponent>& Component : All)
	{
		if (ULivingWorldRegionComponent* Here = Component.Get())
		{
			const FLivingWorldPlace* Place = Local->GetKnowledge().Places.FindByPredicate([Here](const FLivingWorldPlace& One)
			{
				return One.bOnMap && (One.Name == Here->RegionName || FVector::DistSquared(One.Location, Here->GetPlaceLocation()) < 100.0 * 100.0);
			});
			Here->Bind(Place ? Place->Region : INDEX_NONE);
			Here->SetOwnerFaction(Place ? Place->Owner : INDEX_NONE);
		}
	}
}

int32 ULivingWorldSubsystem::GetRegionAt(const FVector& Location) const
{
	int32 Best = INDEX_NONE;
	double Least = 0;
	for (const TWeakObjectPtr<ULivingWorldRegionComponent>& Component : Components)
	{
		const ULivingWorldRegionComponent* Place = Component.Get();
		if (!Place || Place->GetRegion() == INDEX_NONE)
		{
			continue;
		}
		const double Distance = FVector::DistSquared(Location, Place->GetPlaceLocation()) / FMath::Square(FMath::Max(double(Place->Radius), 1.0));
		if (Best == INDEX_NONE || Distance < Least)
		{
			Best = Place->GetRegion();
			Least = Distance;
		}
	}
	return Best;
}

TArray<int32> ULivingWorldSubsystem::Around(int32 Region) const
{
	TArray<int32> All;
	if (Region >= 0 && Region < int32(Sim.Get().Regions.size()))
	{
		All.Add(Region);
		for (const int32 Next : Sim.Neighbours(Region))
		{
			All.Add(Next);
		}
	}
	return All;
}

// ------------------------------------------------------------------ from the simulation to Unreal

void ULivingWorldSubsystem::Identify(FLivingWorldPlace& Place) const
{
	const auto& Regions = Sim.Get().Regions;
	const ULivingWorldRegionComponent* Component = FindComponent(Place.Region);
	Place.Name = Place.Region >= 0 && Place.Region < int32(Regions.size()) ? LivingWorld::ToText(Regions[size_t(Place.Region)].Name) : FString();
	Place.bOnMap = Component != nullptr;
	Place.Location = Component ? Component->GetPlaceLocation() : FVector::ZeroVector;
	Place.Radius = Component ? Component->Radius : 0.f;
}

bool ULivingWorldSubsystem::MakePlace(int32 Region, FLivingWorldPlace& Place) const
{
	Place = FLivingWorldPlace();
	const core::State& State = Sim.Get();
	if (Region < 0 || Region >= int32(State.Regions.size()))
	{
		return false;
	}
	const core::Region& Here = State.Regions[size_t(Region)];
	Place.Region = Region;
	Identify(Place);
	Place.Owner = Here.Owner;
	Place.OwnerName = Here.Owner == core::kNone ? FString() : LivingWorld::ToText(State.Factions[size_t(Here.Owner)].Name);
	Place.SeenDay = int32(State.Day());
	Place.People = int32(Here.People);
	Place.Soldiers = int32(Here.Soldiers);
	Place.Danger = float(Here.Danger) / 1000.f;
	Place.Unrest = float(Here.Unrest) / 1000.f;
	Place.Hunger = float(Here.Hunger) / 1000.f;
	for (int32 Good = 0; Good < core::kGoods; ++Good)
	{
		Place.Prices.Add(float(FMath::RoundToInt(Sim.Price(Region, core::Good(Good)) * 10)) / 10.f);
	}
	for (const core::Battle& Fight : State.Battles)
	{
		Place.bUnderAttack |= !Fight.Over && Fight.Region == Region;
	}
	return true;
}

bool ULivingWorldSubsystem::MakeFaction(int32 Faction, int32 PlayerIndex, FLivingWorldFaction& Info) const
{
	Info = FLivingWorldFaction();
	const core::State& State = Sim.Get();
	if (Faction < 0 || Faction >= int32(State.Factions.size()))
	{
		return false;
	}
	const core::Faction& Power = State.Factions[size_t(Faction)];
	Info.Faction = Faction;
	Info.Name = LivingWorld::ToText(Power.Name);
	Info.bAlive = Power.Alive;
	if (const core::Person* Leader = Sim.FindPerson(Power.Leader); Leader && !Leader->Dead)
	{
		Info.Leader = LivingWorld::ToText(Leader->Name);
		Info.LeaderPerson = Leader->Self;
	}
	for (int32 Other = 0; Other < int32(State.Factions.size()); ++Other)
	{
		const core::PactKind Pact = Sim.PactBetween(Faction, Other);
		if (Pact == core::PactKind::War)
		{
			Info.Enemies.Add(Other);
		}
		else if (Pact == core::PactKind::Alliance)
		{
			Info.Allies.Add(Other);
		}
	}
	if (PlayerIndex >= 0 && PlayerIndex < int32(State.Players.size()))
	{
		Info.Opinion = Sim.AttitudeToPlayer(Faction, PlayerIndex);
		Info.Standing = ELivingWorldStanding(int32(State.Players[size_t(PlayerIndex)].Standing[size_t(Faction)]) + 1);
	}
	return true;
}

FLivingWorldNews ULivingWorldSubsystem::MakeNews(const core::Rumour& Story) const
{
	FLivingWorldNews News;
	News.Event = Story.Event;
	News.Text = LivingWorld::ToText(Sim.Describe(Story));
	News.Day = int32(Sim.Get().Day());
	News.Hops = Story.Hops;
	if (const core::Event* Event = Sim.FindEvent(Story.Event))
	{
		News.Region = Event->Region;
		News.Weight = float(Event->Weight) / 1000.f;
	}
	return News;
}

FLivingWorldQuest ULivingWorldSubsystem::MakeQuest(const core::QuestSeed& Seed) const
{
	FLivingWorldQuest Quest;
	Quest.Key = int64(Seed.Key);
	Quest.Kind = ELivingWorldQuestKind(Seed.Kind);
	Quest.Title = LivingWorld::ToText(Seed.Title);
	Quest.Motivation = LivingWorld::ToText(Seed.Motivation);
	Quest.Consequence = LivingWorld::ToText(Seed.Consequence);
	if (const core::Person* Giver = Sim.FindPerson(Seed.Giver))
	{
		Quest.Giver = LivingWorld::ToText(Giver->Name);
		Quest.GiverPerson = Giver->Self;
		Quest.GiverRegion = Giver->Region;
	}
	Quest.Faction = Seed.Faction;
	Quest.Region = Seed.Region;
	Quest.Against = Seed.Against ? LivingWorld::ToText(Sim.NameOf(Seed.Against)) : FString();
	Quest.AgainstFaction = Seed.Against.Kind == core::ActorKind::Faction ? int32(Seed.Against.Ref) : INDEX_NONE;
	Quest.AgainstPerson = Seed.Target;
	Quest.Party = Seed.Party;
	Quest.Event = Seed.Motive;
	Quest.Amount = Seed.Amount;
	Quest.LastDay = Seed.DeadlineHour > 0 ? int32(Seed.DeadlineHour / core::kHoursPerDay) : INDEX_NONE;
	Quest.Stakes = float(Seed.Stakes) / 1000.f;
	return Quest;
}

FLivingWorldParty ULivingWorldSubsystem::MakeParty(const core::Party& Group) const
{
	FLivingWorldParty Party;
	Party.Party = Group.Self;
	Party.Kind = ELivingWorldPartyKind(Group.Kind);
	Party.Owner = Group.Owner;
	Party.From = Group.From;
	Party.To = Group.To;
	Party.Goal = Group.Goal;
	Party.Progress = FMath::Clamp(float(Sim.Get().Now - Group.DepartHour) / FMath::Max(float(Group.ArriveHour - Group.DepartHour), 1.f), 0.f, 1.f);
	const ULivingWorldRegionComponent* From = FindComponent(Group.From);
	const ULivingWorldRegionComponent* To = FindComponent(Group.To);
	Party.bOnMap = From && To;
	Party.Location = Party.bOnMap ? FMath::Lerp(From->GetPlaceLocation(), To->GetPlaceLocation(), double(Party.Progress)) : FVector::ZeroVector;
	Party.People = Group.People;
	Party.Soldiers = Group.Soldiers;
	for (const auto Amount : Group.Cargo)
	{
		Party.Cargo.Add(Amount);
	}
	Party.Commander = Group.Commander;
	return Party;
}

// ------------------------------------------------------------------ questions

bool ULivingWorldSubsystem::GetPlace(int32 Region, FLivingWorldPlace& Place) const
{
	if (IsServer())
	{
		return MakePlace(Region, Place);
	}
	Place = FLivingWorldPlace();
	const ALivingWorldView* Local = GetView(nullptr);
	return Local && Local->GetPlace(Region, Place);
}

bool ULivingWorldSubsystem::GetFaction(int32 Faction, const APlayerController* Player, FLivingWorldFaction& Info) const
{
	if (IsServer())
	{
		const FConnectedPlayer* Asking = FindPlayer(Player);
		return MakeFaction(Faction, Asking ? Asking->Index : INDEX_NONE, Info);
	}
	Info = FLivingWorldFaction();
	const ALivingWorldView* Local = GetView(Player);
	return Local && Local->GetFaction(Faction, Info);
}

int32 ULivingWorldSubsystem::FindRegion(const FString& Name) const
{
	if (IsServer())
	{
		const std::string Wanted = LivingWorld::FromText(Name);
		const auto& Regions = Sim.Get().Regions;
		for (size_t R = 0; R < Regions.size(); ++R)
		{
			if (Regions[R].Name == Wanted)
			{
				return int32(R);
			}
		}
		return INDEX_NONE;
	}
	const ALivingWorldView* Local = GetView(nullptr);
	const FLivingWorldPlace* Found = Local ? Local->GetKnowledge().Places.FindByPredicate([&Name](const FLivingWorldPlace& One) { return One.Name == Name; }) : nullptr;
	return Found ? Found->Region : INDEX_NONE;
}

int32 ULivingWorldSubsystem::FindFaction(const FString& Name) const
{
	if (IsServer())
	{
		const std::string Wanted = LivingWorld::FromText(Name);
		const auto& Factions = Sim.Get().Factions;
		for (size_t F = 0; F < Factions.size(); ++F)
		{
			if (Factions[F].Name == Wanted)
			{
				return int32(F);
			}
		}
		return INDEX_NONE;
	}
	const ALivingWorldView* Local = GetView(nullptr);
	const FLivingWorldFaction* Found = Local ? Local->GetKnowledge().Factions.FindByPredicate([&Name](const FLivingWorldFaction& One) { return One.Name == Name; }) : nullptr;
	return Found ? Found->Faction : INDEX_NONE;
}

TArray<FLivingWorldNews> ULivingWorldSubsystem::GetNews(int32 Region, int32 Most) const
{
	TArray<FLivingWorldNews> News;
	if (!IsServer())
	{
		if (const ALivingWorldView* Local = GetView(nullptr); Local && Local->GetKnowledge().Region == Region)
		{
			News = Local->GetKnowledge().News;
		}
	}
	else if (Region >= 0 && Region < int32(Sim.Get().Regions.size()))
	{
		for (const core::Rumour& Story : Sim.Get().Regions[size_t(Region)].Rumours)
		{
			News.Add(MakeNews(Story));
		}
	}
	News.Sort([](const FLivingWorldNews& L, const FLivingWorldNews& R) { return L.Event > R.Event; });
	News.SetNum(FMath::Clamp(Most, 0, News.Num()));
	return News;
}

ELivingWorldPact ULivingWorldSubsystem::GetPact(int32 One, int32 Other) const { return ELivingWorldPact(Sim.PactBetween(One, Other)); }

bool ULivingWorldSubsystem::GetPerson(int64 Person, const APlayerController* Player, FLivingWorldPerson& Info) const
{
	Info = FLivingWorldPerson();
	const core::Person* Found = Sim.FindPerson(ToId(Person));
	if (!Found)
	{
		return false;
	}
	const core::State& State = Sim.Get();
	Info.Person = Found->Self;
	Info.Name = LivingWorld::ToText(Found->Name);
	Info.Faction = Found->Faction;
	Info.LostFaction = Found->Past;
	Info.Region = Found->Region;
	Info.Role = ELivingWorldRole(Found->Job);
	Info.Age = int32(((Found->Dead ? Found->DiedDay : State.Day()) - Found->BornDay) / State.Tuning.DaysPerYear);
	Info.bAlive = !Found->Dead;
	Info.Death = Found->Death;
	Info.Aggression = Found->Nature.Aggression;
	Info.Greed = Found->Nature.Greed;
	Info.Honour = Found->Nature.Honour;
	Info.Caution = Found->Nature.Caution;
	Info.Kindness = Found->Nature.Kindness;
	for (const core::Bond& Bond : Found->Bonds)
	{
		(Bond.Kind == core::BondKind::Kin ? Info.Kin : Bond.Kind == core::BondKind::Friend ? Info.Friends : Info.Rivals).Add(Bond.Person);
	}
	const FConnectedPlayer* Asking = FindPlayer(Player);
	for (const core::Memory& About : Found->Memories)
	{
		if (Asking && About.About.Kind == core::ActorKind::Player && int32(About.About.Ref) == Asking->Index)
		{
			Info.Feeling = FMath::Clamp(Info.Feeling + About.Feeling, -1000, 1000);
		}
	}
	return true;
}

TArray<int64> ULivingWorldSubsystem::GetPeople(int32 Region) const
{
	TArray<int64> Here;
	for (const core::Person& Person : Sim.Get().People)
	{
		if (!Person.Dead && Person.Region == Region)
		{
			Here.Add(Person.Self);
		}
	}
	return Here;
}

bool ULivingWorldSubsystem::GetParty(int64 Party, FLivingWorldParty& Info) const
{
	const core::Party* Found = Sim.FindParty(ToId(Party));
	Info = Found && Found->Count > 0 ? MakeParty(*Found) : FLivingWorldParty();
	return Info.Party != 0;
}

TArray<FLivingWorldParty> ULivingWorldSubsystem::GetParties(int32 Region) const
{
	TArray<FLivingWorldParty> Near;
	for (const core::Party& Party : Sim.Get().Parties)
	{
		if (Party.Count > 0 && (Party.From == Region || Party.To == Region))
		{
			Near.Add(MakeParty(Party));
		}
	}
	return Near;
}

TArray<FLivingWorldStory> ULivingWorldSubsystem::GetStories() const
{
	TArray<FLivingWorldStory> Stories;
	for (const core::Arc& Arc : Sim.FindArcs())
	{
		FLivingWorldStory& New = Stories.AddDefaulted_GetRef();
		New.Kind = ELivingWorldStoryKind(Arc.Kind);
		New.Title = LivingWorld::ToText(Arc.Title);
		New.Hero = LivingWorld::ToText(Sim.NameOf(Arc.Hero));
		New.Rival = Arc.Rival ? LivingWorld::ToText(Sim.NameOf(Arc.Rival)) : FString();
		New.bOngoing = Arc.Ongoing;
		for (const core::Id Event : Arc.Events)
		{
			New.Events.Add(Event);
		}
	}
	return Stories;
}

TArray<FLivingWorldQuest> ULivingWorldSubsystem::GetAllQuests() const
{
	TArray<FLivingWorldQuest> Quests;
	for (const core::QuestSeed& Seed : Sim.FindQuests())
	{
		Quests.Add(MakeQuest(Seed));
	}
	return Quests;
}

FString ULivingWorldSubsystem::Explain(int64 Event) const { return LivingWorld::ToText(Sim.Explain(ToId(Event))); }

FString ULivingWorldSubsystem::TellHistory(int32 MostEvents) const { return LivingWorld::ToText(Sim.TellHistory(MostEvents)); }

ALivingWorldView* ULivingWorldSubsystem::GetView(const APlayerController* Player) const
{
	if (IsServer())
	{
		const FConnectedPlayer* Found = FindPlayer(Player);
		return Found ? Found->View.Get() : nullptr;
	}
	for (TActorIterator<ALivingWorldView> It(GetWorld()); It; ++It)
	{
		if (!Player || It->GetPlayer() == Player)
		{
			return *It;
		}
	}
	return nullptr;
}

// ------------------------------------------------------------------ players

const ULivingWorldSubsystem::FConnectedPlayer* ULivingWorldSubsystem::FindPlayer(const APlayerController* Player) const
{
	return Player ? Players.FindByPredicate([Player](const FConnectedPlayer& One) { return One.Controller.Get() == Player; }) : nullptr;
}

bool ULivingWorldSubsystem::IsKeyInUse(const FString& Key) const
{
	return Players.ContainsByPredicate([&Key](const FConnectedPlayer& One) { return One.Key == Key && One.Controller.IsValid(); });
}

ULivingWorldSubsystem::FConnectedPlayer* ULivingWorldSubsystem::Connect(APlayerController& Controller)
{
	const APlayerState* State = Controller.PlayerState;
	FConnectedPlayer* Player = Players.FindByPredicate([&Controller](const FConnectedPlayer& One) { return One.Controller.Get() == &Controller; });
	if (!Player)
	{
		if (!State)
		{
			return nullptr;
		}
		FString Key = State->GetUniqueId().IsValid() ? State->GetUniqueId().ToString() : FString(TEXT("name:")) + State->GetPlayerName();
		const FString Account = State->GetUniqueId().IsValid() ? Key : FString();
		while (IsKeyInUse(Key))
		{
			Key += TEXT("+"); // the connection before has not timed out yet, or two without an account have the same name
		}
		Player = &Players.AddDefaulted_GetRef();
		Player->Controller = &Controller;
		Player->Key = Key;
		Player->Account = Account;
	}
	else if (!Player->Account.IsEmpty() && Player->Key != Player->Account && !IsKeyInUse(Player->Account))
	{
		Player->Key = Player->Account;
	}
	Player->Index = Sim.FindOrAddPlayer(LivingWorld::FromText(Player->Key), State ? LivingWorld::FromText(State->GetPlayerName()) : std::string());
	if (!Player->View.IsValid())
	{
		FActorSpawnParameters Parameters;
		Parameters.Owner = &Controller;
		Parameters.ObjectFlags = RF_Transient;
		Player->View = GetWorld()->SpawnActor<ALivingWorldView>(ALivingWorldView::StaticClass(), FTransform::Identity, Parameters);
	}
	return Player;
}

void ULivingWorldSubsystem::SetPlayerKey(APlayerController* Player, const FString& Key)
{
	if (!IsServer() || !Player || Key.IsEmpty())
	{
		return;
	}
	FConnectedPlayer* Known = Players.FindByPredicate([Player](const FConnectedPlayer& One) { return One.Controller.Get() == Player; });
	if (!Known)
	{
		Known = &Players.AddDefaulted_GetRef();
		Known->Controller = Player;
	}
	Known->Key = Key;
	Known->Account.Empty();
	Known->Index = INDEX_NONE;
}

int32 ULivingWorldSubsystem::RegionOf(const APlayerController& Player, int32 Last) const
{
	const APawn* Pawn = Player.GetPawn();
	const int32 Here = Pawn ? GetRegionAt(Pawn->GetActorLocation()) : INDEX_NONE;
	const bool bKeep = Last >= 0 && Last < int32(Sim.Get().Regions.size());
	return Here != INDEX_NONE ? Here : bKeep ? Last : Components.IsEmpty() ? 0 : INDEX_NONE;
}

void ULivingWorldSubsystem::RefreshPlayers()
{
	if (QuestDay != Sim.Get().Day())
	{
		QuestDay = Sim.Get().Day();
		OpenQuests = Sim.FindQuests();
	}
	for (int32 P = Players.Num() - 1; P >= 0; --P)
	{
		if (!Players[P].Controller.IsValid())
		{
			if (ALivingWorldView* View = Players[P].View.Get())
			{
				View->Destroy();
			}
			Players.RemoveAt(P);
		}
	}
	std::vector<int32> Focus;
	for (auto It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
	{
		APlayerController* Controller = It->Get();
		if (const FConnectedPlayer* Player = Controller ? Connect(*Controller) : nullptr)
		{
			FLivingWorldKnowledge& Known = Memory.FindOrAdd(Player->Key);
			const int32 Region = RegionOf(*Controller, Known.Region);
			if (Region == INDEX_NONE)
			{
				continue; // has not been anywhere yet
			}
			Known.Region = Region;
			UpdateKnowledge(*Player, Known);
			for (const int32 Close : Around(Region))
			{
				Focus.push_back(Close);
			}
		}
	}
	Sim.SetFocus(Focus);

	// The game hears of the changes last, because it can answer with deeds or even with a new world.
	const TArray<FConnectedPlayer> Informed = Players;
	for (const FConnectedPlayer& Player : Informed)
	{
		ALivingWorldView* View = Player.View.Get();
		if (const FLivingWorldKnowledge* Known = Memory.Find(Player.Key); View && Known)
		{
			View->SetKnowledge(FLivingWorldKnowledge(*Known));
		}
	}
}

void ULivingWorldSubsystem::UpdateKnowledge(const FConnectedPlayer& Player, FLivingWorldKnowledge& Known) const
{
	Known.World = WorldNumber;
	Known.Day = int32(Sim.Get().Day());
	const TArray<int32> Close = Around(Known.Region);
	for (const int32 Region : Close)
	{
		FLivingWorldPlace Place;
		MakePlace(Region, Place);
		Put(Known.Places, Place, &FLivingWorldPlace::Region);
	}
	HearNews(Known, Close);
	for (FLivingWorldPlace& Place : Known.Places)
	{
		Identify(Place); // it can have been seen on another map
		const bool bMet = Known.Factions.ContainsByPredicate([&Place](const FLivingWorldFaction& One) { return One.Faction == Place.Owner; });
		FLivingWorldFaction Info;
		if ((!bMet || Close.Contains(Place.Region)) && MakeFaction(Place.Owner, Player.Index, Info))
		{
			Put(Known.Factions, Info, &FLivingWorldFaction::Faction);
		}
	}
	TArray<FLivingWorldQuest> Before;
	Swap(Before, Known.Quests);
	const auto Knew = [&Before](const core::QuestSeed& Seed) { return Before.ContainsByPredicate([&Seed](const FLivingWorldQuest& One) { return One.Key == int64(Seed.Key); }); };
	int32 Room = MostQuests - int32(std::count_if(OpenQuests.begin(), OpenQuests.end(), Knew));
	for (const core::QuestSeed& Seed : OpenQuests)
	{
		const core::Person* Giver = Sim.FindPerson(Seed.Giver);
		if (!Giver || Giver->Dead || (Seed.Against && Seed.Against == core::Actor::OfPlayer(Player.Index)))
		{
			continue; // nobody is asked to hunt themselves
		}
		const bool bClose = Close.Contains(Seed.Region) || Close.Contains(Giver->Region);
		if (Knew(Seed) || (bClose && Room-- > 0))
		{
			Known.Quests.Add(MakeQuest(Seed));
		}
	}
}

/** The player hears what is told where they are, and learns from it who holds distant places. */
void ULivingWorldSubsystem::HearNews(FLivingWorldKnowledge& Known, const TArray<int32>& Close) const
{
	TArray<core::Rumour> Stories;
	for (const core::Rumour& Story : Sim.Get().Regions[size_t(Known.Region)].Rumours)
	{
		const FLivingWorldNews* Heard = Known.News.FindByPredicate([&Story](const FLivingWorldNews& One) { return One.Event == int64(Story.Event); });
		if (!Heard || Heard->Hops > Story.Hops)
		{
			Stories.Add(Story);
		}
	}
	Stories.Sort([](const core::Rumour& L, const core::Rumour& R) { return L.Event < R.Event; });
	for (const core::Rumour& Story : Stories)
	{
		Known.News.RemoveAll([&Story](const FLivingWorldNews& One) { return One.Event == int64(Story.Event); }); // this is a better account
		Known.News.Add(MakeNews(Story));
		const core::Event* Event = Sim.FindEvent(Story.Event);
		if (!Event || Event->Region == core::kNone || Close.Contains(Event->Region))
		{
			continue;
		}
		int32 Owner = Story.Blamed.Kind == core::ActorKind::Faction ? int32(Story.Blamed.Ref) : INDEX_NONE;
		switch (Event->Kind)
		{
		case core::EventKind::Founded:
		case core::EventKind::Restored:
		case core::EventKind::Splintered:
		case core::EventKind::Settled:
		case core::EventKind::Conquest: break;
		case core::EventKind::Exodus: Owner = INDEX_NONE; break;
		default: continue; // says nothing about who holds the place
		}
		const int32 Region = Event->Region;
		const FLivingWorldPlace* Old = Known.Places.FindByPredicate([Region](const FLivingWorldPlace& One) { return One.Region == Region; });
		if (Old && (Old->SeenDay > int32(Event->Hour / core::kHoursPerDay) || Old->OwnerEvent > int64(Story.Event)))
		{
			continue; // has been there since, or has heard newer news
		}
		FLivingWorldPlace Place = Old ? *Old : FLivingWorldPlace();
		Place.Region = Region;
		Place.Owner = Owner;
		Place.OwnerEvent = Story.Event;
		Place.OwnerName = Owner == INDEX_NONE ? FString() : LivingWorld::ToText(Sim.Get().Factions[size_t(Owner)].Name);
		Put(Known.Places, Place, &FLivingWorldPlace::Region);
	}
	if (Known.News.Num() > MostNews)
	{
		Known.News.RemoveAt(0, Known.News.Num() - MostNews);
	}
}

void ULivingWorldSubsystem::Announce(APlayerController* Player, const FLivingWorldKnowledge& Old, const FLivingWorldKnowledge& New)
{
	if (!IsServer())
	{
		Player = Player ? Player : GetWorld()->GetFirstPlayerController();
		UpdateLocalRegions();
	}
	// Nothing in another world is the same, even if it has the same number.
	const bool bSame = New.World == Old.World;
	if (New.Region != Old.Region || !bSame)
	{
		if (const FLivingWorldPlace* Place = New.Places.FindByPredicate([&New](const FLivingWorldPlace& One) { return One.Region == New.Region; }))
		{
			OnRegionEntered.Broadcast(Player, *Place);
		}
	}
	for (const FLivingWorldNews& News : New.News)
	{
		// Somebody who has just joined is not told everything they already knew.
		if (bSame && !Old.News.Contains(News))
		{
			OnNewsHeard.Broadcast(Player, News);
		}
	}
	const auto Has = [](const TArray<FLivingWorldQuest>& Quests, int64 Key) { return Quests.ContainsByPredicate([Key](const FLivingWorldQuest& One) { return One.Key == Key; }); };
	for (const FLivingWorldQuest& Quest : Old.Quests)
	{
		if (!bSame || !Has(New.Quests, Quest.Key))
		{
			OnQuestGone.Broadcast(Player, Quest.Key);
		}
	}
	for (const FLivingWorldQuest& Quest : New.Quests)
	{
		if (!bSame || !Has(Old.Quests, Quest.Key))
		{
			OnQuestOffered.Broadcast(Player, Quest);
		}
	}
}

void ULivingWorldSubsystem::ReportEvents()
{
	const std::vector<core::Event>& Events = Sim.Get().Events;
	size_t First = Events.size();
	while (First > 0 && Events[First - 1].Self > LastEvent)
	{
		--First;
	}
	if (First == Events.size())
	{
		return;
	}
	LastEvent = Events.back().Self;
	TSet<int32> Close;
	for (const FConnectedPlayer& Player : Players)
	{
		if (const FLivingWorldKnowledge* Known = Memory.Find(Player.Key))
		{
			Close.Append(Around(Known->Region));
		}
	}
	TArray<FLivingWorldNews> Heard;
	for (size_t E = First; E < Events.size(); ++E)
	{
		core::Event Told = Events[E];
		// Not what is long over once the world has caught up.
		if (Told.Weight < 100 || !Close.Contains(Told.Region) || Sim.Get().Until - Told.Hour > 3 * core::kHoursPerDay)
		{
			continue;
		}
		Told.By = Told.Secret ? core::Actor() : Told.By;
		FLivingWorldNews& News = Heard.AddDefaulted_GetRef();
		News.Event = Told.Self;
		News.Text = LivingWorld::ToText(Sim.Describe(Told));
		News.Region = Told.Region;
		News.Day = int32(Told.Hour / core::kHoursPerDay);
		News.Weight = float(Told.Weight) / 1000.f;
	}
	for (const FLivingWorldNews& News : Heard)
	{
		OnEventNearPlayers.Broadcast(News);
	}
}

FLivingWorldDeedReport ULivingWorldSubsystem::ReportDeed(APlayerController* Player, const FLivingWorldDeed& Deed)
{
	FLivingWorldDeedReport Report;
	if (!bRunning)
	{
		return Report;
	}
	const FConnectedPlayer* Doer = Player ? Connect(*Player) : nullptr;
	if (!Doer)
	{
		Report.Result = ELivingWorldDeedResult::NoSuchPlayer;
		return Report;
	}
	const FLivingWorldKnowledge* Known = Memory.Find(Doer->Key);
	core::Deed Done;
	Done.Kind = core::DeedKind(Deed.Kind);
	Done.Player = Doer->Index;
	Done.Region = Deed.Region == INDEX_NONE ? RegionOf(*Player, Known ? Known->Region : INDEX_NONE) : Deed.Region;
	Done.Faction = Deed.Faction;
	Done.OtherFaction = Deed.OtherFaction;
	Done.Person = ToId(Deed.Person);
	Done.Party = ToId(Deed.Party);
	Done.Event = ToId(Deed.Event);
	Done.What = core::Good(Deed.Good);
	Done.Amount = Deed.Amount;
	Done.Witnessed = Deed.bWitnessed;
	const core::DeedOutcome Outcome = Sim.Report(Done);
	Report.Result = ELivingWorldDeedResult(Outcome.Result);
	Report.Event = Outcome.Event;
	Report.Amount = Outcome.Amount;
	QuestDay = -1; // a quest may have been solved
	return Report;
}

bool ULivingWorldSubsystem::SetDanger(int32 Region, float Danger) { return bRunning && FMath::IsFinite(Danger) && Sim.SetDanger(Region, FMath::RoundToInt(FMath::Clamp(Danger, 0.f, 1.f) * 1000.f)); }

// ------------------------------------------------------------------ saving

ULivingWorldSave* ULivingWorldSubsystem::MakeSave()
{
	if (!bRunning)
	{
		return nullptr;
	}
	ULivingWorldSave* Save = NewObject<ULivingWorldSave>();
	const std::vector<std::uint8_t> Data = Sim.Save();
	Save->World = TArray<uint8>(Data.data(), int32(Data.size()));
	Save->SavedAt = FDateTime::UtcNow().ToUnixTimestamp();
	Save->Bindings = Bindings;
	for (const auto& [Key, Known] : Memory)
	{
		// The simulation decides whom to forget once very many have played.
		if (Sim.FindPlayer(LivingWorld::FromText(Key)) != core::kNone)
		{
			Save->Players.Add(Key, Known);
		}
	}
	return Save;
}

bool ULivingWorldSubsystem::ApplySave(const ULivingWorldSave* Save)
{
	if (!IsServer() || !Save || !Sim.Load(std::span<const std::uint8_t>(Save->World.GetData(), size_t(Save->World.Num()))))
	{
		return false;
	}
	NextSim = core::World(); // in case one was being made
	Bindings = Save->Bindings;
	Memory = Save->Players;
	const ULivingWorldSettings* Settings = GetDefault<ULivingWorldSettings>();
	const double Away = FMath::Max(0.0, double(FDateTime::UtcNow().ToUnixTimestamp() - Save->SavedAt)) / 3600.0;
	const double Hours = Away * Settings->DaysPerHour * core::kHoursPerDay * Settings->OfflineSpeed;
	const core::CatchUpResult Passed = Sim.CatchUp(int64(FMath::Min(Hours, 1.e9)), Settings->MaxOfflineDays);
	UE_LOG(LogLivingWorld, Log, TEXT("Loaded the world of day %d. It catches up on %.1f days."), GetDay(), double(Passed.SimulatedHours) / core::kHoursPerDay);
	WorldReplaced();
	return true;
}

bool ULivingWorldSubsystem::SaveToSlot(const FString& Slot)
{
	ULivingWorldSave* Save = MakeSave();
	// Twice, so that one of the two is whole even if the server dies while it writes.
	const bool bSaved = Save && !Slot.IsEmpty() && UGameplayStatics::SaveGameToSlot(Save, Slot + CopyOfSlot, 0) && UGameplayStatics::SaveGameToSlot(Save, Slot, 0);
	if (!bSaved)
	{
		UE_LOG(LogLivingWorld, Warning, TEXT("The world could not be saved to the slot %s."), *Slot);
	}
	return bSaved;
}

bool ULivingWorldSubsystem::LoadFromSlot(const FString& Slot)
{
	// Without the slot itself the copy does not count: somebody has deleted it to begin again.
	if (!IsServer() || !UGameplayStatics::DoesSaveGameExist(Slot, 0))
	{
		return false;
	}
	if (ApplySave(Cast<ULivingWorldSave>(UGameplayStatics::LoadGameFromSlot(Slot, 0))))
	{
		return true;
	}
	const bool bCopy = UGameplayStatics::DoesSaveGameExist(Slot + CopyOfSlot, 0) && ApplySave(Cast<ULivingWorldSave>(UGameplayStatics::LoadGameFromSlot(Slot + CopyOfSlot, 0)));
	if (bCopy)
	{
		UE_LOG(LogLivingWorld, Warning, TEXT("The slot %s was damaged. Its copy has been loaded."), *Slot);
	}
	return bCopy;
}
