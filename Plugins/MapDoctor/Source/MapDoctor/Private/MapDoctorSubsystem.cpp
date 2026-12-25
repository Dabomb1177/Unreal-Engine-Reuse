#include "MapDoctorSubsystem.h"

#include "DrawDebugHelpers.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Character.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Kismet/GameplayStatics.h"
#include "MapDoctorConvert.h"
#include "MapDoctorFiles.h"
#include "MapDoctorInput.h"
#include "MapDoctorProbe.h"
#include "MapDoctorSettings.h"
#include "MapDoctorTour.h"
#include "Misc/DateTime.h"
#include "Misc/Paths.h"

DEFINE_LOG_CATEGORY(LogMapDoctor);

namespace
{
/** Long enough for doors to open and navigation to notice. */
constexpr float SettlingSeconds = 1.f;
constexpr double LongestSettlingSeconds = 300;

const FAutoConsoleCommandWithWorldAndArgs RunCommand(TEXT("MapDoctor.Run"),
	TEXT("Examines the map that is being played and writes a report to Saved/MapDoctor."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* World) {
		if (UMapDoctorSubsystem* Doctor = World ? World->GetSubsystem<UMapDoctorSubsystem>() : nullptr)
		{
			Doctor->StartRun();
		}
	}));

const FAutoConsoleCommandWithWorldAndArgs DrawCommand(TEXT("MapDoctor.Draw"),
	TEXT("Draws the findings of the last report of this map. Optional: for how many seconds (60)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World) {
		if (const UMapDoctorSubsystem* Doctor = World ? World->GetSubsystem<UMapDoctorSubsystem>() : nullptr)
		{
			Doctor->DrawFindings(Args.Num() > 0 ? FCString::Atof(*Args[0]) : 60.f);
		}
	}));

/** The class whose defaults describe the character. */
UClass* ChooseCharacter()
{
	UClass* Chosen = GetDefault<UMapDoctorSettings>()->CharacterClass.LoadSynchronous();
	return Chosen ? Chosen : ACharacter::StaticClass();
}
}

void UMapDoctorSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	const UGameInstance* Game = InWorld.GetGameInstance();
	if (UMapDoctorTour* Tour = Game ? Game->GetSubsystem<UMapDoctorTour>() : nullptr)
	{
		Tour->MapStarted(*this);
	}
}

void UMapDoctorSubsystem::Deinitialize()
{
	Phase = EPhase::Idle;
	Super::Deinitialize();
}

TStatId UMapDoctorSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UMapDoctorSubsystem, STATGROUP_Tickables);
}

bool UMapDoctorSubsystem::StartRun()
{
	UWorld* World = GetWorld();
	if (IsRunning() || !World || !World->IsGameWorld() || World->IsNetMode(NM_Client))
	{
		UE_LOG(LogMapDoctor, Warning, TEXT("Not started: a run needs a map that is being played, on the server, and no other run."));
		return false;
	}
	CharacterClass = ChooseCharacter();
	Phase = EPhase::Opening;
	return true;
}

/** Not in StartRun, since doors that begin play after it could close again. */
void UMapDoctorSubsystem::OpenDoors()
{
	const UMapDoctorSettings& Settings = *GetDefault<UMapDoctorSettings>();
	TArray<UClass*> OpenClasses;
	for (const TSoftClassPtr<AActor>& Class : Settings.OpenClasses)
	{
		OpenClasses.Add(Class.LoadSynchronous());
	}
	Opened.Reset();
	for (TActorIterator<AActor> It(GetWorld()); It; ++It)
	{
		AActor* Actor = *It;
		const bool bOpens = (!Settings.OpenTag.IsNone() && Actor->ActorHasTag(Settings.OpenTag))
			|| OpenClasses.ContainsByPredicate([Actor](const UClass* Class) { return Class && Actor->IsA(Class); });
		if (bOpens && Actor->GetActorEnableCollision())
		{
			Actor->SetActorEnableCollision(false);
			Opened.Add(Actor);
		}
	}
	SettledFor = 0.f;
	StartedAt = FPlatformTime::Seconds();
}

void UMapDoctorSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	UWorld& World = GetWorldRef();
	if (UGameplayStatics::IsGamePaused(&World))
	{
		// A menu that pauses the game would make an unattended run wait forever.
		UGameplayStatics::SetGamePaused(&World, false);
	}
	if (Phase == EPhase::Opening)
	{
		OpenDoors();
		Phase = EPhase::Settling;
	}
	else if (Phase == EPhase::Settling && HasSettled(DeltaTime))
	{
		ExamineMap();
		Phase = EPhase::Walking;
	}
	else if (Phase == EPhase::Walking && Walkers.Update(World))
	{
		Finish();
	}
}

bool UMapDoctorSubsystem::HasSettled(float DeltaTime)
{
	const bool bBusy = IsAsyncLoading() || MapDoctor::IsNavmeshChanging(GetWorldRef());
	SettledFor = bBusy ? 0.f : SettledFor + DeltaTime;
	return SettledFor >= SettlingSeconds || FPlatformTime::Seconds() - StartedAt > LongestSettlingSeconds;
}

void UMapDoctorSubsystem::ExamineMap()
{
	UWorld& World = GetWorldRef();
	const UMapDoctorSettings& Settings = *GetDefault<UMapDoctorSettings>();
	const ACharacter& Character = *CharacterClass.GetDefaultObject();
	UE_LOG(LogMapDoctor, Display, TEXT("Examining %s. This takes some seconds."), *MapDoctor::MapNameOf(World));

	std::vector<std::string> Notes;
	if (IsAsyncLoading() || MapDoctor::IsNavmeshChanging(World))
	{
		Notes.push_back("Loading or building navigation did not finish within 5 minutes, so the result may be wrong.");
	}
	const bool bWhole = MapDoctor::IsWhole(World, Notes);
	FMapDoctorProbe Probe(World, *Character.GetCapsuleComponent());
	reuse::mapdoctor::MapInput Input = MapDoctor::ReadMap(World, Character, Settings, Probe, Notes);
	for (const TWeakObjectPtr<AActor>& Weak : Opened)
	{
		if (const AActor* Actor = Weak.Get())
		{
			// Also what does not collide now, since the collision is off.
			const FBox Box = Actor->GetComponentsBoundingBox(true);
			if (Box.IsValid)
			{
				Input.Opened.push_back({MapDoctor::ToCore(Actor->GetActorNameOrLabel()), MapDoctor::ToCore(Box.Min), MapDoctor::ToCore(Box.Max)});
			}
		}
	}
	reuse::mapdoctor::Settings Options;
	Options.CellSize = Settings.CellSize;
	Options.HordeSize = Settings.HordeSize;
	Options.MaxHordeSeconds = Settings.MaxHordeSeconds;
	Options.ViewDistance = Settings.ViewDistance;
	Options.MaxRoutes = Settings.Walkers;
	Survey = reuse::mapdoctor::Examine(Probe, Input, Options);
	Survey.bPartial = !bWhole;
	if (Walkers.Start(World, *CharacterClass.Get(), Survey, Input.Nav) == 0 && !Survey.Routes.empty())
	{
		Notes.push_back("No walker could be created, so nothing was confirmed by walking. Is the Character Class abstract, or does it destroy itself when it begins play?");
	}
	Survey.Notes.insert(Survey.Notes.begin(), Notes.begin(), Notes.end());
}

