#include "CrowdBudgetSubsystem.h"

#include "Camera/PlayerCameraManager.h"
#include "CrowdBudgetComponent.h"
#include "CrowdBudgetSettings.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"

#include <cmath>

DEFINE_LOG_CATEGORY_STATIC(LogCrowdBudget, Log, All);

using namespace reuse::crowdbudget;

static Vec3 ToCore(const FVector& Value)
{
	return {Value.X, Value.Y, Value.Z};
}

static FVector FromCore(const Vec3& Value)
{
	return FVector(Value.X, Value.Y, Value.Z);
}

// ---------------------------------------------------------------- setting up

bool UCrowdBudgetSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

void UCrowdBudgetSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	BeforeActorsHandle = FWorldDelegates::OnWorldPreActorTick.AddUObject(this, &UCrowdBudgetSubsystem::BeforeActors);
	AfterActorsHandle = FWorldDelegates::OnWorldPostActorTick.AddUObject(this, &UCrowdBudgetSubsystem::AfterActors);
}

void UCrowdBudgetSubsystem::Deinitialize()
{
	FWorldDelegates::OnWorldPreActorTick.Remove(BeforeActorsHandle);
	FWorldDelegates::OnWorldPostActorTick.Remove(AfterActorsHandle);
	Super::Deinitialize();
}

void UCrowdBudgetSubsystem::Configure()
{
	bConfigured = true;
	bNewSettings = false;
	TArray<TWeakObjectPtr<UCrowdBudgetComponent>> All = Components;
	for (const TWeakObjectPtr<UCrowdBudgetComponent>& Each : All)
	{
		if (Each.IsValid())
		{
			Each->Stop();
		}
	}
	const UCrowdBudgetSettings* Settings = GetDefault<UCrowdBudgetSettings>();
	Manager = CrowdManager(Settings->ToCore(GetWorld()->IsNetMode(NM_DedicatedServer)));
	Components.Reset();
	bManageShadows = Settings->bManageShadows;
	SightTests.SetNum(FMath::Clamp(Settings->SightTestsPerFrame, 0, 256));
	const bool bEnabled[] = {Settings->Animation.bEnabled, Settings->AI.bEnabled, Settings->Movement.bEnabled,
		Settings->Network.bEnabled, Settings->Cosmetic.bEnabled};
	Enabled = 0;
	for (int32 Index = 0; Index < Manager.GetConfig().ChannelCount; ++Index)
	{
		const bool bOn = Index < StandardChannels ? bEnabled[Index] : Settings->CustomChannels[Index - StandardChannels].bEnabled;
		Enabled |= (bOn ? 1 : 0) << Index;
	}
	for (const TWeakObjectPtr<UCrowdBudgetComponent>& Each : All)
	{
		if (Each.IsValid() && Each->IsManaged())
		{
			Each->Start(*this);
		}
	}
}

bool UCrowdBudgetSubsystem::IsEnabled(ECrowdBudgetChannel Channel) const
{
	return (Enabled >> static_cast<uint8>(Channel) & 1) != 0;
}

CharacterId UCrowdBudgetSubsystem::Register(UCrowdBudgetComponent* Component)
{
	if (!bConfigured)
	{
		Configure(); // not earlier, because a listen server is not yet one when its world is created
	}
	CharacterInput Input;
	Input.Position = ToCore(Component->GetOwner()->GetActorLocation());
	Input.Channels = 0; // Describe turns them on
	const CharacterId Id = Manager.Add(Input);
	if (Manager.IsValid(Id))
	{
		Components.SetNum(FMath::Max(Components.Num(), static_cast<int32>(Id.Slot) + 1));
		Components[Id.Slot] = Component;
	}
	return Id;
}

void UCrowdBudgetSubsystem::Unregister(CharacterId Id)
{
	if (Manager.Remove(Id))
	{
		Components[Id.Slot].Reset();
	}
}

UCrowdBudgetComponent* UCrowdBudgetSubsystem::Find(CharacterId Id) const
{
	return Manager.IsValid(Id) ? Components[Id.Slot].Get() : nullptr;
}

// ---------------------------------------------------------------- the frame

