#include "WorldPersistSubsystem.h"

#include "Engine/GameInstance.h"
#include "Engine/Level.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Controller.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Misc/DateTime.h"
#include "Misc/Guid.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "UObject/SoftObjectPath.h"
#include "WorldPersistComponent.h"
#include "WorldPersistLog.h"
#include "WorldPersistMigrations.h"
#include "WorldPersistReflection.h"
#include "WorldPersistSettings.h"
#include "WorldPersistText.h"
#include "WorldPersistWorker.h"

using namespace reuse::worldpersist;

namespace
{
constexpr const char* PlayedName = "WorldPersist.Played";

uint64 NowInMilliseconds()
{
	return uint64(FDateTime::UtcNow().ToUnixTimestamp()) * 1000;
}

FWorldPersistSlot ToSlot(const SlotInfo& Info)
{
	FWorldPersistSlot Slot;
	Slot.Slot = WorldPersistFromUtf8(Info.Slot);
	Slot.Title = WorldPersistFromUtf8(Info.Title);
	Slot.Map = WorldPersistFromUtf8(Info.Map);
	constexpr int64 TicksAt1970 = 621355968000000000, TicksPerMillisecond = 10000;
	Slot.SavedAt = FDateTime(TicksAt1970 + int64(FMath::Min<uint64>(Info.SavedAtMs, 1ull << 48)) * TicksPerMillisecond);
	Slot.PlaySeconds = Info.PlaySeconds;
	Slot.Objects = int32(FMath::Min<uint64>(Info.Objects, MAX_int32));
	Slot.bAutosave = Info.bAutosave;
	Slot.bUsable = Info.bUsable;
	return Slot;
}

FWorldPersistLoadResult ToLoadResult(const SlotVault::LoadResult& Loaded)
{
	FWorldPersistLoadResult Result;
	Result.bSucceeded = Loaded.Result == SlotVault::LoadResult::Status::Loaded;
	Result.Slot = WorldPersistFromUtf8(Loaded.Info.Slot);
	Result.bLostSomething = Loaded.Report.LostSomething() || !Loaded.Skipped.empty();
	Result.Report = WorldPersistFromUtf8(Loaded.Report.Describe());
	for (const std::string& Skipped : Loaded.Skipped)
	{
		Result.Report += FString(TEXT("; newer but not usable: ")) + WorldPersistFromUtf8(Skipped);
	}
	return Result;
}

/** The player that Actor belongs to, directly or through its owners. */
APlayerState* FindPlayer(AActor* Actor)
{
	for (; Actor; Actor = Actor->GetOwner())
	{
		if (APlayerState* State = Cast<APlayerState>(Actor))
		{
			return State;
		}
		const APawn* Pawn = Cast<APawn>(Actor);
		const AController* Controller = Cast<AController>(Actor);
		if (APlayerState* State = Pawn ? Pawn->GetPlayerState() : Controller ? Controller->PlayerState.Get() : nullptr)
		{
			return State;
		}
	}
	return nullptr;
}

bool BelongsToPlayer(const UWorldPersistComponent& Component)
{
	const AActor* Actor = Component.GetOwner();
	return Component.Scope != EWorldPersistScope::World || Actor->IsA<APlayerState>() || Actor->IsA<APlayerController>();
}

/** The engine numbers level instances as they are loaded during play, so the same room can have another name next time. */
bool IsNumberedInstance(const FString& Level)
{
	FString Before, Number;
	return Level.Split(TEXT("_LevelInstance_"), &Before, &Number) && Number.Len() < 16 && Number.IsNumeric();
}
}

// ---------------------------------------------------------------- life

UWorldPersistSubsystem* UWorldPersistSubsystem::Get(const UObject* Object)
{
	const UWorld* World = Object ? Object->GetWorld() : nullptr;
	const UGameInstance* Game = World ? World->GetGameInstance() : nullptr;
	return Game ? Game->GetSubsystem<UWorldPersistSubsystem>() : nullptr;
}

void UWorldPersistSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	Reflection = MakeShared<FWorldPersistReflection>(*this, Memory);
	SetFolder(GIsEditor ? TEXT("WorldPersist/Editor") : TEXT("WorldPersist"));
	Ticker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateUObject(this, &UWorldPersistSubsystem::Tick));
	FWorldDelegates::LevelAddedToWorld.AddUObject(this, &UWorldPersistSubsystem::OnLevelAdded);
	FWorldDelegates::OnWorldBeginTearDown.AddUObject(this, &UWorldPersistSubsystem::OnWorldEnding);
}

void UWorldPersistSubsystem::Deinitialize()
{
	EndWorld(); // It normally ended before, and its last save is under way.
	if (Worker)
	{
		Worker->Wait();
		Worker.Reset();
	}
	FTSTicker::RemoveTicker(Ticker);
	FWorldDelegates::LevelAddedToWorld.RemoveAll(this);
	FWorldDelegates::OnWorldBeginTearDown.RemoveAll(this);
	Super::Deinitialize();
}

void UWorldPersistSubsystem::SetFolder(const FString& Folder)
{
	if (Worker)
	{
		UE_LOG(LogWorldPersist, Error, TEXT("SetFolder came too late: a map has already started."));
		return;
	}
	Root = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir()) / Folder;
}

