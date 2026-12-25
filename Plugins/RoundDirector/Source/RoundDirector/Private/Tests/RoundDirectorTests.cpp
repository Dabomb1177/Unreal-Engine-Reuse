#include "RoundDirectorComponent.h"

#include "AIController.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/PlayerState.h"
#include "Misc/AutomationTest.h"
#include "RoundDirectorSubsystem.h"
#include "RoundDirectorTuning.h"
#include "RoundSpawnPoint.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
/** An empty game world with a game state, one player and spawn points behind that player. The test ticks the director itself. */
struct FRoundDirectorTestGame
{
	FRoundDirectorTestGame()
	{
		World = UWorld::CreateWorld(EWorldType::Game, false);
		GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
		World->InitializeActorsForPlay(FURL());
		World->BeginPlay();

		GameState = World->SpawnActor<AGameStateBase>();
		Player = World->SpawnActor<ACharacter>(FVector(0., 0., 100.), FRotator::ZeroRotator);
		State = World->SpawnActor<APlayerState>();
		GameState->PlayerArray.AddUnique(State);
		AAIController* Controller = World->SpawnActor<AAIController>();
		Controller->PlayerState = State;
		Controller->Possess(Player);
		for (int32 i = 0; i < 6; ++i)
		{
			Points.Add(World->SpawnActor<ARoundSpawnPoint>(FVector(-2000., 500. * i, 0.), FRotator::ZeroRotator));
		}

		Tuning = NewObject<URoundDirectorTuning>();
		Tuning->Flow.WarmupSeconds = 0.5f;
		Tuning->Flow.IntermissionSeconds = 1.f;
		Tuning->Pacing.bEnabled = false;
		Director = NewObject<URoundDirectorComponent>(GameState);
		Director->Tuning = Tuning;
		Director->Seed = 7;
		Director->EnemyClass = ACharacter::StaticClass();
		Director->RegisterComponent();
	}

	~FRoundDirectorTestGame()
	{
		GEngine->DestroyWorldContext(World);
		World->DestroyWorld(false);
	}

	void Run(float Seconds)
	{
		for (float Passed = 0.f; Passed < Seconds; Passed += 0.1f)
		{
			Director->TickComponent(0.1f, LEVELTICK_All, nullptr);
		}
	}

