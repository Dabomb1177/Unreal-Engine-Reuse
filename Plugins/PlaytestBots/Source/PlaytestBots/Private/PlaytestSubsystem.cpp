#include "PlaytestSubsystem.h"

#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Controller.h"
#include "GameFramework/GameMode.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PawnMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerStart.h"
#include "GameFramework/PlayerState.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMemory.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/DateTime.h"
#include "Misc/Guid.h"
#include "Misc/OutputDeviceRedirector.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "PlaytestBotController.h"
#include "PlaytestBotsLog.h"
#include "PlaytestFiles.h"
#include "PlaytestGameAdapter.h"
#include "PlaytestSenses.h"
#include "PlaytestSettings.h"
#include "PlaytestWatchdog.h"

using namespace reuse::playtestbots;
using PlaytestBots::FeetOf;
using PlaytestBots::ToCore;
using PlaytestBots::ToUnreal;

namespace
{
constexpr double StepSeconds = 0.1;
constexpr double StartupSeconds = 60.;  // For a loaded level to give the bots a body.
constexpr double ShortestRun = 60.;     // Nothing can be told from less.
constexpr double ScanSeconds = 10.;
constexpr double SampleSeconds = 5.;
constexpr double SaveSeconds = 10.;
constexpr double SightDistance = 10000.;
constexpr int32 MostBots = 64;
constexpr int32 ArrivalSteps = 50;

struct FButtonPair { Button Bit; EPlaytestButton Name; };
constexpr FButtonPair AllButtons[] = {{ButtonJump, EPlaytestButton::Jump}, {ButtonCrouch, EPlaytestButton::Crouch}, {ButtonSprint, EPlaytestButton::Sprint},
	{ButtonFire, EPlaytestButton::Fire}, {ButtonInteract, EPlaytestButton::Interact}, {ButtonReload, EPlaytestButton::Reload}};

InterestKind ToCore(EPlaytestInterest Kind)
{
	switch (Kind)
	{
	case EPlaytestInterest::Heal: return InterestKind::Heal;
	case EPlaytestInterest::Ammo: return InterestKind::Ammo;
	case EPlaytestInterest::Upgrade: return InterestKind::Upgrade;
	case EPlaytestInterest::Revive: return InterestKind::Revive;
	default: return InterestKind::Objective;
	}
}

#if !UE_BUILD_SHIPPING
UPlaytestSubsystem* FindSubsystem(const UWorld* World)
{
	const UGameInstance* Game = World ? World->GetGameInstance() : nullptr;
	return Game ? Game->GetSubsystem<UPlaytestSubsystem>() : nullptr;
}

FAutoConsoleCommandWithWorldAndArgs StartCommand(TEXT("Playtest.Start"),
	TEXT("Starts a playtest in the running game. Playtest.Start PlaytestBots=4 PlaytestMinutes=10 PlaytestSeed=1"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		if (UPlaytestSubsystem* Playtest = FindSubsystem(World))
		{
			FPlaytestOptions Options;
			Options.Parse(*FString::Join(Args, TEXT(" ")));
			Playtest->StartRun(Options);
		}
	}));

FAutoConsoleCommandWithWorldAndArgs StopCommand(TEXT("Playtest.Stop"),
	TEXT("Ends the playtest and writes its report."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		if (UPlaytestSubsystem* Playtest = FindSubsystem(World))
		{
			Playtest->StopRun();
		}
	}));
#endif
}

bool FPlaytestOptions::Parse(const TCHAR* Text)
{
	const bool bBots = FParse::Value(Text, TEXT("PlaytestBots="), Bots);
	const bool bMinutes = FParse::Value(Text, TEXT("PlaytestMinutes="), Minutes);
	FParse::Value(Text, TEXT("PlaytestSeed="), Seed);
	FParse::Value(Text, TEXT("PlaytestWorstSkill="), WorstSkill);
	FParse::Value(Text, TEXT("PlaytestBestSkill="), BestSkill);
	FParse::Value(Text, TEXT("PlaytestBuild="), Build);
	FParse::Value(Text, TEXT("PlaytestFolder="), Folder);
	return bBots || bMinutes;
}

// ---------------------------------------------------------------- starting and ending

bool UPlaytestSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	return !UE_BUILD_SHIPPING && Super::ShouldCreateSubsystem(Outer);
}

void UPlaytestSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	Ticker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateUObject(this, &UPlaytestSubsystem::Tick));
	FPlaytestOptions FromCommandLine;
	if (!GIsEditor && FromCommandLine.Parse(FCommandLine::Get()))
	{
		FromCommandLine.bExitWhenDone = true;
		StartRun(FromCommandLine);
	}
}

void UPlaytestSubsystem::Deinitialize()
{
	FTSTicker::RemoveTicker(Ticker);
	if (Phase != EPlaytestPhase::Idle)
	{
		// The level is gone already, and with it the bots.
		Bodies.Reset();
		OwnPlayers.Reset();
		Conclude(TEXT("The game was closed"));
		Finish(TEXT("The game was closed before a bot could play."));
	}
	Super::Deinitialize();
}

bool UPlaytestSubsystem::StartRun(const FPlaytestOptions& InOptions)
{
	if (Phase != EPlaytestPhase::Idle)
	{
		UE_LOG(LogPlaytestBots, Warning, TEXT("A playtest is running already."));
		return false;
	}
	Options = InOptions;
	Options.Bots = FMath::Clamp(Options.Bots, 1, MostBots);
	Options.Minutes = FMath::IsFinite(Options.Minutes) ? FMath::Clamp(Options.Minutes, 0.f, 100000.f) : 0.f;
	if (Options.Build.IsEmpty())
	{
		Options.Build = FApp::GetBuildVersion();
	}
	Options.Folder = FPaths::ConvertRelativePathToFull(Options.Folder.IsEmpty() ? FPaths::ProjectSavedDir() / TEXT("PlaytestBots") : Options.Folder);
	UClass* AdapterClass = GetDefault<UPlaytestSettings>()->Adapter.LoadSynchronous();
	Adapter = NewObject<UPlaytestGameAdapter>(this, AdapterClass ? AdapterClass : UPlaytestGameAdapter::StaticClass());
	Results = MakeShared<PlaytestBots::FResults>();
	SecondsLeft = Options.Minutes * 60.;
	WaitedSeconds = 0.;
	Phase = EPlaytestPhase::Waiting;
	PlaytestBots::WriteResult(Options.Folder, Verdict::Running, TEXT("No bot has played yet. If the game is no longer running, it crashed or was killed while it started: see its log."), *Results);
	StartWatchdog();
	return true;
}

void UPlaytestSubsystem::StartWatchdog()
{
	const double Patience = GetDefault<UPlaytestSettings>()->HangSeconds;
	if (!Options.bExitWhenDone || GIsEditor || Patience <= 0.)
	{
		return;
	}
	TFunction<void()> OnHang = [Folder = Options.Folder, Patience]
	{
		// The game's own thread may hold any lock, so the answer comes first and what could wait for a lock later.
		PlaytestBots::FResults Known;
		const FString Message = FString::Printf(TEXT("The game did not finish a frame for %.0f s and was ended."), Patience);
		PlaytestBots::WriteResult(Folder, Verdict::Hung, Message, Known);
		PlaytestBots::ReportLatestRuns(Folder, true, Known);
		PlaytestBots::WriteResult(Folder, Verdict::Hung, Message, Known);
		FPlatformMisc::RequestExitWithStatus(true, uint8(ExitCode(Verdict::Hung)));
	};
	Watchdog = MakeShared<FPlaytestWatchdog>(Patience, MoveTemp(OnHang));
}

void UPlaytestSubsystem::StopRun()
{
	if (Phase == EPlaytestPhase::Idle)
	{
		return;
	}
	Conclude(TEXT("The playtest was stopped"));
	Finish(TEXT("The playtest was stopped before a bot could play."));
}

bool UPlaytestSubsystem::Tick(float DeltaSeconds)
{
	UWorld* World = GetGameInstance()->GetWorld();
	if (Watchdog)
	{
		Watchdog->Beat();
	}
	switch (Phase)
	{
	case EPlaytestPhase::Idle:
		break;
	case EPlaytestPhase::Waiting:
		Wait(World, DeltaSeconds);
		break;
	default:
		if (World && World == Level.Get())
		{
			Play(World, DeltaSeconds);
		}
		else if (Phase == EPlaytestPhase::Replaying)
		{
			StopRun(); // The recordings belong to the level that is gone.
		}
		else
		{
			ReleaseBodies(false);
			WaitedSeconds = 0.;
			Phase = EPlaytestPhase::Waiting;
		}
	}
	FrameEnd = FPlatformTime::Seconds();
	return true;
}