void UWorldPersistSubsystem::Open()
{
	const UWorldPersistSettings* Settings = GetDefault<UWorldPersistSettings>();
	FWorldPersistMigrations::Collect(Schema);
	VaultOptions Options;
	Options.AutosaveSlots = uint32(FMath::Max(Settings->AutosaveSlots, 2));
	Worker = MakeShared<FWorldPersistWorker>(Root, Options);

	// The first map needs its state at once, so here the game waits for the disk.
	SlotVault& Vault = Worker->WaitForVault();
	const SlotVault::LoadResult Profiles = Vault.LoadProfiles();
	if (Profiles.Result == SlotVault::LoadResult::Status::Failed || Profiles.Report.LostSomething())
	{
		UE_LOG(LogWorldPersist, Error, TEXT("Player profiles: %s"), *WorldPersistFromUtf8(Profiles.Report.Describe()));
	}
	Memory.Load(Scope::Profile, Profiles.State);
	if (GIsEditor ? Settings->bLoadAtStartInEditor : Settings->bLoadAtStart)
	{
		const SlotVault::LoadResult World = Vault.LoadNewest();
		LastLoad = ToLoadResult(World);
		LastLoad.Objects = int32(Memory.Load(Scope::World, World.State).Objects);
		PlaySeconds = World.Info.PlaySeconds;
		if (LastLoad.bLostSomething || World.Result == SlotVault::LoadResult::Status::Failed)
		{
			UE_LOG(LogWorldPersist, Error, TEXT("Slot \"%s\": %s"), *LastLoad.Slot, *LastLoad.Report);
		}
		else if (LastLoad.bSucceeded)
		{
			UE_LOG(LogWorldPersist, Log, TEXT("Continuing from slot \"%s\" with %d objects."), *LastLoad.Slot, LastLoad.Objects);
		}
	}
	UpdateSlots();
}

void UWorldPersistSubsystem::StartWorld(UWorld& World)
{
	if (!bAway)
	{
		EndWorld(); // Nobody announced the end of the last one.
	}
	// Between two maps a seamless travel shows an empty one, where the old game mode is still in charge.
	const AGameModeBase* Mode = World.GetAuthGameMode();
	if (World.GetNetMode() == NM_Client || !World.IsGameWorld() || (Mode && Mode->HasActorBegunPlay()))
	{
		EarlyLevels.Reset();
		return;
	}
	if (!Worker)
	{
		Open();
	}
	bAway = false;
	Playing = &World;
	SinceAutosave = 0.f;
	MapName = LevelName(World.PersistentLevel);

	bPlayedBefore = Memory.Locate(ObjectId::FromName(WorldPersistToUtf8(MapName), PlayedName)) != PersistentWorld::Presence::Unknown;

	TArray<TWeakObjectPtr<UWorldPersistComponent>> Arrived;
	Swap(Arrived, Carried);
	for (const TWeakObjectPtr<UWorldPersistComponent>& Each : Arrived)
	{
		if (UWorldPersistComponent* Component = Each.Get(); Component && Component->HasBegunPlay() && Component->GetWorld() == &World)
		{
			Component->bCarried = true;
			Add(*Component);
		}
	}
	SpawnSaved(World.PersistentLevel);
	for (const TWeakObjectPtr<ULevel>& Level : EarlyLevels)
	{
		if (Level.IsValid() && Level->GetWorld() == &World && LevelName(Level.Get()) != MapName)
		{
			SpawnSaved(Level.Get());
		}
	}
	EarlyLevels.Reset();
	// In a partitioned world most actors are elsewhere, not missing.
	bReportMissing = !World.IsPartitionedWorld();
}

void UWorldPersistSubsystem::OnWorldEnding(UWorld* World)
{
	if (World && World == GetWorld())
	{
		EndWorld();
	}
}

void UWorldPersistSubsystem::EndWorld()
{
	if (bLoading)
	{
		Worker->Wait(); // What it loads replaces the world that is about to be saved here.
	}
	Playing.Reset();
	Restored.Reset();
	Respawned.Reset();
	if (bAway && Components.IsEmpty() && WaitingPlayers.IsEmpty())
	{
		return;
	}
	// One moment for everything, before actors begin to disappear one by one. After a load only profiles are left,
	// and a save would name this map for a world that belongs in another.
	if (GetDefault<UWorldPersistSettings>()->bSaveWhenLeaving && !bAway)
	{
		Requests.Add({FString(), FString(), true});
	}
	Memory.BeginGather();
	FinishGather();
	Carried = MoveTemp(WaitingPlayers);
	WaitingPlayers.Reset();
	for (const TPair<uint64, TWeakObjectPtr<UWorldPersistComponent>>& Each : Components)
	{
		if (UWorldPersistComponent* Component = Each.Value.Get())
		{
			if (!Component->StableName.IsNone() && Memory.IsLive(Each.Key))
			{
				Component->Defaults = Memory.DefaultsOf(Each.Key);
			}
			Component->Object = 0;
			Carried.Add(Component);
		}
		Memory.Unregister(Each.Key, false);
		Reflection->Forget(Each.Key);
	}
	Components.Reset();
	bAway = true;
}

void UWorldPersistSubsystem::MarkMapPlayed()
{
	const ObjectInfo Info{ObjectId::FromName(WorldPersistToUtf8(MapName), PlayedName), Scope::World, ObjectKind::Placed, Tracking::Explicit, 0, 0};
	const Handle Played = Memory.Register(Info, {}).Object;
	Value Mark = Value::MakeStruct();
	Mark.Set(MakeNameId("Played"), Value::MakeBool(true));
	Memory.Submit(Played, {{0, MakeLongId("WorldPersist.Map"), 1, true, Mark}});
	Memory.Unregister(Played, false);
}