void UCrowdBudgetSubsystem::BeforeActors(UWorld* World, ELevelTick TickType, float DeltaSeconds)
{
	if (World != GetWorld())
	{
		return; // the editor can play several worlds at the same time
	}
	if (bNewSettings && bConfigured)
	{
		Configure();
	}
	bInFrame = Manager.Num() > 0 && TickType == LEVELTICK_All && DeltaSeconds > 0 && !World->IsPaused();
	if (!bInFrame)
	{
		return;
	}
	FrameStart = FPlatformTime::Cycles64();
	UpdatesMs = 0;
	// By index, because events and updates may add and remove characters.
	for (int32 Slot = 0; Slot < Components.Num(); ++Slot)
	{
		if (UCrowdBudgetComponent* Each = Components[Slot].Get())
		{
			Manager.Update(Each->Id, Each->Describe());
		}
	}
	FindViewers();
	Manager.SetViewers(std::span<const Viewer>(Viewers.GetData(), Viewers.Num()));
	Manager.Tick(DeltaSeconds);
	TestSight();
	for (int32 Slot = 0; Slot < Components.Num(); ++Slot)
	{
		if (UCrowdBudgetComponent* Each = Components[Slot].Get())
		{
			Each->ApplyLevels(DeltaSeconds);
		}
	}
	for (int32 Channel = 0; Channel < Manager.GetConfig().ChannelCount; ++Channel)
	{
		RunUpdates(Channel);
	}
	if (bShowSummary && GEngine)
	{
		TArray<FString> Lines;
		GetSummary().ParseIntoArrayLines(Lines);
		for (int32 Index = 0; Index < Lines.Num(); ++Index)
		{
			constexpr int32 FirstKey = 0x43420000; // any number that others do not use
			GEngine->AddOnScreenDebugMessage(FirstKey + Index, 1, FColor::Green, Lines[Index]);
		}
	}
}

void UCrowdBudgetSubsystem::RunUpdates(int32 Channel)
{
	if (Manager.GetConfig().Channels[Channel].Kind != Work::Timed)
	{
		return;
	}
	for (const Run& Each : Manager.Runs(Channel))
	{
		UCrowdBudgetComponent* Component = Find(Each.Who);
		if (Component && Manager.MayRun(Channel, Each))
		{
			const uint64 Start = FPlatformTime::Cycles64();
			Component->RunUpdate(static_cast<ECrowdBudgetChannel>(Channel),
				static_cast<float>(Manager.Decide(Each.Who, Channel).Seconds));
			const double Ms = FPlatformTime::ToMilliseconds64(FPlatformTime::Cycles64() - Start);
			Manager.Ran(Channel, Each, Ms);
			UpdatesMs += Ms;
		}
	}
}

void UCrowdBudgetSubsystem::AfterActors(UWorld* World, ELevelTick, float)
{
	if (World == GetWorld() && bInFrame)
	{
		bInFrame = false;
		ActorsMs = FPlatformTime::ToMilliseconds64(FPlatformTime::Cycles64() - FrameStart);
		Manager.EndFrame(ActorsMs - UpdatesMs);
	}
}

void UCrowdBudgetSubsystem::FindViewers()
{
	Viewers.Reset();
	ViewerPawns.Reset();
	const UWorld* World = GetWorld();
	const auto AddBody = [this](Viewer& To, const APawn* Pawn)
	{
		ViewerPawns.Add(Pawn);
		To.HasBody = Pawn != nullptr;
		if (Pawn)
		{
			To.Body = ToCore(Pawn->GetActorLocation());
			To.Velocity = ToCore(Pawn->GetVelocity());
		}
	};
	// On a server these are all players, on a client only its own.
	for (auto It = World->GetPlayerControllerIterator(); It; ++It)
	{
		const APlayerController* Player = It->Get();
		if (!Player)
		{
			continue;
		}
		FVector Eye;
		FRotator Direction;
		Player->GetPlayerViewPoint(Eye, Direction);
		const float Fov = Player->PlayerCameraManager ? Player->PlayerCameraManager->GetFOVAngle() : 90;
		Viewer& Each = Viewers.AddDefaulted_GetRef();
		Each.Id = Player->GetUniqueID();
		Each.Local = Player->IsLocalController();
		Each.Eye = ToCore(Eye);
		Each.Forward = ToCore(Direction.Vector());
		// From the width to the diagonal of a 16:9 screen.
		Each.TanHalfFov = 1.15 * std::tan(FMath::DegreesToRadians(FMath::Clamp(Fov, 1.f, 170.f) / 2));
		AddBody(Each, Player->GetPawn());
	}
	const AGameStateBase* Game = World->IsNetMode(NM_Client) ? World->GetGameState() : nullptr;
	for (int32 Index = 0; Game && Index < Game->PlayerArray.Num(); ++Index)
	{
		const APlayerState* State = Game->PlayerArray[Index];
		const APawn* Pawn = State ? State->GetPawn() : nullptr;
		if (Pawn && !Pawn->IsLocallyControlled())
		{
			Viewer& Each = Viewers.AddDefaulted_GetRef();
			Each.Id = State->GetUniqueID();
			Each.Local = false;
			Each.HasEyes = false;
			AddBody(Each, Pawn);
		}
	}
}