	UWorld* World = nullptr;
	AGameStateBase* GameState = nullptr;
	APlayerState* State = nullptr;
	ACharacter* Player = nullptr;
	TArray<ARoundSpawnPoint*> Points;
	URoundDirectorTuning* Tuning = nullptr;
	URoundDirectorComponent* Director = nullptr;
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FRoundDirectorDefaultsTest, "Reuse.RoundDirector.DefaultsMatchTheCore",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FRoundDirectorDefaultsTest::RunTest(const FString& Parameters)
{
	namespace Core = reuse::rounddirector;
	TArray<FString> Problems;
	Core::Tuning Asset = GetDefault<URoundDirectorTuning>()->ToCore(Problems);
	const Core::Tuning Default;
	TestEqual(TEXT("problems while converting"), Problems.Num(), 0);
	TestEqual(TEXT("repairs needed"), int32(Core::Sanitize(Asset).size()), 0);
	for (const int32 Round : {1, 5, 20, 100, 200})
	{
		TestEqual(TEXT("budget"), Core::BudgetFor(Asset, Round, 4, -1), Core::BudgetFor(Default, Round, 4, -1));
		TestEqual(TEXT("limit"), Core::ConcurrentFor(Asset, Round, 4), Core::ConcurrentFor(Default, Round, 4));
		TestEqual(TEXT("health"), Core::HealthFor(Asset, Round, 4, -1, 0) / Core::HealthFor(Default, Round, 4, -1, 0), 1., 0.001);
		TestEqual(TEXT("interval"), Core::SpawnIntervalFor(Asset, Round, 4), Core::SpawnIntervalFor(Default, Round, 4), 0.001);
		TestEqual(TEXT("speed"), Core::SpeedFor(Asset, Round, 0.4), Core::SpeedFor(Default, Round, 0.4), 0.001);
	}
	TestEqual(TEXT("ideal distance"), Asset.Spawning.IdealMax, Default.Spawning.IdealMax, 0.001);
	TestEqual(TEXT("relief"), Asset.Pacing.MaxReliefSeconds, Default.Pacing.MaxReliefSeconds, 0.001);
	TestEqual(TEXT("stuck time"), Asset.Watch.StuckSeconds, Default.Watch.StuckSeconds, 0.001);
	TestEqual(TEXT("free share"), Asset.Watch.FreeShare, Default.Watch.FreeShare, 0.001);
	TestEqual(TEXT("searches"), Asset.Spawning.PathQueriesPerTick, Default.Spawning.PathQueriesPerTick);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FRoundDirectorPlaysTest, "Reuse.RoundDirector.PlaysARound",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FRoundDirectorPlaysTest::RunTest(const FString& Parameters)
{
	FRoundDirectorTestGame Game;
	TestTrue(TEXT("the component replicates"), Game.Director->GetIsReplicated());
	TestTrue(TEXT("the world finds its director"), URoundDirectorComponent::Get(Game.World) == Game.Director);
	TestTrue(TEXT("the match starts"), Game.Director->StartMatch());
	TestTrue(TEXT("warmup"), Game.Director->GetInfo().Phase == ERoundDirectorPhase::Warmup);

	Game.Run(10.f);
	TestTrue(TEXT("round 1 runs"), Game.Director->GetInfo().Phase == ERoundDirectorPhase::Active);
	TestEqual(TEXT("round"), Game.Director->GetInfo().Round, 1);
	const TArray<AActor*> First = Game.Director->GetLivingEnemies();
	if (!TestTrue(TEXT("enemies came"), First.Num() >= 3))
	{
		AddInfo(Game.Director->GetReport());
		return false;
	}
	const ACharacter* Character = Cast<ACharacter>(First[0]);
	TestTrue(TEXT("at a spawn point"), Character->GetActorLocation().X < -1500.);
	TestTrue(TEXT("with a controller"), Character->GetController() != nullptr);
	TestEqual(TEXT("at walking speed"), Character->GetCharacterMovement()->MaxWalkSpeed, 120.f);

	// A reported kill counts, and so does an enemy that a player hurt and the game then destroyed.
	// An enemy that was only destroyed is owed again.
	const int32 Remaining = Game.Director->GetInfo().EnemiesRemaining;
	TestTrue(TEXT("a kill is accepted"), Game.Director->ReportEnemyKilled(First[0], Game.Player->GetController()));
	TestFalse(TEXT("only once"), Game.Director->ReportEnemyKilled(First[0], Game.Player->GetController()));
	First[1]->OnTakeAnyDamage.Broadcast(First[1], 10.f, nullptr, Game.Player->GetController(), Game.Player);
	First[1]->Destroy();
	First[2]->Destroy();
	Game.Run(0.1f);
	TestEqual(TEXT("two fewer remain"), Game.Director->GetInfo().EnemiesRemaining, Remaining - 2);
	TestEqual(TEXT("two kills"), Game.Director->GetInfo().EnemiesKilled, 2);

	for (int32 i = 0; i < 600 && Game.Director->GetInfo().Phase == ERoundDirectorPhase::Active; ++i)
	{
		for (AActor* Enemy : Game.Director->GetLivingEnemies())
		{
			Game.Director->ReportEnemyKilled(Enemy, nullptr);
			Enemy->Destroy();
		}
		Game.Run(0.1f);
	}
	TestTrue(TEXT("the round ends"), Game.Director->GetInfo().Phase == ERoundDirectorPhase::Intermission);
	TestEqual(TEXT("nothing remains"), Game.Director->GetInfo().EnemiesRemaining, 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FRoundDirectorClientTest, "Reuse.RoundDirector.ClientsCannotDrive",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FRoundDirectorClientTest::RunTest(const FString& Parameters)
{
	FRoundDirectorTestGame Game;
	Game.GameState->SetRole(ROLE_SimulatedProxy);
	TArray<uint8> Bytes;
	TestFalse(TEXT("start"), Game.Director->StartMatch());
	TestFalse(TEXT("skip"), Game.Director->SkipToRound(5));
	TestFalse(TEXT("open a zone"), Game.Director->SetZoneOpen(TEXT("Roof"), true));
	TestFalse(TEXT("change a player"), Game.Director->SetPlayerCondition(Game.State, ERoundDirectorPlayerCondition::Down));
	TestFalse(TEXT("save"), Game.Director->SaveMatch(Bytes));
	Game.Run(5.f);
	TestTrue(TEXT("nothing runs"), Game.Director->GetInfo().Phase == ERoundDirectorPhase::Idle);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FRoundDirectorZoneTest, "Reuse.RoundDirector.DoorsOpenSpawnPoints",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FRoundDirectorZoneTest::RunTest(const FString& Parameters)
{
	FRoundDirectorTestGame Game;
	Game.Tuning->ClosedZones.Add(TEXT("Roof"));
	for (ARoundSpawnPoint* Point : Game.Points)
	{
		Point->SpawnPoint->Zone = TEXT("roof");
		Point->SpawnPoint->RefreshPoint();
	}
	Game.Director->StartMatch();
	Game.Run(6.f);
	TestTrue(TEXT("the round runs"), Game.Director->GetInfo().Phase == ERoundDirectorPhase::Active);
	TestEqual(TEXT("nothing comes from a closed zone"), Game.Director->GetLivingEnemies().Num(), 0);
	TestTrue(TEXT("the door opens"), Game.Director->SetZoneOpen(TEXT("Roof"), true));
	Game.Run(6.f);
	TestTrue(TEXT("now enemies come"), Game.Director->GetLivingEnemies().Num() > 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FRoundDirectorPlayerTest, "Reuse.RoundDirector.LosingEveryPlayerEndsTheMatch",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FRoundDirectorPlayerTest::RunTest(const FString& Parameters)
{
	FRoundDirectorTestGame Game;
	Game.Director->StartMatch();
	Game.Run(3.f);
	TestTrue(TEXT("down is accepted"), Game.Director->SetPlayerCondition(Game.State, ERoundDirectorPlayerCondition::Down));
	Game.Run(2.f);
	TestTrue(TEXT("still running"), Game.Director->GetInfo().Phase == ERoundDirectorPhase::Active);
	Game.Run(2.f);
	TestTrue(TEXT("game over"), Game.Director->GetInfo().Phase == ERoundDirectorPhase::GameOver);
	TestTrue(TEXT("defeated"), Game.Director->GetInfo().Result == ERoundDirectorResult::Defeated);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FRoundDirectorRestartTest, "Reuse.RoundDirector.NewPlayersBeginANewMatch",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FRoundDirectorRestartTest::RunTest(const FString& Parameters)
{
	FRoundDirectorTestGame Game;
	Game.Director->StartMatch();
	Game.Run(3.f);
	Game.Director->SetPlayerCondition(Game.State, ERoundDirectorPlayerCondition::Dead);
	Game.Run(10.f);
	TestTrue(TEXT("the match is lost and stays so while its player is there"), Game.Director->GetInfo().Phase == ERoundDirectorPhase::GameOver);
	Game.GameState->PlayerArray.Remove(Game.State);
	Game.Run(1.f);
	TestTrue(TEXT("an empty server waits"), Game.Director->GetInfo().Phase == ERoundDirectorPhase::GameOver);
	Game.GameState->PlayerArray.Add(Game.State);
	Game.Run(0.2f);
	TestTrue(TEXT("the next player gets a new match"), Game.Director->GetInfo().Phase == ERoundDirectorPhase::Warmup);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FRoundDirectorAbuseTest, "Reuse.RoundDirector.HidingAndSelfHarmEarnNothing",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FRoundDirectorAbuseTest::RunTest(const FString& Parameters)
{
	FRoundDirectorTestGame Game;
	Game.Tuning->Watch.StarveSeconds = 2.f;
	for (ARoundSpawnPoint* Point : Game.Points)
	{
		Point->SpawnPoint->SetPointEnabled(false);
	}
	Game.Director->bUseNavMeshWithoutSpawnPoints = false;
	Game.Director->StartMatch();
	bool bPlayAgain = false;
	for (int32 i = 0; i < 300; ++i)
	{
		Game.Run(0.1f);
		bPlayAgain |= Game.Director->GetInfo().bPlayAgain;
	}
	TestTrue(TEXT("a round without enemies does not count"), bPlayAgain);
	TestEqual(TEXT("and comes again"), Game.Director->GetInfo().Round, 1);

	Game.Player->OnTakeAnyDamage.Broadcast(Game.Player, 90.f, nullptr, Game.Player->GetController(), Game.Player);
	TestEqual(TEXT("hurting oneself is not stress"), Game.Director->GetPlayerIntensity(Game.State), 0.f);
	Game.Player->OnTakeAnyDamage.Broadcast(Game.Player, 90.f, nullptr, nullptr, nullptr);
	TestTrue(TEXT("being hurt is"), Game.Director->GetPlayerIntensity(Game.State) > 0.5f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FRoundDirectorSaveTest, "Reuse.RoundDirector.SavesAndLoads",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FRoundDirectorSaveTest::RunTest(const FString& Parameters)
{
	FRoundDirectorTestGame Game;
	Game.Director->StartMatch();
	Game.Run(1.f);
	Game.Director->SkipToRound(7);
	Game.Run(6.f);
	const FRoundDirectorInfo Before = Game.Director->GetInfo();
	TArray<uint8> Bytes;
	TestTrue(TEXT("saved"), Game.Director->SaveMatch(Bytes));

	Game.Director->StartMatch();
	Game.Run(2.f);
	TestEqual(TEXT("another match"), Game.Director->GetInfo().Round, 1);
	TestTrue(TEXT("loaded"), Game.Director->LoadMatch(Bytes));
	TestEqual(TEXT("round"), Game.Director->GetInfo().Round, 7);
	TestEqual(TEXT("remaining"), Game.Director->GetInfo().EnemiesRemaining, Before.EnemiesRemaining);
	TestEqual(TEXT("no enemy of the other match is left"), Game.Director->GetLivingEnemies().Num(), 0);
	Game.Run(6.f);
	TestTrue(TEXT("enemies come again"), Game.Director->GetLivingEnemies().Num() > 0);

	Bytes[Bytes.Num() / 2] ^= 1;
	TestFalse(TEXT("damaged bytes are refused"), Game.Director->LoadMatch(Bytes));
	TestEqual(TEXT("and change nothing"), Game.Director->GetInfo().Round, 7);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