FString UWorldPersistSubsystem::LevelName(const ULevel* Level) const
{
	const auto PackageOf = [](const ULevel* Each)
	{
		const FString Path = Each->GetPathName();
		FString Package, Rest;
		return UWorld::RemovePIEPrefix(Path.Split(TEXT("."), &Package, &Rest) ? Package : Path);
	};
	const FString Name = PackageOf(Level);
	// Cells of a partitioned world are cut differently in every build. Their actors belong to the map.
	const UWorld* World = Level->GetWorld();
	const bool bCell = Name.Contains(TEXT("/_Generated_/")) || Name.StartsWith(TEXT("/Memory/"));
	return bCell && World ? PackageOf(World->PersistentLevel) : Name;
}

// ---------------------------------------------------------------- objects

ObjectInfo UWorldPersistSubsystem::InfoFor(const UWorldPersistComponent& Component, ObjectKind Kind) const
{
	const AActor* Actor = Component.GetOwner();
	ObjectInfo Info;
	Info.Kind = Kind;
	Info.Where = Component.Scope == EWorldPersistScope::PlayerProfile ? Scope::Profile : Scope::World;
	Info.Track = Component.Tracking == EWorldPersistTracking::Automatic ? Tracking::Automatic : Tracking::Explicit;
	const FString Level = Kind == ObjectKind::Player ? MapName : LevelName(Actor->GetLevel());
	Info.Level = MakeLongId(WorldPersistToUtf8(Level));
	return Info;
}

void UWorldPersistSubsystem::Add(UWorldPersistComponent& Component)
{
	AActor* Actor = Component.GetOwner();
	if (bAway || Component.Object != 0 || Actor->GetNetMode() == NM_Client)
	{
		return;
	}
	if (Actor->FindComponentByClass<UWorldPersistComponent>() != &Component)
	{
		UE_LOG(LogWorldPersist, Error, TEXT("%s has more than one World Persist component. Only the first is used."), *Actor->GetPathName());
		return;
	}
	if (BelongsToPlayer(Component))
	{
		// Who the player is becomes known a little later.
		WaitingPlayers.AddUnique(&Component);
		return;
	}

	FName Name = Component.StableName;
	if (Name.IsNone())
	{
		// The engine makes these in every map, so they must not be made again by the save. There is one of each per map.
		Name = Actor->IsA<AGameStateBase>() ? FName(TEXT("GameState")) : Actor->IsA<AGameModeBase>() ? FName(TEXT("GameMode")) : NAME_None;
		if (!Name.IsNone())
		{
			ObjectInfo Info = InfoFor(Component, ObjectKind::Placed);
			Info.Id = ObjectId::FromName(WorldPersistToUtf8(MapName), WorldPersistToUtf8(Name.ToString()));
			Register(Component, Info);
			return;
		}
	}
	if (!Name.IsNone())
	{
		ObjectInfo Info = InfoFor(Component, ObjectKind::Placed);
		Info.Id = ObjectId::FromName("", WorldPersistToUtf8(Name.ToString()));
		Register(Component, Info);
	}
	else if (Actor->IsChildActor())
	{
		UE_LOG(LogWorldPersist, Warning, TEXT("%s is made by a child actor component. Give its World Persist component a Stable Name to save it."), *Actor->GetPathName());
	}
	else if (IsNumberedInstance(LevelName(Actor->GetLevel())))
	{
		UE_CLOG(!bLevelInstanceWarned, LogWorldPersist, Warning, TEXT("%s is in a level instance that was loaded during play. Give the World Persist components in it Stable Names to save them."), *Actor->GetPathName());
		bLevelInstanceWarned = true;
	}
	else if (!Component.bSpawned && (Actor->HasAnyFlags(RF_WasLoaded) || Actor->IsNetStartupActor()))
	{
		ObjectInfo Info = InfoFor(Component, ObjectKind::Placed);
		Info.Id = ObjectId::FromName(WorldPersistToUtf8(LevelName(Actor->GetLevel())), WorldPersistToUtf8(Actor->GetName()));
		Register(Component, Info);
	}
	else
	{
		Component.bSpawned = true;
		ObjectInfo Info = InfoFor(Component, ObjectKind::Spawned);
		Info.Class = Memory.LearnName(WorldPersistToUtf8(Actor->GetClass()->GetPathName()));
		if (!Component.Id.IsNull())
		{
			Info.Id = Component.Id; // It was here before: its level was only hidden, or it came along from the last map.
		}
		else if (!Respawned.RemoveAndCopyValue(Actor, Info.Id))
		{
			const FGuid New = FGuid::NewGuid();
			Info.Id = {(uint64(New.A) << 32) | New.B, (uint64(New.C) << 32) | New.D};
		}
		Register(Component, Info);
	}
}

