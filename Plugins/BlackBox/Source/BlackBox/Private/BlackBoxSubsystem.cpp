#include "BlackBoxSubsystem.h"

#include "BlackBoxClock.h"
#include "BlackBoxSession.h"
#include "BlackBoxSettings.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Controller.h"
#include "GameFramework/DamageType.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"

#if BLACKBOX_ENABLED

using namespace reuse::blackbox;

namespace
{
constexpr int32 MaxNumbers = 1000; // the engine refuses to replicate arrays of more than 2048

FString RoleIn(const UWorld& World)
{
	const ENetMode Mode = World.GetNetMode();
	return Mode == NM_Client ? TEXT("client") : Mode == NM_Standalone ? TEXT("standalone") : TEXT("server");
}

Value PositionOf(const AActor& Actor)
{
	const FVector At = Actor.GetActorLocation();
	return Value::OfPosition(At.X, At.Y, At.Z);
}

UBlackBoxSubsystem* FindIn(const UWorld* World)
{
	const UGameInstance* Game = World ? World->GetGameInstance() : nullptr;
	return Game ? Game->GetSubsystem<UBlackBoxSubsystem>() : nullptr;
}

FAutoConsoleCommandWithWorldAndArgs AskCommand(TEXT("BlackBox.Ask"),
	TEXT("Answers a question about the last minutes, for example: BlackBox.Ask why zombie 41"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Words, UWorld* World)
	{
		if (UBlackBoxSubsystem* Subsystem = FindIn(World))
		{
			UE_LOG(LogBlackBox, Display, TEXT("%s"), *Subsystem->Ask(FString::Join(Words, TEXT(" "))));
		}
	}));

FAutoConsoleCommandWithWorldAndArgs MarkCommand(TEXT("BlackBox.Mark"),
	TEXT("Records an important \"mark\" event with this text, to find the moment later"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Words, UWorld* World)
	{
		FBlackBox::For(World).Important("mark", nullptr, {{"text", FString::Join(Words, TEXT(" "))}});
	}));
}

bool UBlackBoxSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	return Super::ShouldCreateSubsystem(Outer) && GetDefault<UBlackBoxSettings>()->bEnabled
		&& !FParse::Param(FCommandLine::Get(), TEXT("NoBlackBox"));
}

void UBlackBoxSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	for (const TSoftClassPtr<AActor>& Class : GetDefault<UBlackBoxSettings>()->AlsoTrack)
	{
		if (UClass* Loaded = Class.LoadSynchronous())
		{
			TrackedClasses.Add(Loaded);
		}
	}
	Ticker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateUObject(this, &UBlackBoxSubsystem::Update));
}

void UBlackBoxSubsystem::Deinitialize()
{
	FTSTicker::RemoveTicker(Ticker);
	Stop();
	Super::Deinitialize();
}

void UBlackBoxSubsystem::Stop()
{
	LeaveWorld();
	if (Session)
	{
		Session->Finish();
		Session.Reset();
	}
	Tracked.Reset();
	TrackedKeys.Reset();
	Matched.Reset();
	Players = -1;
}

FBlackBox UBlackBoxSubsystem::Current()
{
	UWorld* World = GetGameInstance()->GetWorld();
	// Within one world only the start of hosting counts: a lost connection is part of the client's story.
	if (World && World->IsGameWorld() && (World != Observed.Get() || !Session || (Session->bAlone && World->GetNetMode() != NM_Standalone)))
	{
		Follow(*World);
	}
	return FBlackBox(Session);
}

void UBlackBoxSubsystem::Follow(UWorld& World)
{
	const FString Role = RoleIn(World);
	if (!Session || Session->Role != Role)
	{
		Stop();
		Session = MakeShared<FBlackBoxSession>(Role);
		UE_LOG(LogBlackBox, Display, TEXT("Recording to %s.*.bbox"), *GetRecordingPath());
	}
	LeaveWorld();
	Observed = &World;
	SpawnHandle = World.AddOnActorSpawnedHandler(FOnActorSpawned::FDelegate::CreateUObject(this, &UBlackBoxSubsystem::OnActorSpawned));
	FBlackBox(Session).Important("map", nullptr, {{"name", UWorld::RemovePIEPrefix(World.GetMapName())}});
	LookAround(World);
}

void UBlackBoxSubsystem::LeaveWorld()
{
	if (UWorld* World = Observed.Get())
	{
		World->RemoveOnActorSpawnedHandler(SpawnHandle);
	}
	Observed.Reset();
}

bool UBlackBoxSubsystem::Update(float DeltaSeconds)
{
	Current();
	UWorld* World = Observed.Get();
	if (!Session || !World)
	{
		return true;
	}
	Session->NoteFrame();
	const double Seconds = FPlatformTime::Seconds();
	const double Frame = LastFrame > 0 ? Seconds - LastFrame : 0;
	LastFrame = Seconds;
	if (Frame > 0)
	{
		Session->Record(Session->Types.Frame, 0, {Value::OfFloat(Frame * 1000)});
		if (Frame * 1000 > GetDefault<UBlackBoxSettings>()->HitchMilliseconds)
		{
			Session->Record(Session->Types.Hitch, 0, {Value::OfFloat(Frame * 1000)});
		}
	}
	RecordPositions(Frame);
	if (Seconds >= NextLook)
	{
		NextLook = Seconds + 1;
		LookAround(*World);
	}
	return true;
}