void UPlaytestSubsystem::Wait(UWorld* World, float DeltaSeconds)
{
	if (SecondsLeft <= 0.)
	{
		PlaytestBots::ReportLatestRuns(Options.Folder, false, *Results);
		Finish(FString::Printf(TEXT("There are no runs to report about in %s."), *(Options.Folder / TEXT("Runs"))));
		return;
	}
	WaitedSeconds += FMath::Min(DeltaSeconds, 0.5f); // The frame that loads a level can take minutes.
	if (!World || !World->HasBegunPlay() || !FindBodies(World))
	{
		if (WaitedSeconds >= StartupSeconds)
		{
			const FString Why = FString::Printf(TEXT("No bot got a pawn that stands on the ground within %.0f s in %s"), StartupSeconds, World ? *World->GetMapName() : TEXT("no level"));
			Conclude(Why);
			Finish(Why + TEXT(". Start in a playable level whose game mode has a default pawn and a player start."));
		}
		return;
	}
	const FString Map = UWorld::RemovePIEPrefix(World->GetMapName());
	if (Run && Map != LevelName)
	{
		// Another level is another run, for as long as time remains. A lobby that was only passed through is none.
		SecondsLeft -= Run->Time();
		if (Run->Time() < ShortestRun && Run->Findings().empty())
		{
			IFileManager::Get().Delete(*RunFile);
			Run.Reset();
		}
		Conclude();
		if (SecondsLeft < ShortestRun)
		{
			Finish(TEXT("Every level was left within a minute."));
			return;
		}
	}
	Level = World;
	Phase = EPlaytestPhase::Playing;
	if (!Run)
	{
		Begin(World, Map);
	}
}

void UPlaytestSubsystem::AddPlayers(UWorld* World)
{
	UGameInstance* Game = GetGameInstance();
	if (UGameViewportClient* Viewport = Game->GetGameViewportClient())
	{
		// Like more people joining at this machine: login, player controller, input and, on a client, prediction are the game's own.
		while (Game->GetLocalPlayers().Num() < FMath::Min(Options.Bots, Viewport->MaxSplitscreenPlayers))
		{
			FString Error;
			ULocalPlayer* Player = Game->CreateLocalPlayer(Game->GetLocalPlayers().Num(), Error, true);
			if (!Player)
			{
				UE_LOG(LogPlaytestBots, Warning, TEXT("The game takes no more local players: %s"), *Error);
				break;
			}
			OwnPlayers.Add(Player);
			UGameplayStatics::SetForceDisableSplitscreen(World, true); // Drawing the level several times would spoil the frame times.
		}
		for (ULocalPlayer* Player : Game->GetLocalPlayers())
		{
			if (Player && Bodies.Num() < Options.Bots)
			{
				Bodies.AddDefaulted_GetRef().Player = Player;
			}
		}
	}
	if (World->GetNetMode() == NM_Client)
	{
		return;
	}
	while (Bodies.Num() < Options.Bots)
	{
		FActorSpawnParameters Parameters;
		Parameters.ObjectFlags = RF_Transient;
		Parameters.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		APlaytestBotController* Bot = World->SpawnActor<APlaytestBotController>(FVector::ZeroVector, FRotator::ZeroRotator, Parameters);
		if (!Bot)
		{
			break;
		}
		Bodies.AddDefaulted_GetRef().Controller = Bot;
		Adapter->Respawn(Bot);
	}
	// A match waits for people to log in. Where there are only bots, nobody will.
	AGameMode* Mode = Cast<AGameMode>(World->GetAuthGameMode());
	if (Mode && Game->GetLocalPlayers().IsEmpty() && !Mode->HasMatchStarted() && !Mode->bDelayedStart)
	{
		Mode->StartMatch();
	}
}

bool UPlaytestSubsystem::FindBodies(UWorld* World)
{
	if (World->GetNetMode() != NM_Client && !World->GetAuthGameMode())
	{
		return false;
	}
	if (Bodies.IsEmpty())
	{
		AddPlayers(World);
	}
	bool bReady = false;
	for (FBody& Body : Bodies)
	{
		const APawn* Pawn = PawnOf(Body);
		bReady |= Pawn && PlaytestBots::IsGrounded(*Pawn);
	}
	return bReady;
}