bool UWorldPersistSubsystem::AddPlayer(UWorldPersistComponent& Component)
{
	AActor* Actor = Component.GetOwner();
	APlayerState* Player = FindPlayer(Actor);
	if (!Player || Player->IsInactive())
	{
		return false; // Nobody yet, or a copy that the engine keeps of a player who left. They may get it back.
	}
	const FString* Given = PlayerKeys.Find(Player);
	if (const int32 Number = Player->GetPlayerId(); Number != 0)
	{
		if (Given)
		{
			PlayerKeysByNumber.Add(Number, *Given);
		}
		else
		{
			Given = PlayerKeysByNumber.Find(Number);
		}
	}
	if (Player->IsABot() && !Given)
	{
		return true; // Nobody who could come back.
	}
	FString Key = Given ? *Given : FString();
	if (Key.IsEmpty() && Player->GetUniqueId().IsValid())
	{
		Key = Player->GetUniqueId().ToString();
	}
	if (Key.IsEmpty())
	{
		Key = Player->GetPlayerName();
		if (Key.IsEmpty())
		{
			return false;
		}
		if (!bPlayerNameWarned)
		{
			bPlayerNameWarned = true;
			UE_LOG(LogWorldPersist, Warning, TEXT("Player %s has no online id, so their name decides which state they get. Use SetPlayerKey if you know better."), *Key);
		}
	}

	FString Role = Component.StableName.ToString();
	if (Component.StableName.IsNone())
	{
		Role = Actor->IsA<APlayerState>() ? TEXT("State") : Actor->IsA<AController>() ? TEXT("Controller") : Actor->IsA<APawn>() ? TEXT("Pawn") : TEXT("");
		if (Role.IsEmpty())
		{
			UE_LOG(LogWorldPersist, Error, TEXT("%s belongs to a player. Give its World Persist component a Stable Name, so that it can be told apart from their other actors."),
				*Actor->GetPathName());
			return true;
		}
	}
	ObjectInfo Info = InfoFor(Component, ObjectKind::Player);
	Info.Id = ObjectId::FromName("player:" + WorldPersistToUtf8(Key), WorldPersistToUtf8(Role));
	Component.Player = Player;

	const Handle Old = Memory.FindObject(Info.Id);
	if (UWorldPersistComponent* Before = Components.FindRef(Old).Get())
	{
		// The same player with a new body died, and starts afresh. After a lost connection it is a new player state,
		// and what the old body had goes to the new one.
		const bool bNewBody = Before->Player == Component.Player && Info.Where == Scope::World;
		Forget(*Before, bNewBody);
	}
	Register(Component, Info);
	return true;
}

void UWorldPersistSubsystem::Register(UWorldPersistComponent& Component, const ObjectInfo& Info)
{
	AActor* Actor = Component.GetOwner();
	Component.Id = Info.Id;
	const bool bPlaced = Info.Kind == ObjectKind::Placed, bPlayer = Info.Kind == ObjectKind::Player;
	const PartList Defaults = !bPlaced ? Reflection->CaptureTemplate(Component) : Component.Defaults.empty() ? Reflection->Capture(Component, 0)
		: std::move(Component.Defaults);
	Component.Defaults.clear();
	bool bCarried = Component.bCarried, bCopied = false;
	Component.bCarried = false;
	if (Actor->IsA<APlayerState>())
	{
		// When the map changes, and for a player who left, the engine makes a new player state and copies values to it.
		// Values from before a load belong to a world that is gone.
		const auto Known = PlayerStates.find(Info.Id);
		bCopied = Known != PlayerStates.end();
		bCarried |= bCopied && Info.Where == Scope::World && Known->second != LoadedWorlds;
		PlayerStates[Info.Id] = LoadedWorlds;
	}
	PartList Now;
	MergeRules Rules;
	bool bOtherMap = bCarried;
	if (bPlayer && !bCarried)
	{
		Now = Reflection->Capture(Component, 0);
		for (const TPair<FName, EWorldPersistMergeRule>& Each : Component.RejoinRules)
		{
			static_assert(int32(EWorldPersistMergeRule::Union) == int32(MergeRule::Union) && int32(EWorldPersistMergeRule::Highest) == int32(MergeRule::Most));
			const MergeRule Rule = MergeRule(Each.Value);
			Rules[MakeNameId(WorldPersistToUtf8(Each.Key.ToString()))] = bCopied && Rule == MergeRule::Add ? MergeRule::AddOnce : Rule;
		}
		ObjectRecord Before;
		bOtherMap = Memory.Read(Info.Id, Before) && Before.Level != Info.Level;
	}

	Registration Result = Memory.Register(Info, Defaults, bPlayer && !bCarried ? &Now : nullptr, Rules);
	if (!Result.Note.empty())
	{
		UE_LOG(LogWorldPersist, Error, TEXT("%s: %s.%s"), *Actor->GetPathName(), *WorldPersistFromUtf8(Result.Note),
			Result.bReadOnly ? TEXT(" Its record is kept as it is, and changes are not saved.") : TEXT(" It is not saved."));
	}
	if (Result.Result == Registration::Status::Destroyed)
	{
		Actor->Destroy();
		return;
	}
	if (Result.Result == Registration::Status::Refused)
	{
		return;
	}
	Component.Object = Result.Object;
	Component.bReadOnly = Result.bReadOnly;
	Component.bHasPointers = Reflection->HasPointers(Component);
	Components.Add(Result.Object, &Component);
	for (const Handle Owner : Memory.ReferencesTo(Info.Id))
	{
		if (UWorldPersistComponent* Pointing = Components.FindRef(Owner).Get())
		{
			Reflection->Reconnect(*Pointing, Info.Id);
		}
	}
	const bool bKnown = Result.Result == Registration::Status::Known;
	if (bCarried || (bKnown && Info.Kind == ObjectKind::Spawned))
	{
		// Fields that had their default value when it was saved may have another now: from a construction script, or
		// from the last map.
		PartList Whole;
		for (const Part& Default : Defaults)
		{
			const auto Changed = std::find_if(Result.Changes.begin(), Result.Changes.end(), [&Default](const Part& C) { return C.Slot == Default.Slot && C.Type == Default.Type; });
			const bool bChanged = Changed != Result.Changes.end();
			if (bChanged || bCarried || !Default.bOpen)
			{
				Whole.push_back(Default);
				Whole.back().Fields = bChanged ? ApplyDelta(Default.Fields, Changed->Fields) : Default.Fields;
			}
		}
		Result.Changes = std::move(Whole);
	}
	if (bKnown || bCarried)
	{
		Reflection->Apply(Component, Result.Changes, !bOtherMap);
	}
	if (bKnown)
	{
		Component.bRestored = true;
		Restored.Add(&Component);
	}
}