/** What nobody announces, once a second: actors that came with a level, players, and the clock. */
void UBlackBoxSubsystem::LookAround(UWorld& World)
{
	if (GetDefault<UBlackBoxSettings>()->bTrackPawns)
	{
		for (TActorIterator<APawn> It(&World); It; ++It)
		{
			Follow(**It, true);
		}
	}
	for (UClass* Class : TrackedClasses)
	{
		for (TActorIterator<AActor> It(&World, Class); It; ++It)
		{
			Follow(**It, true);
		}
	}
	if (const AGameStateBase* Game = World.GetGameState())
	{
		TArray<FString> Names;
		for (const APlayerState* Player : Game->PlayerArray)
		{
			if (Player && !Player->IsABot()) // a bot may be called Zombie, and that is no secret
			{
				Names.Add(Player->GetPlayerName());
			}
		}
		Session->HidePlayers(Names);
		if (Names.Num() != Players)
		{
			Players = Names.Num();
			Session->Record(Session->Types.Players, 0, {Value::OfInt(Players)});
		}
	}
	const ENetMode Mode = World.GetNetMode();
	if (Mode == NM_DedicatedServer || Mode == NM_ListenServer)
	{
		FBlackBoxReading Reading;
		Reading.Session = Session->Id;
		Reading.Time = Session->Now();
		Session->Sync(Reading.Session, Reading.Time, 0);
		if (World.HasBegunPlay())
		{
			if (!Clock.IsValid() || Clock->GetWorld() != &World)
			{
				Clock = World.SpawnActor<ABlackBoxClock>();
			}
			if (Clock.IsValid())
			{
				Clock->Show(Reading, NumbersForClients());
			}
		}
	}
	Session->Sweep();
}

TArray<FBlackBoxNumber> UBlackBoxSubsystem::NumbersForClients() const
{
	TArray<FBlackBoxNumber> Numbers;
	for (const FTracked& Mine : Tracked)
	{
		AActor* Actor = Mine.Actor.Get();
		if (Actor && Actor->GetIsReplicated() && Numbers.Num() < MaxNumbers)
		{
			FBlackBoxNumber& Number = Numbers.AddDefaulted_GetRef();
			Number.Actor = Actor;
			Number.Number = int64(Mine.Entity);
		}
	}
	return Numbers;
}

void UBlackBoxSubsystem::HearServer(const FBlackBoxReading& Reading, const TArray<FBlackBoxNumber>& Numbers)
{
	Current();
	if (!Session || Session->bAlone || Reading.Session.IsEmpty())
	{
		return;
	}
	const APlayerController* Player = Observed.IsValid() ? Observed->GetFirstPlayerController() : nullptr;
	Session->Sync(Reading.Session, Reading.Time, Player && Player->PlayerState ? Player->PlayerState->GetPingInMilliseconds() : 0);
	TSet<TObjectKey<AActor>> Here;
	for (const FBlackBoxNumber& Theirs : Numbers)
	{
		const AActor* Actor = Theirs.Actor;
		if (Actor && Theirs.Number > 0)
		{
			const TObjectKey<AActor> Key(Actor);
			Here.Add(Key);
			if (!Matched.Contains(Key))
			{
				Session->SameAs(Actor, Reading.Session, uint64(Theirs.Number));
			}
		}
	}
	Matched = MoveTemp(Here);
}

void UBlackBoxSubsystem::OnActorSpawned(AActor* Actor)
{
	bool bWanted = GetDefault<UBlackBoxSettings>()->bTrackPawns && Actor->IsA<APawn>();
	for (const UClass* Class : TrackedClasses)
	{
		bWanted |= Actor->IsA(Class);
	}
	if (bWanted)
	{
		Follow(*Actor, false);
	}
}

void UBlackBoxSubsystem::Track(AActor* Actor)
{
	Current();
	if (Session && Actor && Actor->GetWorld() == Observed.Get())
	{
		Follow(*Actor, true);
	}
}

void UBlackBoxSubsystem::Follow(AActor& Actor, bool bPlaced)
{
	const TObjectKey<AActor> Key(&Actor);
	if (Actor.IsActorBeingDestroyed() || TrackedKeys.Contains(Key))
	{
		return;
	}
	TrackedKeys.Add(Key);
	FTracked& Mine = Tracked.AddDefaulted_GetRef();
	Mine.Actor = &Actor;
	Mine.Key = Key;
	Mine.Entity = Session->Find(&Actor);
	Actor.OnTakeAnyDamage.AddUniqueDynamic(this, &UBlackBoxSubsystem::OnActorDamaged);
	Actor.OnEndPlay.AddUniqueDynamic(this, &UBlackBoxSubsystem::OnActorEnded);
	Session->Record(Session->Types.Spawn, Mine.Entity, {PositionOf(Actor), Value::OfBool(bPlaced)});
}