APawn* UPlaytestSubsystem::PawnOf(FBody& Body)
{
	if (Body.Player.IsValid())
	{
		Body.Controller = Body.Player->PlayerController.Get(); // Comes some time after the player joined a server, and may be replaced.
	}
	return Body.Controller.IsValid() ? Body.Controller->GetPawn() : nullptr;
}

void UPlaytestSubsystem::Begin(UWorld* World, const FString& Map)
{
	const UPlaytestSettings& Settings = *GetDefault<UPlaytestSettings>();
	SessionConfig Config;
	bool bAllPlain = true; // Controllers of this plugin, not of the game.
	for (FBody& Body : Bodies)
	{
		bAllPlain &= !Body.Player.IsValid();
	}
	for (FBody& Body : Bodies)
	{
		if (const APawn* Pawn = PawnOf(Body))
		{
			Config.Map = PlaytestBots::MeasurePawn(*Pawn);
			break;
		}
	}
	Config.Seed = uint32(Options.Seed);
	Config.StepSeconds = StepSeconds;
	Config.FrameBudgetMs = Settings.FrameBudget;
	Config.SafeSpotSeconds = Settings.SafeSpotSeconds;
	Config.SafeSpotEnemies = Settings.SafeSpotEnemies;
	Config.EnemyStuckSeconds = Settings.EnemyStuckSeconds;
	Config.SoftLockSeconds = Settings.SoftLockSeconds;
	Run = MakeUnique<Session>(Config);
	for (int32 Index = 0; Index < Bodies.Num(); ++Index)
	{
		const double Share = Bodies.Num() > 1 ? double(Index) / (Bodies.Num() - 1) : 0.5;
		Run->AddBot(PlayerModel::FromSkill(Options.WorstSkill + (Options.BestSkill - Options.WorstSkill) * Share, Mix(Config.Seed, uint64(Index))));
	}

	const AGameModeBase* Mode = World->GetAuthGameMode();
	if (bAllPlain && Mode && Mode->PlayerControllerClass && Mode->PlayerControllerClass != APlayerController::StaticClass())
	{
		Run->AddBlindSpot("no-own-controller", "On a dedicated server the bots are plain player controllers that never logged in, so what "
			+ PlaytestBots::ToCore(Mode->PlayerControllerClass->GetName()) + " and the login do for players was not tested. Start a game client with the server's address and -PlaytestBots=4 for that.");
	}
	if (!FApp::CanEverRender())
	{
		Run->AddBlindSpot("no-graphics", "The game ran without graphics, so frame times leave out all drawing.");
	}

	bUsedPlaces = false;
	FindPlaces();
	for (const FPlace& Each : Places)
	{
		if (Each.Actor.IsValid())
		{
			Run->AddGoal(ToCore(Each.Where), PlaytestBots::ToCore(Each.Actor->GetActorNameOrLabel()));
		}
	}
	for (TActorIterator<AActor> It(World); It; ++It)
	{
		if (It->ActorHasTag(Settings.GoalTag) || It->IsA(APlayerStart::StaticClass()))
		{
			Run->AddGoal(ToCore(PlaytestBots::FloorNear(**It)), PlaytestBots::ToCore(It->GetActorNameOrLabel()));
		}
	}

	LevelName = Map;
	const FDateTime Now = FDateTime::UtcNow();
	StartedAt = Now.ToUnixTimestamp();
	RunFile = Options.Folder / TEXT("Runs") / FString::Printf(TEXT("%s-%s-%s.run"), *Now.ToString(TEXT("%Y%m%d-%H%M%S")), *Map, *FGuid::NewGuid().ToString().Left(8));
	Clock = FrameEnd = 0.;
	NextSample = NextSave = 0.;
	Logged = 0;
	bSourcesLogged = false;
	PlaytestBots::WriteResult(Options.Folder, Verdict::Running, TEXT("Playing ") + Map + TEXT(". If the game is no longer running, it crashed or was killed: start it with -PlaytestMinutes=0 for a report about that."), *Results);
	UE_LOG(LogPlaytestBots, Display, TEXT("Playing %s with %d bots, seed %d, for %.1f minutes. Steps %.0f cm, jumps %.0f cm."), *Map, Bodies.Num(), Options.Seed, SecondsLeft / 60., Config.Map.StepHeight, Config.Map.JumpHeight);
}