void UWorldPersistSubsystem::Remove(UWorldPersistComponent& Component, bool bDestroyed)
{
	WaitingPlayers.Remove(&Component);
	if (!Memory.IsLive(Component.Object))
	{
		return;
	}
	const AActor* Actor = Component.GetOwner();
	if (bDestroyed && BelongsToPlayer(Component))
	{
		// A pawn that is destroyed while its player stays has died. Anything else means that the player left.
		// The pawn has already let go of its controller, but the player state is still owned by it.
		const APlayerState* Player = Component.Player.Get();
		const AActor* Controller = Player ? Player->GetOwner() : nullptr;
		const bool bLeft = !IsValid(Player) || Player->IsActorBeingDestroyed() || (Controller && Controller->IsActorBeingDestroyed());
		bDestroyed = !bLeft && Component.Scope != EWorldPersistScope::PlayerProfile && !Actor->IsA<AController>();
	}
	Forget(Component, bDestroyed);
}

void UWorldPersistSubsystem::Forget(UWorldPersistComponent& Component, bool bDestroyed)
{
	NotePointers(bDestroyed);
	if (!bDestroyed)
	{
		Look(Component.Object);
		Component.Defaults = Memory.DefaultsOf(Component.Object);
	}
	Memory.Unregister(Component.Object, bDestroyed);
	Reflection->Forget(Component.Object);
	Components.Remove(Component.Object);
	Component.Object = 0;
}

void UWorldPersistSubsystem::NotePointers(bool bDestroyed)
{
	if (!bDestroyed)
	{
		// A level leaves with all its actors at once. The first one speaks for all.
		if (PointersNotedInFrame == GFrameCounter)
		{
			return;
		}
		PointersNotedInFrame = GFrameCounter;
	}
	for (const Handle Owner : Memory.LookBeforeLosing(bDestroyed))
	{
		if (const UWorldPersistComponent* Component = Components.FindRef(Owner).Get(); Component && Component->bHasPointers)
		{
			Reflection->NotePointers(*Component);
		}
	}
}

void UWorldPersistSubsystem::MarkChanged(const UWorldPersistComponent& Component)
{
	Memory.MarkDirty(Component.Object);
}

void UWorldPersistSubsystem::SpawnSaved(ULevel* Level)
{
	for (const ObjectId& Id : Memory.SpawnedIn(MakeLongId(WorldPersistToUtf8(LevelName(Level)))))
	{
		ObjectRecord Record;
		if (!Memory.Read(Id, Record))
		{
			continue;
		}
		const FString Path = WorldPersistFromUtf8(Memory.NameOf(Record.Class));
		UClass* Class = FSoftClassPath(Path).TryLoadClass<AActor>();
		if (!Class)
		{
			UE_LOG(LogWorldPersist, Error, TEXT("A saved actor cannot be made because the class %s is gone. It stays in the save. If you renamed the class, add a migration."), *Path);
			continue;
		}
		FActorSpawnParameters Params;
		Params.OverrideLevel = Level;
		Params.bDeferConstruction = true;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		const FTransform Transform = FWorldPersistReflection::FindTransform(Record.Parts);
		AActor* Actor = Level->GetWorld()->SpawnActor<AActor>(Class, Transform, Params);
		if (!Actor)
		{
			continue;
		}
		// It begins play in here, or when the world starts.
		Respawned.Add(Actor, Id);
		Actor->FinishSpawning(Transform);
		if (IsValid(Actor) && !Actor->FindComponentByClass<UWorldPersistComponent>())
		{
			UE_LOG(LogWorldPersist, Error, TEXT("%s was saved but has no World Persist component any more, so it was not made."), *Path);
			Respawned.Remove(Actor);
			Actor->Destroy();
		}
	}
}

void UWorldPersistSubsystem::OnLevelAdded(ULevel* Level, UWorld* World)
{
	if (!Level || World != GetWorld())
	{
		return;
	}
	if (bAway || World != Playing.Get())
	{
		EarlyLevels.AddUnique(Level);
	}
	else if (LevelName(Level) != MapName)
	{
		SpawnSaved(Level);
	}
}

AActor* UWorldPersistSubsystem::FindActor(const ObjectId& Id) const
{
	const UWorldPersistComponent* Component = Components.FindRef(Memory.FindObject(Id)).Get();
	return Component ? Component->GetOwner() : nullptr;
}

ObjectId UWorldPersistSubsystem::FindId(const AActor& Actor) const
{
	const UWorldPersistComponent* Component = Actor.FindComponentByClass<UWorldPersistComponent>();
	return Component ? Component->Id : ObjectId();
}

void UWorldPersistSubsystem::SetPlayerKey(APlayerState* Player, const FString& Key)
{
	if (Player)
	{
		PlayerKeys.Add(Player, Key);
	}
}

