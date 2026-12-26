#include "AIController.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Character.h"
#include "GameFramework/DamageType.h"
#include "GameFramework/Pawn.h"
#include "Misc/AutomationTest.h"
#include "TacticalAIComponent.h"
#include "TacticalAISettings.h"
#include "TacticalAISubsystem.h"
#include "TacticalAITestListener.h"
#include "TacticalArchetype.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
/** An empty game world without a navmesh that lasts for one test. */
struct FScopedTestWorld
{
	FScopedTestWorld()
	{
		World = UWorld::CreateWorld(EWorldType::Game, false);
		GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
		World->InitializeActorsForPlay(FURL());
		World->BeginPlay();
	}

	~FScopedTestWorld()
	{
		GEngine->DestroyWorldContext(World);
		World->DestroyWorld(false);
	}

	ACharacter* Spawn(double X)
	{
		FActorSpawnParameters Always;
		Always.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		return World->SpawnActor<ACharacter>(ACharacter::StaticClass(), FVector(X, 0., 0.), FRotator::ZeroRotator, Always);
	}

	UTacticalAIComponent* Agent(double X, ENetRole Role = ROLE_Authority)
	{
		ACharacter* Character = Spawn(X);
		Character->SetRole(Role);
		UTacticalAIComponent* Component = NewObject<UTacticalAIComponent>(Character);
		Component->RegisterComponent();
		Character->DispatchBeginPlay(); // without a game mode nobody else does
		return Component;
	}

	void Run(float Seconds)
	{
		for (float Passed = 0.f; Passed < Seconds; Passed += 0.05f)
		{
			World->Tick(LEVELTICK_All, 0.05f);
		}
	}