void UCrowdBudgetSubsystem::TestSight()
{
	const int32 Count = Manager.PickSightTests(std::span<SightTest>(SightTests.GetData(), SightTests.Num()));
	for (int32 Index = 0; Index < Count; ++Index)
	{
		const SightTest& Test = SightTests[Index];
		const UCrowdBudgetComponent* Component = Find(Test.Who);
		const int32 View = Viewers.IndexOfByPredicate([&Test](const Viewer& Each) { return Each.Id == Test.Viewer; });
		if (Component && View != INDEX_NONE)
		{
			const AActor* Target = Component->GetOwner();
			FCollisionQueryParams Params(TEXT("CrowdBudgetSight"), false, Target);
			if (const APawn* Own = ViewerPawns[View].Get())
			{
				Params.AddIgnoredActor(Own);
			}
			const FVector Chest = Target->GetActorLocation() + FVector(0, 0, 40); // seen over a low wall
			const bool bBlocked = GetWorld()->LineTraceTestByChannel(FromCore(Viewers[View].Eye), Chest, ECC_Visibility, Params);
			Manager.SetOccluded(Test, bBlocked);
		}
	}
}

// ---------------------------------------------------------------- reports

FCrowdBudgetChannelReport UCrowdBudgetSubsystem::GetChannelReport(ECrowdBudgetChannel Channel) const
{
	FCrowdBudgetChannelReport Out;
	const int32 Index = static_cast<int32>(Channel);
	if (Index < Manager.GetConfig().ChannelCount)
	{
		const ChannelReport From = Manager.Report(Index);
		Out.Characters.Append(From.Characters.data(), Manager.GetConfig().Channels[Index].LevelCount);
		Out.AllowedMs = static_cast<float>(From.AllowedMs);
		Out.PlannedMs = static_cast<float>(From.PlannedMs);
		Out.MeasuredMs = static_cast<float>(From.MeasuredMs);
		Out.CostRatio = From.CostRatio;
		Out.LongestWait = static_cast<float>(From.LongestWait);
		Out.bOvercommitted = From.Overcommitted;
	}
	return Out;
}

FString UCrowdBudgetSubsystem::GetSummary() const
{
	FString Out = FString::Printf(TEXT("CrowdBudget: %d characters, %d viewers, all actors %.1f ms of %.1f, budgets at %.0f %%"),
		Manager.Num(), Viewers.Num(), ActorsMs, Manager.GetConfig().TargetMs, 100 * Manager.BudgetShare());
	const UEnum* Names = StaticEnum<ECrowdBudgetChannel>();
	for (int32 Index = 0; Index < Manager.GetConfig().ChannelCount; ++Index)
	{
		const FCrowdBudgetChannelReport Report = GetChannelReport(static_cast<ECrowdBudgetChannel>(Index));
		FString Counts;
		int32 Total = 0;
		for (const int32 Count : Report.Characters)
		{
			Counts += FString::Printf(TEXT(" %d"), Count);
			Total += Count;
		}
		if (Total > 0)
		{
			const Work Kind = Manager.GetConfig().Channels[Index].Kind;
			Out += FString::Printf(TEXT("\n%s: at each level%s | budget %.2f ms, planned %.2f"),
				*Names->GetNameStringByValue(Index), *Counts, Report.AllowedMs, Report.PlannedMs);
			if (Kind == Work::Timed)
			{
				Out += FString::Printf(TEXT(", measured %.2f"), Report.MeasuredMs);
			}
			if (Kind == Work::Timed || Kind == Work::Shared)
			{
				Out += FString::Printf(TEXT(", real cost %.2f times the setting | longest wait %.2f s"), Report.CostRatio, Report.LongestWait);
			}
			Out += Report.bOvercommitted ? TEXT(" | BUDGET TOO SMALL") : TEXT("");
		}
	}
	return Out;
}

static void PrintSummary(const TArray<FString>& Arguments, UWorld* World)
{
	if (UCrowdBudgetSubsystem* Budget = World ? World->GetSubsystem<UCrowdBudgetSubsystem>() : nullptr)
	{
		UE_LOG(LogCrowdBudget, Display, TEXT("%s"), *Budget->GetSummary());
		if (Arguments.Num() > 0 && Arguments[0] == TEXT("live"))
		{
			Budget->ShowSummary(!Budget->IsSummaryShown());
		}
	}
}

static FAutoConsoleCommandWithWorldAndArgs SummaryCommand(TEXT("CrowdBudget.Summary"),
	TEXT("Logs how the budgets are used. With the argument live it also turns the display on the screen on or off."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&PrintSummary));