void UWorldPersistSubsystem::AnnounceRestored()
{
	TArray<TWeakObjectPtr<UWorldPersistComponent>> Ready;
	Swap(Ready, Restored);
	for (const TWeakObjectPtr<UWorldPersistComponent>& Each : Ready)
	{
		UWorldPersistComponent* Component = Each.Get();
		if (!Component || Component->Object == 0)
		{
			continue;
		}
		AActor* Actor = Component->GetOwner();
		TArray<UActorComponent*> Parts;
		Actor->GetComponents(Parts);
		if (Actor->Implements<UWorldPersistCustom>())
		{
			IWorldPersistCustom::Execute_AfterPersistentLoad(Actor);
		}
		for (UActorComponent* Part : Parts)
		{
			if (IsValid(Part) && Part->Implements<UWorldPersistCustom>())
			{
				IWorldPersistCustom::Execute_AfterPersistentLoad(Part);
			}
		}
		Component->OnRestored.Broadcast(Component);
	}
}

// ---------------------------------------------------------------- saving

EWorldPersistRequest UWorldPersistSubsystem::CheckServer() const
{
	const UWorld* World = GetWorld();
	return !World || World->GetNetMode() == NM_Client || !Worker ? EWorldPersistRequest::NotServer
		: bLoading || bAway ? EWorldPersistRequest::Busy : EWorldPersistRequest::Started;
}

EWorldPersistRequest UWorldPersistSubsystem::Request(FRequest&& Wanted)
{
	const EWorldPersistRequest Answer = CheckServer();
	if (Answer != EWorldPersistRequest::Started)
	{
		return Answer;
	}
	std::string Clean;
	if (!Wanted.bAutosave && !SlotVault::CleanName(WorldPersistToUtf8(Wanted.Slot), Clean))
	{
		return EWorldPersistRequest::BadSlotName;
	}
	Requests.Add(MoveTemp(Wanted));
	if (Memory.BeginGather())
	{
		GatherFrames = 0;
	}
	return Answer;
}

EWorldPersistRequest UWorldPersistSubsystem::SaveGame(const FString& Slot, const FString& Title)
{
	return Request({Slot, Title, false});
}

EWorldPersistRequest UWorldPersistSubsystem::Autosave()
{
	return Request({FString(), FString(), true});
}

bool UWorldPersistSubsystem::SaveGameNow(const FString& Slot, const FString& Title)
{
	if (Request({Slot, Title, false}) != EWorldPersistRequest::Started)
	{
		return false;
	}
	FinishGather();
	Worker->Wait();
	return bLastSaveWorked;
}

void UWorldPersistSubsystem::Look(Handle Object)
{
	UWorldPersistComponent* Component = Components.FindRef(Object).Get();
	if (!Component || Component->bReadOnly)
	{
		return;
	}
	if (Component->Tracking == EWorldPersistTracking::Automatic && !Memory.NeedsCapture(Object, Reflection->Fingerprint(*Component, Object)))
	{
		return;
	}
	if (!Memory.Submit(Object, Reflection->Capture(*Component, Object)))
	{
		UE_LOG(LogWorldPersist, Error, TEXT("%s was not saved: it holds more than a million values, or nests them more than 24 deep."), *Component->GetOwner()->GetPathName());
	}
}

void UWorldPersistSubsystem::FinishGather()
{
	const double Start = FPlatformTime::Seconds();
	if (Memory.LiveCount() > 0 && !bAway)
	{
		MarkMapPlayed(); // Not for a menu, which would then have saves of its own.
	}
	Memory.BeginCut();
	Handle Object = 0;
	while (Memory.Next(Object))
	{
		Look(Object);
	}
	ChangeSet Changes;
	Memory.EndCut(Changes);
	if (Memory.Unstable() > 0)
	{
		UE_LOG(LogWorldPersist, Error, TEXT("%d actors keep calling Mark Changed while they are being saved. Do not change anything in Gather Persistent Data."), int32(Memory.Unstable()));
	}
	const float Milliseconds = float((FPlatformTime::Seconds() - Start) * 1000.);
	SinceAutosave = 0.f;

	SlotInfo Info;
	Info.Map = WorldPersistToUtf8(MapName);
	Info.SavedAtMs = NowInMilliseconds();
	Info.PlaySeconds = PlaySeconds;
	const int32 Frames = GatherFrames + 1;
	GatherFrames = 0;
	TArray<FRequest> Now;
	Swap(Now, Requests);
	for (const FRequest& Wanted : Now)
	{
		if (Wanted.bAutosave && Changes.empty() && !bUnwritten)
		{
			continue; // Would push out an older automatic save for nothing.
		}
		Info.Title = WorldPersistToUtf8(Wanted.Title);
		bUnwritten = false;
		Worker->Run([Changes = MoveTemp(Changes), Info, bAutosave = Wanted.bAutosave, Slot = WorldPersistToUtf8(Wanted.Slot)](SlotVault& Vault)
		{
			return bAutosave ? Vault.Autosave(Changes, Info) : Vault.Save(Slot, Changes, Info);
		}, [this, Frames, Milliseconds](const SlotVault::SaveResult& Saved)
		{
			FWorldPersistSaveResult Result;
			Result.bSucceeded = bLastSaveWorked = Saved.bOk;
			bUnwritten |= !Saved.bOk;
			Result.Slot = WorldPersistFromUtf8(Saved.Slot);
			Result.Problem = WorldPersistFromUtf8(Saved.Problem);
			Result.ChangesWritten = int32(Saved.EntriesWritten);
			Result.BytesWritten = int32(FMath::Min<uint64>(Saved.BytesWritten, MAX_int32));
			Result.Frames = Frames;
			Result.CutMilliseconds = Milliseconds;
			if (Saved.bOk)
			{
				UE_LOG(LogWorldPersist, Log, TEXT("Saved \"%s\": %d changes, %d bytes, collected over %d frames, %.2f ms in the last."),
					*Result.Slot, Result.ChangesWritten, Result.BytesWritten, Frames, Milliseconds);
			}
			else
			{
				UE_LOG(LogWorldPersist, Error, TEXT("Saving \"%s\" failed: %s. Nothing is lost while the game runs; the next save tries again."), *Result.Slot, *Result.Problem);
			}
			OnSaved.Broadcast(Result);
		});
		Changes.clear(); // The vault has them now, whichever slot comes next.
	}
	if (!Changes.empty() && Worker)
	{
		// Nobody asked for a file, but the next one must have this.
		bUnwritten = true;
		Worker->Run([Changes = MoveTemp(Changes)](SlotVault& Vault) { Vault.TakeIn(Changes); return true; }, [](bool) {});
	}
	else if (!Now.IsEmpty())
	{
		UpdateSlots();
	}
}