	UWorld* World = nullptr;
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTacticalAIPresetsWorkTest, "Reuse.TacticalAI.PresetsHaveNoProblems",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FTacticalAIPresetsWorkTest::RunTest(const FString& Parameters)
{
	for (const UTacticalArchetype* Each : {GetDefault<UTacticalArchetype>(), static_cast<const UTacticalArchetype*>(GetDefault<UTacticalBrute>()),
		static_cast<const UTacticalArchetype*>(GetDefault<UTacticalStalker>())})
	{
		TMap<FName, int32> Facts;
		TArray<FString> Problems;
		Each->ToCore(Facts, Problems);
		TestEqual(*FString::Printf(TEXT("problems of %s"), *Each->GetName()), Problems.Num(), 0);
		TestEqual(TEXT("facts of the game"), Facts.Num(), 0);
	}
	TestTrue(TEXT("a soldier has a gun"), GetDefault<UTacticalArchetype>()->bHasGun);
	TestFalse(TEXT("a brute has none"), GetDefault<UTacticalBrute>()->bHasGun);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTacticalAIAssetNamesTest, "Reuse.TacticalAI.AssetsAreReadByName",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FTacticalAIAssetNamesTest::RunTest(const FString& Parameters)
{
	UTacticalArchetype* Asset = NewObject<UTacticalArchetype>(GetTransientPackage(), TEXT("Shielded"));
	FTacticalAction Raise;
	Raise.Name = TEXT("RaiseShield");
	Raise.Needs = {TEXT("TargetKnown"), TEXT("!ShieldBroken")};
	Raise.Gives = {TEXT("ShieldUp")};
	FTacticalTerm& Term = Raise.CostTerms.AddDefaulted_GetRef();
	Term.Input = TEXT("Danger");
	Term.Weight = 1.f;
	Asset->Actions.Add(Raise);
	FTacticalGoal Protect;
	Protect.Name = TEXT("Protect");
	Protect.Wants = {TEXT("ShieldUp")};
	Asset->Goals.Add(Protect);

	TMap<FName, int32> Facts;
	TArray<FString> Problems;
	Asset->ToCore(Facts, Problems);
	TestEqual(TEXT("problems"), Problems.Num(), 0);
	TestTrue(TEXT("knows both facts of the game"), Facts.Contains(TEXT("ShieldBroken")) && Facts.Contains(TEXT("ShieldUp")) && Facts.Num() == 2);

	Asset->Without.Add(TEXT("Relode"));
	Asset->Actions[0].CostTerms[0].Input = TEXT("Dangr");
	Asset->Goals[0].Wants = {TEXT("NothingGivesThis")};
	Asset->ToCore(Facts, Problems);
	TestEqual(TEXT("each mistake is reported"), Problems.Num(), 3);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTacticalAISeesAndShootsTest, "Reuse.TacticalAI.SeesATargetAndAsksToFire",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FTacticalAISeesAndShootsTest::RunTest(const FString& Parameters)
{
	FScopedTestWorld Test;
	UTacticalAIComponent* Agent = Test.Agent(0.);
	UTacticalAISubsystem* Subsystem = UTacticalAISubsystem::Get(Test.World);
	UTacticalAITestListener* Listener = NewObject<UTacticalAITestListener>();
	Agent->OnOrder.AddDynamic(Listener, &UTacticalAITestListener::HandleOrder);
	Agent->OnStateChanged.AddDynamic(Listener, &UTacticalAITestListener::HandleState);
	Agent->OnCallout.AddDynamic(Listener, &UTacticalAITestListener::HandleCallout);
	TestTrue(TEXT("joined by itself"), Agent->IsInFight());
	Test.Run(1.f);
	TestFalse(TEXT("nothing to do without a target"), Agent->GetOrder().bActive);

	ACharacter* Target = Test.Spawn(900.);
	TestTrue(TEXT("target added"), Subsystem->AddTarget(Target));
	Test.Run(3.f);
	TestTrue(TEXT("may fire"), Agent->GetOrder().bMayFire);
	TestTrue(TEXT("at the target"), Agent->GetOrder().Target == Target);
	TestTrue(TEXT("aims at its body"), FVector::Distance(Agent->GetOrder().AimAt, Target->GetActorLocation()) < 100.);
	TestTrue(TEXT("the state says so"), Agent->GetState().bFighting);
	TestTrue(TEXT("the game was told"), Listener->Orders > 0 && Listener->States > 0 && Listener->Callouts > 0);
	TestFalse(TEXT("a late answer is refused"), Agent->FinishAction(Agent->GetOrder().Serial + 1, true));

	TestTrue(TEXT("target removed"), Subsystem->RemoveTarget(Target, false));
	TestTrue(TEXT("no order names it any more"), [&] { Test.Run(0.2f); return Agent->GetOrder().Target != Target; }());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTacticalAIBehindTest, "Reuse.TacticalAI.OnlyTheHitTellsOfATargetBehind",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FTacticalAIBehindTest::RunTest(const FString& Parameters)
{
	FScopedTestWorld Test;
	UTacticalAIComponent* Agent = Test.Agent(0.);
	ACharacter* Target = Test.Spawn(-3000.); // agents face +X
	UTacticalAISubsystem::Get(Test.World)->AddTarget(Target);
	Test.Run(2.f);
	TestFalse(TEXT("does not know who is behind it"), Agent->GetOrder().bActive);
	// What Apply Damage raises. It cannot be used itself, because pawns take none without a game mode.
	Agent->GetOwner()->OnTakeAnyDamage.Broadcast(Agent->GetOwner(), 20.f, GetDefault<UDamageType>(), nullptr, Target);
	Test.Run(1.f);
	TestTrue(TEXT("a hit gives the shooter away"), Agent->Explain().Contains(TEXT("was hit")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTacticalAINoiseTest, "Reuse.TacticalAI.HearsShotsAndMakeNoise",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FTacticalAINoiseTest::RunTest(const FString& Parameters)
{
	FScopedTestWorld Test;
	UTacticalAISubsystem* Subsystem = UTacticalAISubsystem::Get(Test.World);
	UTacticalAIComponent* One = Test.Agent(0.);
	ACharacter* Target = Test.Spawn(-1500.);
	TestFalse(TEXT("nobody we fight"), Subsystem->ReportNoise(Target, Target->GetActorLocation(), 9000.f));
	Subsystem->AddTarget(Target);
	Test.Run(0.5f);
	Target->MakeNoise(1.f, Target, Target->GetActorLocation(), 9000.f);
	Test.Run(0.5f);
	TestFalse(TEXT("Make Noise is left alone unless asked for"), One->Explain().Contains(TEXT("learned")));

	UTacticalAISettings* Settings = GetMutableDefault<UTacticalAISettings>();
	const bool bBefore = Settings->bHearMakeNoise;
	Settings->bHearMakeNoise = true;
	{
		FScopedTestWorld Other;
		UTacticalAIComponent* Listens = Other.Agent(0.);
		ACharacter* Loud = Other.Spawn(-1500.);
		UTacticalAISubsystem::Get(Other.World)->AddTarget(Loud);
		Other.Run(0.5f);
		Loud->MakeNoise(1.f, Loud, Loud->GetActorLocation(), 9000.f);
		Other.Run(0.5f);
		TestTrue(TEXT("heard Make Noise"), Listens->Explain().Contains(TEXT("learned")));
	}
	Settings->bHearMakeNoise = bBefore;

	UTacticalAIComponent* Two = Test.Agent(200.);
	TestTrue(TEXT("shot reported"), Subsystem->ReportShot(Target, Target->GetActorLocation(), FVector(5000., 0., 0.)));
	Test.Run(0.5f);
	TestTrue(TEXT("heard the shot"), Two->Explain().Contains(TEXT("learned")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTacticalAIDeathTest, "Reuse.TacticalAI.LeavesWhenDeadOrDestroyed",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FTacticalAIDeathTest::RunTest(const FString& Parameters)
{
	FScopedTestWorld Test;
	UTacticalAISubsystem* Subsystem = UTacticalAISubsystem::Get(Test.World);
	UTacticalAIComponent* Dies = Test.Agent(0.);
	UTacticalAIComponent* Vanishes = Test.Agent(300.);
	UTacticalAIComponent* Lives = Test.Agent(600.);
	TestEqual(TEXT("all three joined"), Subsystem->GetAgentCount(), 3);
	TestFalse(TEXT("nobody joins twice"), Lives->Join());
	Dies->Status.Health = 0.f;
	Vanishes->GetOwner()->Destroy();
	Test.Run(0.2f);
	TestEqual(TEXT("one is left"), Subsystem->GetAgentCount(), 1);
	TestFalse(TEXT("the dead one knows"), Dies->IsInFight());
	Dies->Status.Health = 1.f;
	TestTrue(TEXT("a character from a pool may return"), Dies->Join());

	// A game that destroys the character while it is told what to do.
	UTacticalAITestListener* Listener = NewObject<UTacticalAITestListener>();
	Listener->bDestroys = true;
	Lives->OnOrder.AddDynamic(Listener, &UTacticalAITestListener::HandleOrder);
	Subsystem->AddTarget(Test.Spawn(1500.));
	Test.Run(3.f);
	TestEqual(TEXT("it is gone and the other one goes on"), Subsystem->GetAgentCount(), 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTacticalAIControllerTest, "Reuse.TacticalAI.LosingTheControllerCountsAsDeath",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FTacticalAIControllerTest::RunTest(const FString& Parameters)
{
	FScopedTestWorld Test;
	UTacticalAIComponent* Never = Test.Agent(0.);
	UTacticalAIComponent* Had = Test.Agent(300.);
	AAIController* Controller = Test.World->SpawnActor<AAIController>(AAIController::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator);
	Controller->Possess(Had->GetOwner<APawn>());
	Test.Run(0.2f);
	TestTrue(TEXT("both fight"), Never->IsInFight() && Had->IsInFight());
	Controller->UnPossess(); // what most games do to the dead
	Test.Run(0.2f);
	TestFalse(TEXT("whoever lost it is dead"), Had->IsInFight());
	TestTrue(TEXT("whoever has none yet is not"), Never->IsInFight());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTacticalAIForgottenTest, "Reuse.TacticalAI.SaysWhatTheGameForgot",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FTacticalAIForgottenTest::RunTest(const FString& Parameters)
{
	AddExpectedError(TEXT("nobody listens"));
	AddExpectedError(TEXT("cannot be a target"));
	FScopedTestWorld Test;
	UTacticalAIComponent* Agent = Test.Agent(0.);
	UTacticalAISubsystem* Subsystem = UTacticalAISubsystem::Get(Test.World);
	TestTrue(TEXT("target added"), Subsystem->AddTarget(Test.Spawn(900.)));
	TestFalse(TEXT("agents do not fight each other"), Subsystem->AddTarget(Agent->GetOwner()));
	Test.Run(3.f); // it wants to shoot, and OnOrder is not bound
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTacticalAICloakTest, "Reuse.TacticalAI.DoesNotSeeTheCloaked",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FTacticalAICloakTest::RunTest(const FString& Parameters)
{
	FScopedTestWorld Test;
	UTacticalAIComponent* Agent = Test.Agent(0.);
	UTacticalAISubsystem* Subsystem = UTacticalAISubsystem::Get(Test.World);
	ACharacter* Target = Test.Spawn(900.);
	TestFalse(TEXT("not a target yet"), Subsystem->SetTargetHidden(Target, true));
	Subsystem->AddTarget(Target);
	TestTrue(TEXT("cloaked"), Subsystem->SetTargetHidden(Target, true));
	Test.Run(2.f);
	TestFalse(TEXT("nothing seen"), Agent->GetOrder().bActive);
	Subsystem->SetTargetHidden(Target, false);
	Target->SetActorHiddenInGame(true);
	Test.Run(2.f);
	TestFalse(TEXT("hidden actors are cloaked"), Agent->GetOrder().bActive);
	Target->SetActorHiddenInGame(false);
	Test.Run(2.f);
	TestTrue(TEXT("seen"), Agent->GetOrder().bActive);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTacticalAIWantedMoveTest, "Reuse.TacticalAI.TellsOthersWhereItWantsToGo",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FTacticalAIWantedMoveTest::RunTest(const FString& Parameters)
{
	FScopedTestWorld Test;
	UTacticalAIComponent* Agent = Test.Agent(0.);
	FVector Velocity, Next;
	float Remaining = 0.f;
	TestNotNull(TEXT("others look for this name"), Agent->FindFunction(TEXT("GetWantedMove")));
	TestNotNull(TEXT("and this one"), Agent->FindFunction(TEXT("SetMovedByOthers")));
	Test.Run(0.5f);
	TestFalse(TEXT("nothing to do"), Agent->GetWantedMove(Velocity, Next, Remaining));
	TestTrue(TEXT("so it waits"), Remaining >= 0.f);

	// Without a navmesh path following cannot walk, so here the game would.
	UTacticalAIComponent* Walker = Test.Agent(300.);
	Walker->Leave(false);
	TestFalse(TEXT("out of the fight"), Walker->GetWantedMove(Velocity, Next, Remaining));
	TestTrue(TEXT("nobody knows a way"), Remaining < 0.f);
	Walker->Archetype = NewObject<UTacticalBrute>();
	Walker->Squad = -1;
	Walker->bMoveCharacter = false;
	Walker->Join();
	Walker->SetMovedByOthers(true); // or it would give up after a while, because it does not get any closer
	UTacticalAISubsystem::Get(Test.World)->AddTarget(Test.Spawn(2500.));
	Test.Run(3.f);
	TestTrue(TEXT("on its way"), Walker->GetOrder().bMove);
	TestTrue(TEXT("and says so"), Walker->GetWantedMove(Velocity, Next, Remaining));
	TestTrue(TEXT("towards the target"), Velocity.X > 100. && Remaining > 0.f);
	Test.Run(6.f);
	TestTrue(TEXT("keeps its aim while others move it"), Walker->GetWantedMove(Velocity, Next, Remaining));
	Walker->SetMovedByOthers(false);
	Walker->Status.bDowned = true;
	Test.Run(0.5f);
	TestTrue(TEXT("stands on purpose"), !Walker->GetWantedMove(Velocity, Next, Remaining) && Remaining >= 0.f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTacticalAIClientTest, "Reuse.TacticalAI.ClientsDecideNothing",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FTacticalAIClientTest::RunTest(const FString& Parameters)
{
	FScopedTestWorld Test;
	UTacticalAIComponent* Agent = Test.Agent(0., ROLE_SimulatedProxy);
	TestTrue(TEXT("the component replicates"), Agent->GetIsReplicated());
	TestFalse(TEXT("does not join by itself"), Agent->IsInFight());
	TestFalse(TEXT("may not join"), Agent->Join());
	TestFalse(TEXT("may not finish anything"), Agent->FinishAction(0, true));
	TestFalse(TEXT("may not report hits"), Agent->ReportHit(1.f, nullptr));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