RunRecord UPlaytestSubsystem::MakeRecord(bool bFinished) const
{
	RunRecord Record = bFinished ? Run->Record() : Run->RecordForCrash();
	Record.Map = PlaytestBots::ToCore(LevelName);
	Record.Build = PlaytestBots::ToCore(Options.Build);
	Record.StartedAt = StartedAt;
	Record.bFinished = bFinished;
	Record.Sources = PlaytestBots::ToCore(FString::Printf(TEXT("%s; places to use: %d"), *Adapter->DescribeSources(), Places.Num()));
	Record.Process = PlaytestBots::ToCore(PlaytestBots::ProcessName());
	return Record;
}

void UPlaytestSubsystem::EndPlaying()
{
	TMap<FString, FString> Gaps;
	Adapter->DescribeGaps(Gaps);
	if (!bUsedPlaces)
	{
		Gaps.Add(TEXT("no-places"), TEXT("No actor is known as something players use, so the bots opened no doors, bought nothing and picked nothing up. Doors that stay shut hide what lies behind them. List what there is under Interests, or tag it."));
	}
	for (const TPair<FString, FString>& Each : Gaps)
	{
		Run->AddBlindSpot(PlaytestBots::ToCore(Each.Key), PlaytestBots::ToCore(Each.Value));
	}
	Run->Finish();
	LogFindings();
}

void UPlaytestSubsystem::Conclude(const FString& WhyEarly)
{
	if (!Run)
	{
		return;
	}
	if (Phase != EPlaytestPhase::Replaying)
	{
		if (!WhyEarly.IsEmpty())
		{
			Run->AddBlindSpot("ended-early", PlaytestBots::ToCore(FString::Printf(TEXT("%s after %.1f of %.1f minutes."), *WhyEarly, Run->Time() / 60., SecondsLeft / 60.)));
		}
		EndPlaying();
	}
	PlaytestBots::ReportRun(Options.Folder, RunFile, MakeRecord(true), *Results);
	Run.Reset();
}

void UPlaytestSubsystem::ReleaseBodies(bool bRemovePlayers)
{
	for (FBody& Body : Bodies)
	{
		AController* Controller = Body.Controller.Get();
		APawn* Pawn = Controller ? Controller->GetPawn() : nullptr;
		if (Pawn)
		{
			LetGo(Body, Pawn);
			if (Phase == EPlaytestPhase::Replaying)
			{
				Pawn->SetCanBeDamaged(true);
			}
		}
		const bool bPlain = Controller && Controller->IsA<APlaytestBotController>();
		if (Pawn && Pawn->HasAuthority() && (bPlain || (bRemovePlayers && OwnPlayers.Contains(Body.Player))))
		{
			Pawn->Destroy();
		}
		if (bPlain)
		{
			Controller->Destroy();
		}
	}
	Bodies.Reset();
	if (bRemovePlayers && !OwnPlayers.IsEmpty())
	{
		for (const TWeakObjectPtr<ULocalPlayer>& Player : OwnPlayers)
		{
			if (Player.IsValid())
			{
				GetGameInstance()->RemoveLocalPlayer(Player.Get());
			}
		}
		OwnPlayers.Reset();
		UGameplayStatics::SetForceDisableSplitscreen(GetGameInstance(), false);
	}
}

void UPlaytestSubsystem::Finish(const FString& Message)
{
	ReleaseBodies(true);
	Phase = EPlaytestPhase::Idle;
	Watchdog.Reset();
	const Verdict Result = Results->Get();
	const FString Outcome = PlaytestBots::ToUnreal(VerdictName(Result));
	const FString Told = Results->Reports.IsEmpty() ? Message : FString::Printf(TEXT("%d serious problems. Reports: %s"), Results->Serious, *FString::Join(Results->Reports, TEXT(", ")));
	PlaytestBots::WriteResult(Options.Folder, Result, Told, *Results);
	UE_LOG(LogPlaytestBots, Display, TEXT("Playtest done: %s. %s"), *Outcome, *Told);
	OnFinished.Broadcast(Outcome, Results->Reports, Results->Serious);
	if (Options.bExitWhenDone && !GIsEditor)
	{
		// Forced, because an ordinary exit ends with whatever code the rest of the shutdown comes to.
		GLog->Flush();
		FPlatformMisc::RequestExitWithStatus(true, uint8(ExitCode(Result)));
	}
}