/** A few actors in each frame, so that the cost is even. */
void UBlackBoxSubsystem::RecordPositions(double Seconds)
{
	const double Rate = FMath::Clamp(GetDefault<UBlackBoxSettings>()->PositionsPerSecond, 0.f, 30.f);
	PositionsDue = FMath::Min(PositionsDue + Seconds * Rate * Tracked.Num(), double(Tracked.Num()));
	for (; PositionsDue >= 1 && !Tracked.IsEmpty(); PositionsDue -= 1)
	{
		NextPosition = Tracked.IsValidIndex(NextPosition) ? NextPosition : 0;
		FTracked& Mine = Tracked[NextPosition];
		const AActor* Actor = Mine.Actor.Get();
		if (!Actor)
		{
			Session->Record(Session->Types.End, Mine.Entity, {Value::OfText("gone"), Value()});
			TrackedKeys.Remove(Mine.Key);
			Tracked.RemoveAtSwap(NextPosition);
			continue;
		}
		const FVector At = Actor->GetActorLocation();
		if (Mine.Motion.Keep(Session->Now(), At.X, At.Y, At.Z))
		{
			Session->Record(Session->Types.Position, Mine.Entity, {PositionOf(*Actor), Value::OfFloat(Actor->GetVelocity().Size())});
		}
		++NextPosition;
	}
}

void UBlackBoxSubsystem::OnActorDamaged(AActor* Damaged, float Damage, const UDamageType* DamageType, AController* InstigatedBy, AActor* DamageCauser)
{
	if (Session && Damaged)
	{
		const std::string With = DamageCauser ? FBlackBoxSession::KindOf(*DamageCauser) : std::string();
		const std::string Type = DamageType ? FBlackBoxSession::KindOf(*DamageType) : std::string();
		const uint64 By = InstigatedBy ? Session->Find(InstigatedBy) : Session->Find(DamageCauser);
		Session->Record(Session->Types.Damage, Session->Find(Damaged), {Value::OfFloat(Damage), Value::OfEntity(By), Value::OfText(With),
			Value::OfText(Type), PositionOf(*Damaged)});
	}
}

void UBlackBoxSubsystem::OnActorEnded(AActor* Actor, EEndPlayReason::Type EndPlayReason)
{
	const TObjectKey<AActor> Key(Actor);
	if (!Session || !Actor || TrackedKeys.Remove(Key) == 0)
	{
		return;
	}
	const char* Reason = "quit";
	switch (EndPlayReason)
	{
	case EEndPlayReason::Destroyed: Reason = "destroyed"; break;
	case EEndPlayReason::LevelTransition: Reason = "level_change"; break;
	case EEndPlayReason::EndPlayInEditor: Reason = "play_ended"; break;
	case EEndPlayReason::RemovedFromWorld: Reason = "unloaded"; break;
	case EEndPlayReason::Quit: break;
	}
	Session->Record(Session->Types.End, Session->Find(Actor), {Value::OfText(Reason), PositionOf(*Actor)});
	Tracked.RemoveAllSwap([&](const FTracked& Mine) { return Mine.Key == Key; });
}

FString UBlackBoxSubsystem::Ask(const FString& Question)
{
	Current();
	return Session ? Session->Ask(Question) : FString(TEXT("{\"ok\": false, \"error\": \"there is no game world yet\"}"));
}

FString UBlackBoxSubsystem::GetRecordingPath() const
{
	return Session ? FPaths::Combine(Session->Folder.Path, Session->Stem) : FString();
}

#else

bool UBlackBoxSubsystem::ShouldCreateSubsystem(UObject* Outer) const { return false; }
void UBlackBoxSubsystem::Initialize(FSubsystemCollectionBase& Collection) { Super::Initialize(Collection); }
void UBlackBoxSubsystem::Deinitialize() { Super::Deinitialize(); }
FBlackBox UBlackBoxSubsystem::Current() { return FBlackBox(); }
void UBlackBoxSubsystem::Track(AActor* Actor) {}
FString UBlackBoxSubsystem::Ask(const FString& Question) { return FString(); }
FString UBlackBoxSubsystem::GetRecordingPath() const { return FString(); }
bool UBlackBoxSubsystem::Update(float DeltaSeconds) { return false; }
void UBlackBoxSubsystem::HearServer(const FBlackBoxReading& Reading, const TArray<FBlackBoxNumber>& Numbers) {}
void UBlackBoxSubsystem::OnActorDamaged(AActor*, float, const UDamageType*, AController*, AActor*) {}
void UBlackBoxSubsystem::OnActorEnded(AActor*, EEndPlayReason::Type) {}

#endif