void UWorldPersistSubsystem::UpdateSlots()
{
	Worker->Run([](SlotVault& Vault) { return Vault.List(); }, [this](const std::vector<SlotInfo>& Found)
	{
		Slots.Reset();
		for (const SlotInfo& Each : Found)
		{
			Slots.Add(ToSlot(Each));
		}
		OnSlotsChanged.Broadcast();
	});
}

EWorldPersistRequest UWorldPersistSubsystem::DeleteSlot(const FString& Slot)
{
	std::string Clean;
	if (!SlotVault::CleanName(WorldPersistToUtf8(Slot), Clean))
	{
		return EWorldPersistRequest::BadSlotName;
	}
	const EWorldPersistRequest Answer = CheckServer();
	if (Answer == EWorldPersistRequest::Started)
	{
		Worker->Run([Clean](SlotVault& Vault) { return Vault.Delete(Clean); }, [Slot](bool bDeleted)
		{
			UE_CLOG(!bDeleted, LogWorldPersist, Error, TEXT("Slot \"%s\" could not be deleted completely. It will be removed the next time."), *Slot);
		});
		UpdateSlots();
	}
	return Answer;
}

// ---------------------------------------------------------------- loading

EWorldPersistRequest UWorldPersistSubsystem::LoadGame(const FString& Slot)
{
	std::string Clean;
	if (!SlotVault::CleanName(WorldPersistToUtf8(Slot), Clean))
	{
		return EWorldPersistRequest::BadSlotName;
	}
	const EWorldPersistRequest Answer = CheckServer();
	if (Answer != EWorldPersistRequest::Started)
	{
		return Answer;
	}
	if (Memory.IsGathering())
	{
		FinishGather(); // Somebody asked for a save first. It must hold the old world.
	}
	Worker->Wait();
	if (CheckServer() != EWorldPersistRequest::Started)
	{
		return EWorldPersistRequest::Busy; // Somebody who heard about that save was faster.
	}
	const FWorldPersistSlot* Known = Slots.FindByPredicate([Name = WorldPersistFromUtf8(Clean)](const FWorldPersistSlot& Each) { return Each.Slot == Name; });
	if (!Known)
	{
		return EWorldPersistRequest::NoSuchSlot;
	}
	const FString Map = Known->Map;
	if (!FPackageName::DoesPackageExist(Map))
	{
		return EWorldPersistRequest::MapMissing;
	}
	bLoading = true;
	Worker->Run([Clean](SlotVault& Vault) { return Vault.Load(Clean); }, [this, Map](const SlotVault::LoadResult& Loaded)
	{
		bLoading = false;
		LastLoad = ToLoadResult(Loaded);
		if (LastLoad.bSucceeded)
		{
			LastLoad.Objects = ReplaceWorld(Loaded.State);
			PlaySeconds = Loaded.Info.PlaySeconds;
			LastLoad.bSucceeded = TravelTo(Map);
		}
		if (!LastLoad.bSucceeded || LastLoad.bLostSomething)
		{
			UE_LOG(LogWorldPersist, Error, TEXT("Loading \"%s\": %s"), *LastLoad.Slot, *LastLoad.Report);
		}
		OnLoaded.Broadcast(LastLoad);
	});
	return Answer;
}

EWorldPersistRequest UWorldPersistSubsystem::NewGame(const FString& Map)
{
	const EWorldPersistRequest Answer = CheckServer();
	if (Answer != EWorldPersistRequest::Started)
	{
		return Answer;
	}
	if (!FPackageName::DoesPackageExist(Map))
	{
		return EWorldPersistRequest::MapMissing;
	}
	if (Memory.IsGathering())
	{
		FinishGather();
	}
	Worker->Run([](SlotVault& Vault) { Vault.NewWorld(); return true; }, [](bool) {});
	ReplaceWorld({});
	PlaySeconds = 0.;
	LastLoad = {};
	TravelTo(Map);
	return Answer;
}

int32 UWorldPersistSubsystem::ReplaceWorld(const StateMap& State)
{
	for (const TPair<uint64, TWeakObjectPtr<UWorldPersistComponent>>& Each : Components)
	{
		if (UWorldPersistComponent* Component = Each.Value.Get(); Component && !Component->StableName.IsNone())
		{
			Component->Defaults = Memory.DefaultsOf(Each.Key); // In case it comes along to the next map.
		}
	}
	++LoadedWorlds;
	// From here on the actors of the old map are strangers: nothing they do reaches the save.
	return int32(Memory.Load(Scope::World, State).Objects);
}