// ---------------------------------------------------------------- playing

void UPlaytestSubsystem::Play(UWorld* World, float DeltaSeconds)
{
	const bool bReplaying = Phase == EPlaytestPhase::Replaying;
	if (!bReplaying && FrameEnd > 0.)
	{
		// From the end of the last frame's work here, so without it, and without waiting for a frame rate limit.
		const AController* First = Bodies.IsEmpty() ? nullptr : Bodies[0].Controller.Get();
		if (const APawn* Pawn = First ? First->GetPawn() : nullptr)
		{
			Run->AddFrame(ToCore(FeetOf(*Pawn)), (FPlatformTime::Seconds() - FrameEnd - FApp::GetIdleTime()) * 1000.);
		}
	}
	// One step per frame at most, and the frame closest to when it is due.
	Clock = FMath::Min(Clock + DeltaSeconds, 2. * StepSeconds);
	if (Clock + DeltaSeconds / 2. >= StepSeconds)
	{
		Clock -= StepSeconds;
		Step(World);
	}
	for (FBody& Body : Bodies)
	{
		APawn* Pawn = Body.bAlive ? PawnOf(Body) : nullptr;
		if (Pawn && Body.Input.Move > 0)
		{
			Adapter->Move(Pawn, FRotator(0., Body.Input.MoveYaw(), 0.).Vector());
		}
	}
	Adapter->HoldActions();

	const double Time = Run->Time();
	if (!bReplaying && Time >= NextSample)
	{
		NextSample = Time + SampleSeconds;
		Run->AddMemory(FPlatformMemory::GetStats().UsedPhysical / 1048576.);
	}
	if (Time >= NextSave)
	{
		NextSave = Time + SaveSeconds;
		PlaytestBots::WriteText(RunFile, WriteRun(MakeRecord(false)));
	}
	if (!bSourcesLogged && Time >= ScanSeconds)
	{
		bSourcesLogged = true;
		UE_LOG(LogPlaytestBots, Display, TEXT("What the bots know about this game: %s"), *Adapter->DescribeSources());
	}
	if (!bReplaying && Time >= SecondsLeft)
	{
		EndPlaying();
		// A client cannot put its player where a recording begins.
		if (Run->IsReducing() && World->GetNetMode() != NM_Client)
		{
			ReplayUntil = Time + GetDefault<UPlaytestSettings>()->ReplayMinutes * 60.;
			Phase = EPlaytestPhase::Replaying;
			Adapter->PrepareReplays();
			return;
		}
		Conclude();
		Finish(FString());
	}
	else if (bReplaying && (!Run->IsReducing() || Time >= ReplayUntil))
	{
		Conclude();
		Finish(FString());
	}
}

void UPlaytestSubsystem::Step(UWorld* World)
{
	LookAround(World);
	const FPlaytestProgress Progress = Adapter->GetProgress();
	Run->BeginStep(Progress.Progress, Progress.Stage);
	for (int32 Index = 0; Index < Bodies.Num(); ++Index)
	{
		FBody& Body = Bodies[Index];
		const Observation Seen = Observe(Body, World);
		const Command Order = Run->Step(Index, Seen);
		if (Body.bAlive)
		{
			Act(Body, Order);
		}
		else
		{
			Revive(Body);
		}
	}
	Run->EndStep();
	LogFindings();
}

void UPlaytestSubsystem::FindPlaces()
{
	NextScan = Run->Time() + ScanSeconds;
	TArray<FPlaytestInterest> Interests;
	Adapter->GatherInterests(Interests);
	Places.Reset();
	for (const FPlaytestInterest& Each : Interests)
	{
		if (IsValid(Each.Actor))
		{
			Places.Add({Each.Actor.Get(), PlaytestBots::FloorNear(*Each.Actor), Each.Kind, Each.Worth});
		}
	}
	bUsedPlaces |= !Places.IsEmpty();
}