void UMapDoctorSubsystem::Finish()
{
	const UMapDoctorSettings& Settings = *GetDefault<UMapDoctorSettings>();
	const FString Map = MapDoctor::MapNameOf(GetWorldRef());
	const FString File = MapDoctor::ReportFolder() / MapDoctor::FileNameOf(Map);

	reuse::mapdoctor::ReportInfo Info;
	Info.Map = MapDoctor::ToCore(Map);
	Info.Date = MapDoctor::ToCore(FDateTime::UtcNow().ToIso8601());
	Info.CharacterName = MapDoctor::ToCore(CharacterClass->GetPathName());
	Info.Walkers = Walkers.GetResults();
	Info.Rule.FailAt = static_cast<reuse::mapdoctor::Severity>(Settings.FailAt);
	if (Survey.bComplete)
	{
		reuse::mapdoctor::AddWalkers(Survey, Info.Walkers);
	}
	if (Survey.bComplete && !Survey.bPartial)
	{
		FMapDoctorReport Before;
		const FString Baseline = FPaths::ProjectDir() / Settings.BaselineFolder / MapDoctor::FileNameOf(Map);
		Info.Rule.bHasBaseline = !Settings.BaselineFolder.IsEmpty() && MapDoctor::LoadReport(Baseline, Before);
		if (Info.Rule.bHasBaseline || MapDoctor::LoadReport(File, Before))
		{
			Info.Fixed = reuse::mapdoctor::Compare(Survey, MapDoctor::KnownFindings(Before));
		}
	}

	for (const TWeakObjectPtr<AActor>& Actor : Opened)
	{
		if (Actor.IsValid())
		{
			Actor->SetActorEnableCollision(true);
		}
	}
	Opened.Reset();
	const bool bSaved = MapDoctor::SaveReport(File, Survey, Info);
	Survey = {};
	Phase = EPhase::Idle;

	FMapDoctorReport Report;
	if (!bSaved || !MapDoctor::LoadReport(File, Report))
	{
		UE_LOG(LogMapDoctor, Error, TEXT("Could not write %s."), *File);
	}
	for (const FString& Note : Report.Notes)
	{
		UE_LOG(LogMapDoctor, Display, TEXT("Note: %s"), *Note);
	}
	for (const FMapDoctorFinding& One : Report.Findings)
	{
		UE_LOG(LogMapDoctor, Display, TEXT("%s: %s"), *One.Id, *One.Fix);
	}
	UE_LOG(LogMapDoctor, Display, TEXT("%s %s with %d findings: %s"), *Map, Report.bPassed ? TEXT("passed") : TEXT("failed"), Report.Findings.Num(), *File);
	OnFinished.Broadcast(Report);
}

bool UMapDoctorSubsystem::GetReport(FMapDoctorReport& Report) const
{
	const UWorld* World = GetWorld();
	return World && MapDoctor::LoadReport(MapDoctor::ReportFolder() / MapDoctor::FileNameOf(MapDoctor::MapNameOf(*World)), Report);
}

bool UMapDoctorSubsystem::DrawFindings(float Seconds) const
{
	FMapDoctorReport Report;
	if (!GetReport(Report))
	{
		UE_LOG(LogMapDoctor, Warning, TEXT("There is no report of this map yet. Play it and use MapDoctor.Run."));
		return false;
	}
#if ENABLE_DRAW_DEBUG
	const UWorld* World = GetWorld();
	for (const FMapDoctorFinding& One : Report.Findings)
	{
		if (One.bWholeMap)
		{
			continue;
		}
		const FColor Color = One.Severity == EMapDoctorSeverity::Critical ? FColor::Red : One.Severity == EMapDoctorSeverity::Major ? FColor::Orange : FColor::Yellow;
		const FVector Top = One.Position + FVector(0, 0, 400);
		DrawDebugBox(World, (One.BoundsMin + One.BoundsMax) / 2, (One.BoundsMax - One.BoundsMin) / 2 + FVector(25), Color, false, Seconds, 0, 3.f);
		DrawDebugLine(World, One.Position, Top, Color, false, Seconds, 0, 5.f);
		DrawDebugString(World, Top, One.Id + TEXT("\n") + One.Fix, nullptr, Color, Seconds, true);
	}
#endif
	return true;
}