bool UWorldPersistSubsystem::TravelTo(const FString& Map)
{
	bAway = true;
	Restored.Reset();
	UWorld* World = GetWorld();
	// Relative, so that a listen server keeps listening. Works without a network too.
	// When the world is ending already, whichever map comes next finds the new state.
	if (!World || World->bIsTearingDown || World->ServerTravel(Map))
	{
		return true;
	}
	LastLoad.Report += FString(TEXT("; the state was replaced, but the server refused to travel to ")) + Map;
	UE_LOG(LogWorldPersist, Error, TEXT("The server refused to travel to %s. Nothing is saved until another map starts."), *Map);
	return false;
}

// ---------------------------------------------------------------- every frame

bool UWorldPersistSubsystem::Tick(float DeltaSeconds)
{
#if WITH_EDITOR
	Reflection->ForgetClasses();
#endif
	if (!Worker)
	{
		return true;
	}
	Worker->Poll();
	if (bAway)
	{
		return true;
	}

	TArray<TWeakObjectPtr<UWorldPersistComponent>> Waiting;
	Swap(Waiting, WaitingPlayers);
	for (const TWeakObjectPtr<UWorldPersistComponent>& Each : Waiting)
	{
		if (UWorldPersistComponent* Component = Each.Get(); Component && !AddPlayer(*Component))
		{
			WaitingPlayers.Add(Component);
		}
	}
	AnnounceRestored();
	if (bReportMissing)
	{
		bReportMissing = false;
		const int32 Missing = int32(Memory.MissingIn(MakeLongId(WorldPersistToUtf8(MapName))).size());
		UE_CLOG(Missing > 0, LogWorldPersist, Warning, TEXT("%s: %d saved actors are not in the map any more. If you renamed them, add a migration."), *MapName, Missing);
	}

	const UWorldPersistSettings* Settings = GetDefault<UWorldPersistSettings>();
	PlaySeconds += DeltaSeconds;
	SinceAutosave += DeltaSeconds;
	if (!bLoading && Settings->AutosaveSeconds > 0.f && SinceAutosave >= Settings->AutosaveSeconds && !Memory.IsGathering())
	{
		Autosave();
	}
	if (Memory.IsGathering())
	{
		++GatherFrames;
		const double End = FPlatformTime::Seconds() + FMath::Clamp(Settings->FrameBudgetMilliseconds, 0.05f, 20.f) / 1000.;
		Handle Object = 0;
		bool bMore = true;
		while (bMore && FPlatformTime::Seconds() < End)
		{
			bMore = Memory.Next(Object);
			if (bMore)
			{
				Look(Object);
			}
		}
		if (!bMore)
		{
			FinishGather();
		}
	}
	else
	{
		WarnAboutMissingMark();
	}
	return true;
}

void UWorldPersistSubsystem::WarnAboutMissingMark()
{
#if !UE_BUILD_SHIPPING
	// One actor per frame, so it takes a while but costs nothing.
	if (AuditQueue.IsEmpty())
	{
		Components.GenerateKeyArray(AuditQueue);
	}
	const Handle Object = AuditQueue.IsEmpty() ? 0 : AuditQueue.Pop();
	const UWorldPersistComponent* Component = Components.FindRef(Object).Get();
	if (Component && Component->Tracking == EWorldPersistTracking::Explicit && !Memory.Audit(Object, Reflection->Fingerprint(*Component, Object)))
	{
		UE_LOG(LogWorldPersist, Warning, TEXT("%s changed without Mark Changed, so the change will not be saved."), *Component->GetOwner()->GetPathName());
	}
#endif
}

static FAutoConsoleCommandWithWorldAndArgs GWorldPersistCommand(TEXT("WorldPersist"),
	TEXT("WorldPersist save|load|delete <slot>, new <map>, or list. On the server."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		UWorldPersistSubsystem* Persist = UWorldPersistSubsystem::Get(World);
		const FString Verb = Args.IsEmpty() ? FString(TEXT("list")) : Args[0];
		if (!Persist)
		{
			UE_LOG(LogWorldPersist, Error, TEXT("There is no running game."));
			return;
		}
		if (Args.Num() == 2)
		{
			const EWorldPersistRequest Answer = Verb == TEXT("save") ? Persist->SaveGame(Args[1], FString()) : Verb == TEXT("load") ? Persist->LoadGame(Args[1])
				: Verb == TEXT("delete") ? Persist->DeleteSlot(Args[1]) : Verb == TEXT("new") ? Persist->NewGame(Args[1]) : EWorldPersistRequest::NoSuchSlot;
			UE_LOG(LogWorldPersist, Display, TEXT("%s %s: %s"), *Verb, *Args[1], *StaticEnum<EWorldPersistRequest>()->GetNameStringByValue(int64(Answer)));
			return;
		}
		UE_LOG(LogWorldPersist, Display, TEXT("%d actors are saved. Slots, newest first:"), Persist->GetTrackedCount());
		for (const FWorldPersistSlot& Slot : Persist->GetSlots())
		{
			UE_LOG(LogWorldPersist, Display, TEXT("  %s \"%s\" %s, %d objects, %s"), *Slot.Slot, *Slot.Title, *Slot.Map, Slot.Objects, *Slot.SavedAt.ToString());
		}
	}));