/** Gathers what all bots see in common. */
void UPlaytestSubsystem::LookAround(UWorld* World)
{
	TArray<FPlaytestThreat> Threats;
	Adapter->GatherThreats(Threats);
	Enemies.Reset();
	for (const FPlaytestThreat& Each : Threats)
	{
		Enemies.Add({Each.Actor.Get(), Each.Reach, Each.bHunting});
	}
	if (Run->Time() >= NextScan)
	{
		FindPlaces();
	}
	Players.Reset();
	const auto AddPlayer = [this](APawn* Pawn)
	{
		if (IsValid(Pawn) && !Players.ContainsByPredicate([Pawn](const FPlayer& Each) { return Each.Pawn == Pawn; }))
		{
			Players.Add({Pawn, Adapter->DescribePlayer(Pawn)});
		}
	};
	for (FBody& Body : Bodies)
	{
		AddPlayer(PawnOf(Body));
	}
	if (const AGameStateBase* Game = World->GetGameState())
	{
		for (const APlayerState* Player : Game->PlayerArray)
		{
			AddPlayer(Player ? Player->GetPawn() : nullptr);
		}
	}
}

Observation UPlaytestSubsystem::Observe(FBody& Body, UWorld* World)
{
	Observation Seen;
	APawn* Pawn = PawnOf(Body);
	const FPlayer* Self = Players.FindByPredicate([Pawn](const FPlayer& Each) { return Each.Pawn == Pawn; });
	// A body that is gone counts as dead for one step, even if there is a new one already.
	const bool bReplaced = Body.bAlive && !Body.LastPawn.IsValid();
	Body.LastPawn = Pawn;
	Body.bAlive = Self && Self->State.bAlive && !bReplaced;
	Seen.bAlive = Body.bAlive;
	if (!Self)
	{
		return Seen;
	}

	const FVector Feet = FeetOf(*Pawn);
	Seen.Position = ToCore(Feet);
	Seen.Health = Self->State.Health;
	Seen.Ammo = Self->State.Ammo;
	Seen.bGrounded = PlaytestBots::IsGrounded(*Pawn);
	Seen.bCanMove = !Pawn->IsMoveInputIgnored() && !World->IsPaused();
	if (!Body.bAlive)
	{
		return Seen;
	}

	const double Now = Run->Time();
	const PlaytestBots::FFeeler Feeler(*Pawn);
	Seen.bFloorBelow = Seen.bGrounded || Feeler.HasFloorBelow();
	if (Body.ArrivalSteps > 0 && !Seen.bFloorBelow)
	{
		--Body.ArrivalSteps;
		Put(Pawn, Body.Arrival);
		Seen.bFloorBelow = true;
	}
	else
	{
		Body.ArrivalSteps = 0;
	}
	if (Body.ProbedTime < 0. || Now - Body.ProbedTime >= 1. || FVector::DistSquared(Feet, Body.ProbedAt) > 100.)
	{
		for (int32 Sector = 0; Sector < Sectors; ++Sector)
		{
			Body.Probes[Sector] = Feeler.Feel(Sector);
		}
		Body.ProbedAt = Feet;
		Body.ProbedTime = Now;
	}
	Seen.Probes = Body.Probes;

	SeenThreats.clear();
	for (const FEnemy& Each : Enemies)
	{
		if (Each.Actor.IsValid())
		{
			const FVector At = FeetOf(*Each.Actor.Get());
			const bool bVisible = FVector::DistSquared(At, Feet) < SightDistance * SightDistance && PlaytestBots::CanSee(*Pawn, *Each.Actor.Get());
			SeenThreats.push_back({Each.Actor->GetUniqueID(), ToCore(At), Each.Reach, Each.bHunting, bVisible});
		}
	}
	SeenInterests.clear();
	for (const FPlace& Each : Places)
	{
		if (Each.Actor.IsValid())
		{
			SeenInterests.push_back({Each.Actor->GetUniqueID(), ToCore(Each.Kind), ToCore(Each.Where), Each.Worth, !Each.Actor->IsHidden()});
		}
	}
	SeenAllies.clear();
	for (const FPlayer& Each : Players)
	{
		if (Each.Pawn != Pawn && IsValid(Each.Pawn) && (Each.State.bAlive || Each.State.bDown))
		{
			const Vec3 At = ToCore(FeetOf(*Each.Pawn));
			SeenAllies.push_back({At, Each.State.bDown});
			if (Each.State.bDown)
			{
				SeenInterests.push_back({Each.Pawn->GetUniqueID(), InterestKind::Revive, At, 1., true});
			}
		}
	}
	Seen.Threats = SeenThreats;
	Seen.Interests = SeenInterests;
	Seen.Allies = SeenAllies;
	return Seen;
}

void UPlaytestSubsystem::Put(APawn* Pawn, const FVector& Feet)
{
	Pawn->TeleportTo(Feet + FVector(0., 0., Pawn->GetSimpleCollisionHalfHeight() + 2.), Pawn->GetActorRotation(), false, true);
	if (UPawnMovementComponent* Movement = Pawn->GetMovementComponent())
	{
		Movement->StopMovementImmediately();
	}
}

void UPlaytestSubsystem::Act(FBody& Body, const Command& Order)
{
	APawn* Pawn = Body.Controller->GetPawn();
	Body.DeadFor = 0.f;
	if (Phase == EPlaytestPhase::Replaying)
	{
		Pawn->SetCanBeDamaged(false);
	}
	if (Order.bRelocate && Pawn->HasAuthority())
	{
		LetGo(Body, Pawn);
		Body.Arrival = ToUnreal(Order.RelocateTo);
		Body.ArrivalSteps = ArrivalSteps;
		Put(Pawn, Body.Arrival);
		Body.ProbedTime = -1.;
	}
	const uint8 Before = Body.Input.Buttons;
	Body.Input = Order.Input;
	Adapter->Look(Pawn, FRotator(Body.Input.PitchDegrees(), Body.Input.YawDegrees(), 0.));
	for (const FButtonPair& Each : AllButtons)
	{
		if (Body.Input.Buttons & Each.Bit)
		{
			Adapter->PressButton(Pawn, Each.Name, !(Before & Each.Bit));
		}
		else if (Before & Each.Bit)
		{
			Adapter->ReleaseButton(Pawn, Each.Name);
		}
	}
}

void UPlaytestSubsystem::LetGo(FBody& Body, APawn* Pawn)
{
	for (const FButtonPair& Each : AllButtons)
	{
		if (Body.Input.Buttons & Each.Bit)
		{
			Adapter->ReleaseButton(Pawn, Each.Name);
		}
	}
	Body.Input = {};
}

/** For a bot without a living body: gives it a new one if the game takes too long. */
void UPlaytestSubsystem::Revive(FBody& Body)
{
	AController* Controller = Body.Controller.Get();
	APawn* Pawn = Controller ? Controller->GetPawn() : nullptr;
	if (Pawn)
	{
		LetGo(Body, Pawn);
	}
	Body.Input = {};
	const FPlayer* Self = Players.FindByPredicate([Pawn](const FPlayer& Each) { return Each.Pawn == Pawn; });
	if (!Controller || !Controller->HasAuthority() || (Self && Self->State.bDown))
	{
		return;
	}
	Body.DeadFor += StepSeconds;
	if (Body.DeadFor >= (Phase == EPlaytestPhase::Replaying ? 1.f : GetDefault<UPlaytestSettings>()->RespawnSeconds))
	{
		Body.DeadFor = 0.f;
		Adapter->Respawn(Controller);
	}
}

TArray<APawn*> UPlaytestSubsystem::GetBotPawns() const
{
	TArray<APawn*> Pawns;
	for (const FBody& Body : Bodies)
	{
		if (APawn* Pawn = Body.Controller.IsValid() ? Body.Controller->GetPawn() : nullptr)
		{
			Pawns.Add(Pawn);
		}
	}
	return Pawns;
}

void UPlaytestSubsystem::LogFindings()
{
	const std::vector<Finding>& Found = Run->Findings();
	for (; Logged < int32(Found.size()); ++Logged)
	{
		const Finding& New = Found[std::size_t(Logged)];
		UE_LOG(LogPlaytestBots, Display, TEXT("%s after %.0f s at (%.0f, %.0f, %.0f): %s"), *PlaytestBots::ToUnreal(std::string(Info(New.Kind).Name)), New.Time, New.Location.X, New.Location.Y, New.Location.Z,
			*PlaytestBots::ToUnreal(New.Detail));
	}
}
