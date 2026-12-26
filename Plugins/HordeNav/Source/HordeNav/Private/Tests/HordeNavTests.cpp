#include "AIController.h"
#include "Components/BoxComponent.h"
#include "Components/BrushComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SceneComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "HordeNavAgentComponent.h"
#include "HordeNavDoorComponent.h"
#include "HordeNavLinkComponent.h"
#include "HordeNavReader.h"
#include "HordeNavSubsystem.h"
#include "Misc/AutomationTest.h"
#include "Navigation/PathFollowingComponent.h"
#include "NavigationSystem.h"
#include "NavMesh/NavMeshBoundsVolume.h"
#include "PhysicsEngine/BodySetup.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
constexpr float Frame = 1.f / 30;

/** A solid floor at height 0 in an empty world, and one zombie on it. The walkable surface is up to the test. */
struct FHordeNavTestWorld
{
	FHordeNavTestWorld()
	{
		World = UWorld::CreateWorld(EWorldType::Game, false);
		GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
		World->InitializeActorsForPlay(FURL());
		World->BeginPlay();
		Horde = World->GetSubsystem<UHordeNavSubsystem>();

		UBoxComponent* Floor = AddRoot<UBoxComponent>(FVector(0, 0, -50));
		Floor->SetBoxExtent(FVector(3000, 3000, 50));
		Floor->SetCollisionProfileName(TEXT("BlockAll"));
	}

	~FHordeNavTestWorld()
	{
		GEngine->DestroyWorldContext(World);
		World->DestroyWorld(false);
	}

	/** An actor that consists of one component. Play begins for it when Begin is called. */
	template <class T>
	T* AddRoot(const FVector& Location)
	{
		AActor* Actor = World->SpawnActor<AActor>();
		T* Component = NewObject<T>(Actor);
		Actor->SetRootComponent(Component);
		Component->RegisterComponent();
		Component->SetWorldLocation(Location);
		return Component;
	}

	void AddZombie(const FVector& Feet, bool bServer = true)
	{
		Zombie = World->SpawnActor<ACharacter>(Feet + FVector(0, 0, 90), FRotator::ZeroRotator);
		World->SpawnActor<AAIController>()->Possess(Zombie);
		Agent = NewObject<UHordeNavAgentComponent>(Zombie);
		Agent->RegisterComponent();
		if (!bServer)
		{
			Zombie->SetRole(ROLE_SimulatedProxy);
		}
		Zombie->DispatchBeginPlay();
	}

	/** Runs the world until the condition holds. False when it never does. */
	bool Until(float Seconds, TFunctionRef<bool()> Condition)
	{
		for (float Time = 0; Time < Seconds; Time += Frame)
		{
			World->Tick(LEVELTICK_All, Frame);
			if (Condition())
			{
				return true;
			}
		}
		return false;
	}

	static TArray<FVector> Square(double X0, double X1, double HalfWidth)
	{
		return {FVector(X0, -HalfWidth, 0), FVector(X1, -HalfWidth, 0), FVector(X1, HalfWidth, 0), FVector(X0, HalfWidth, 0)};
	}

	UWorld* World = nullptr;
	UHordeNavSubsystem* Horde = nullptr;
	ACharacter* Zombie = nullptr;
	UHordeNavAgentComponent* Agent = nullptr;
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHordeNavChaseTest, "Reuse.HordeNav.CharacterWalksToItsTarget",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHordeNavChaseTest::RunTest(const FString& Parameters)
{
	FHordeNavTestWorld Test;
	Test.Horde->SetSurface({Test.Square(-1000, 1000, 500)}, {}, 35);
	AActor* Target = Test.AddRoot<USceneComponent>(FVector(800, 0, 0))->GetOwner();
	Test.Horde->AddTarget(Target);
	Test.AddZombie(FVector(-800, 0, 0));

	TestTrue(TEXT("the component replicates"), Test.Agent->GetIsReplicated());
	TestEqual(TEXT("it joined"), Test.Horde->GetStats().Agents, 1);
	TestTrue(TEXT("it gets there"), Test.Until(10, [&] { return Test.Agent->GetState() == EHordeNavState::InReach; }));
	TestTrue(TEXT("and stands next to its target"), FVector::Dist2D(Test.Zombie->GetActorLocation(), Target->GetActorLocation()) < 140);
	TestTrue(TEXT("which it knows"), Test.Agent->GetTarget() == Target);
	TestEqual(TEXT("the target knows its pursuers"), Test.Horde->GetPursuerCount(Target), 1);

	Test.Horde->SetTargetEnabled(Target, false);
	TestTrue(TEXT("a disabled target is left alone"), Test.Until(2, [&] { return Test.Agent->GetState() == EHordeNavState::Idle; }));
	Test.Agent->SetInHorde(false);
	TestEqual(TEXT("it left"), Test.Horde->GetStats().Agents, 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHordeNavDoorTest, "Reuse.HordeNav.DoorClosesAndOpensTheWay",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHordeNavDoorTest::RunTest(const FString& Parameters)
{
	FHordeNavTestWorld Test;
	Test.Horde->SetSurface({Test.Square(-1000, 0, 100), Test.Square(0, 1000, 100)}, {{1}, {0}}, 35);
	Test.Horde->AddTarget(Test.AddRoot<USceneComponent>(FVector(800, 0, 0))->GetOwner());
	UHordeNavDoorComponent* Door = Test.AddRoot<UHordeNavDoorComponent>(FVector(0, 0, 110));
	Door->SetBoxExtent(FVector(10, 150, 110));
	Door->SetOpen(false);
	Door->GetOwner()->DispatchBeginPlay();
	Test.AddZombie(FVector(-800, 0, 0));

	TestTrue(TEXT("the door is in the way"), Door->IsConnected());
	TestTrue(TEXT("there is no route"), Test.Until(2, [&] { return Test.Agent->GetState() == EHordeNavState::NoRoute; }));
	Door->SetOpen(true);
	TestTrue(TEXT("until it opens"), Test.Until(10, [&] { return Test.Agent->GetState() == EHordeNavState::InReach; }));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHordeNavLinkTest, "Reuse.HordeNav.VaultCarriesTheCharacterAcross",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHordeNavLinkTest::RunTest(const FString& Parameters)
{
	FHordeNavTestWorld Test;
	Test.Horde->SetSurface({Test.Square(-1000, -60, 200), Test.Square(60, 1000, 200)}, {}, 35);
	Test.Horde->AddTarget(Test.AddRoot<USceneComponent>(FVector(800, 0, 0))->GetOwner());
	UHordeNavLinkComponent* Link = Test.AddRoot<UHordeNavLinkComponent>(FVector(-80, 0, 0));
	Link->Kind = EHordeNavCrossing::Vault;
	Link->End = FVector(160, 0, 0);
	Link->Seconds = 0.5f;
	Link->GetOwner()->DispatchBeginPlay();
	Test.AddZombie(FVector(-800, 0, 0));

	TestTrue(TEXT("both ends are on the surface"), Link->IsConnected());
	TestTrue(TEXT("the crossing begins"), Test.Until(10, [&] { return Test.Agent->GetCrossing().bActive; }));
	TestTrue(TEXT("it says which link"), Test.Agent->GetCrossing().Link == Link && Test.Agent->GetCrossing().Kind == EHordeNavCrossing::Vault);
	TestTrue(TEXT("the character does not walk meanwhile"), Test.Zombie->GetCharacterMovement()->MovementMode == MOVE_None);
	TestTrue(TEXT("the crossing ends"), Test.Until(1, [&] { return !Test.Agent->GetCrossing().bActive; }));
	TestTrue(TEXT("on the other side"), Test.Zombie->GetActorLocation().X > 0);
	TestTrue(TEXT("where it walks again"), Test.Zombie->GetCharacterMovement()->MovementMode == MOVE_Walking);
	TestTrue(TEXT("to its target"), Test.Until(10, [&] { return Test.Agent->GetState() == EHordeNavState::InReach; }));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHordeNavClientTest, "Reuse.HordeNav.ClientsDoNotSteer",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHordeNavClientTest::RunTest(const FString& Parameters)
{
	FHordeNavTestWorld Test;
	Test.Horde->SetSurface({Test.Square(-1000, 1000, 500)}, {}, 35);
	Test.AddZombie(FVector::ZeroVector, false);
	Test.Agent->SetInHorde(true);
	TestEqual(TEXT("a client's copy does not join"), Test.Horde->GetStats().Agents, 0);
	TestFalse(TEXT("nor choose targets"), Test.Agent->ChaseOnly(Test.Zombie));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHordeNavInterruptedLinkTest, "Reuse.HordeNav.CrossingsEndWhenTheGameTakesOver",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHordeNavInterruptedLinkTest::RunTest(const FString& Parameters)
{
	FHordeNavTestWorld Test;
	Test.Horde->SetSurface({Test.Square(-1000, -60, 200), Test.Square(60, 1000, 200)}, {}, 35);
	AActor* Target = Test.AddRoot<USceneComponent>(FVector(800, 0, 0))->GetOwner();
	Test.Horde->AddTarget(Target);
	UHordeNavLinkComponent* Link = Test.AddRoot<UHordeNavLinkComponent>(FVector(-80, 0, 0));
	Link->End = FVector(160, 0, 0);
	Link->Seconds = 1.f;
	Link->GetOwner()->DispatchBeginPlay();
	Test.AddZombie(FVector(-300, 0, 0));
	const auto Crosses = [&] { return Test.Agent->GetCrossing().bActive; };
	const auto PawnResponse = [&] { return Test.Zombie->GetCapsuleComponent()->GetCollisionResponseToChannel(ECC_Pawn); };

	TestTrue(TEXT("pawns are solid to it"), PawnResponse() == ECR_Block);
	TestTrue(TEXT("the crossing begins"), Test.Until(10, Crosses));
	TestTrue(TEXT("nobody is pushed by it"), PawnResponse() == ECR_Ignore);
	Test.Until(0.5f, [] { return false; });
	Test.Zombie->GetCharacterMovement()->SetMovementMode(MOVE_Falling); // Knocked out of the window.
	TestTrue(TEXT("that ends the crossing"), Test.Until(0.2f, [&] { return !Crosses(); }));
	TestTrue(TEXT("and it goes on by itself"), Test.Until(15, [&] { return Test.Agent->GetState() == EHordeNavState::InReach; }));
	TestTrue(TEXT("pawns are solid to it again"), PawnResponse() == ECR_Block);

	// The next one is killed half way.
	Test.AddZombie(FVector(-300, 0, 0));
	TestTrue(TEXT("another crossing begins"), Test.Until(10, Crosses));
	Test.Agent->SetInHorde(false);
	TestFalse(TEXT("leaving the horde ends it"), Crosses());
	TestTrue(TEXT("with everything given back"), PawnResponse() == ECR_Block && Test.Zombie->GetCharacterMovement()->MovementMode != MOVE_None);
	Test.AddZombie(FVector(-300, 0, 0));
	TestTrue(TEXT("the link is free again"), Test.Until(10, Crosses));
	Test.Zombie->Destroy();
	TestEqual(TEXT("a destroyed one leaves"), Test.Horde->GetStats().Agents, 1);
	Test.AddZombie(FVector(-300, 0, 0));
	TestTrue(TEXT("and frees the link too"), Test.Until(10, Crosses));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHordeNavOthersTest, "Reuse.HordeNav.OthersMayMoveACharacterTheHordeDoesNot",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHordeNavOthersTest::RunTest(const FString& Parameters)
{
	FHordeNavTestWorld Test;
	FNavigationSystem::AddNavigationSystemToWorld(*Test.World, FNavigationSystemRunMode::GameMode); // Move To needs one, even without finding paths.
	Test.Horde->SetSurface({Test.Square(-1000, 1000, 500)}, {}, 35);
	Test.AddZombie(FVector(-800, 0, 0));
	AAIController* Controller = Cast<AAIController>(Test.Zombie->GetController());
	if (!TestNotNull(TEXT("it has a controller"), Controller))
	{
		return false;
	}
	FVector Velocity, Next;
	float Remaining = 0.f;
	const auto X = [&] { return Test.Zombie->GetActorLocation().X; };

	Test.Until(1, [] { return false; });
	Controller->MoveToLocation(FVector(-300, 0, 90), 5.f, false, false);
	TestTrue(TEXT("without a target it obeys Move To"), Test.Until(5, [&] { return X() > -400; }));
	TestFalse(TEXT("and the horde wants nothing"), Test.Agent->GetWantedMove(Velocity, Next, Remaining));

	AActor* Target = Test.AddRoot<USceneComponent>(FVector(800, 0, 0))->GetOwner();
	Test.Horde->AddTarget(Target);
	Controller->MoveToLocation(FVector(-900, 0, 90), 5.f, false, false);
	TestTrue(TEXT("with one the horde takes over"), Test.Until(3, [&] { return X() > -100; }));
	TestTrue(TEXT("and has stopped the other move"), Controller->GetMoveStatus() == EPathFollowingStatus::Idle);
	TestTrue(TEXT("it says what it wants"), Test.Agent->GetWantedMove(Velocity, Next, Remaining));
	TestTrue(TEXT("towards the target"), Velocity.X > 100 && Next.X > X() && Remaining > 300 && Remaining < 1000);

	Test.Agent->SetMovedByOthers(true);
	Controller->MoveToLocation(FVector(X() - 200, 0, 90), 5.f, false, false);
	const double Before = X();
	TestTrue(TEXT("lent out, it obeys others"), Test.Until(3, [&] { return X() < Before - 100; }));
	TestTrue(TEXT("and still says what the horde wants"), Test.Agent->GetWantedMove(Velocity, Next, Remaining) && Velocity.X > 100);
	Test.Agent->SetMovedByOthers(false);
	TestTrue(TEXT("given back, it goes on"), Test.Until(10, [&] { return Test.Agent->GetState() == EHordeNavState::InReach; }));
	TestFalse(TEXT("next to its target it wants nothing"), Test.Agent->GetWantedMove(Velocity, Next, Remaining));

	Test.Agent->SetHeld(true);
	Controller->MoveToLocation(FVector(0, 0, 90), 5.f, false, false);
	TestTrue(TEXT("held, it obeys Move To"), Test.Until(5, [&] { return X() < 200; }));
	TestTrue(TEXT("and is meant to stand"), !Test.Agent->GetWantedMove(Velocity, Next, Remaining) && Remaining >= 0);
	Test.Agent->SetInHorde(false);
	TestTrue(TEXT("outside the horde nobody knows a way"), !Test.Agent->GetWantedMove(Velocity, Next, Remaining) && Remaining < 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHordeNavLateDoorTest, "Reuse.HordeNav.DoorsMayComeLateAndMove",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHordeNavLateDoorTest::RunTest(const FString& Parameters)
{
	FHordeNavTestWorld Test;
	Test.Horde->SetSurface({Test.Square(-1000, 0, 100), Test.Square(0, 1000, 100)}, {{1}, {0}}, 35);
	Test.Horde->AddTarget(Test.AddRoot<USceneComponent>(FVector(800, 0, 0))->GetOwner());
	Test.AddZombie(FVector(-800, 0, 0));
	TestTrue(TEXT("it is on its way"), Test.Until(2, [&] { return Test.Agent->GetState() == EHordeNavState::Travelling; }));

	UHordeNavDoorComponent* Door = Test.AddRoot<UHordeNavDoorComponent>(FVector(0, 5000, 110));
	Door->SetBoxExtent(FVector(10, 150, 110));
	Door->SetOpen(false);
	Door->GetOwner()->DispatchBeginPlay();
	TestFalse(TEXT("far away the door does nothing"), Door->IsConnected());
	Door->SetWorldLocation(FVector(0, 0, 110));
	TestTrue(TEXT("moved into the way it shuts it"), Test.Until(2, [&] { return Door->IsConnected() && Test.Agent->GetState() == EHordeNavState::NoRoute; }));
	Door->GetOwner()->Destroy();
	TestTrue(TEXT("destroyed it does not"), Test.Until(10, [&] { return Test.Agent->GetState() == EHordeNavState::InReach; }));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHordeNavHeightTest, "Reuse.HordeNav.TargetsOnARoofAreOutOfReach",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHordeNavHeightTest::RunTest(const FString& Parameters)
{
	FHordeNavTestWorld Test;
	Test.Horde->SetSurface({Test.Square(-1000, 1000, 500)}, {}, 35);
	USceneComponent* Place = Test.AddRoot<USceneComponent>(FVector(300, 0, 250));
	AActor* Target = Place->GetOwner();
	Test.Horde->AddTarget(Target);
	Test.AddZombie(FVector(-300, 0, 0));
	TestTrue(TEXT("it comes as near as it can"), Test.Until(8, [&] { return Test.Agent->GetState() == EHordeNavState::OutOfReach; }));
	Test.Until(1, [] { return false; });
	TestTrue(TEXT("and the game can tell for how long"), Test.Horde->GetSecondsOutOfReach(Target) > 0.9f);
	Place->SetWorldLocation(FVector(300, 0, 100));
	TestTrue(TEXT("on a crate it is in reach"), Test.Until(3, [&] { return Test.Agent->GetState() == EHordeNavState::InReach; }));
	TestTrue(TEXT("and the time starts again"), Test.Horde->GetSecondsOutOfReach(Target) == 0.f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHordeNavDownedTest, "Reuse.HordeNav.DownedPlayersAreNoObstacleOncePawnsPassThem",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHordeNavDownedTest::RunTest(const FString& Parameters)
{
	FHordeNavTestWorld Test;
	Test.Horde->SetSurface({Test.Square(-1000, 1000, 40)}, {}, 35); // a corridor
	Test.Horde->AddTarget(Test.AddRoot<USceneComponent>(FVector(900, 0, 0))->GetOwner());
	UBoxComponent* Body = Test.AddRoot<UBoxComponent>(FVector(0, 0, 40));
	Body->SetBoxExtent(FVector(35, 35, 40));
	Body->SetCollisionProfileName(TEXT("BlockAll"));
	Test.Horde->AddTarget(Body->GetOwner());
	Test.Horde->SetTargetEnabled(Body->GetOwner(), false);
	Test.AddZombie(FVector(-800, 0, 0));
	const auto IsPast = [&] { return Test.Zombie->GetActorLocation().X > 100; };
	TestFalse(TEXT("nobody walks into a solid body"), Test.Until(6, IsPast));
	Body->SetCollisionResponseToChannel(ECC_Pawn, ECR_Ignore);
	TestTrue(TEXT("over one that lets pawns pass they do"), Test.Until(5, IsPast));
	return true;
}

/** Builds a navigation mesh for boxes and reads it, by its polygons and by sampling. Both have to describe the same place. */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHordeNavMeshTest, "Reuse.HordeNav.ReadsARealNavigationMesh",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHordeNavMeshTest::RunTest(const FString& Parameters)
{
	// Not a game world: in those only dynamic navigation meshes are ever built.
	UWorld* World = UWorld::CreateWorld(EWorldType::EditorPreview, false);
	GEngine->CreateNewWorldContext(EWorldType::EditorPreview).SetCurrentWorld(World);
	const auto AddBox = [World](const FVector& Middle, const FVector& Extent)
	{
		AActor* Actor = World->SpawnActor<AActor>();
		UBoxComponent* Box = NewObject<UBoxComponent>(Actor);
		Box->SetBoxExtent(Extent);
		Box->SetCollisionProfileName(TEXT("BlockAll"));
		Box->SetCanEverAffectNavigation(true);
		Actor->SetRootComponent(Box);
		Box->SetWorldLocation(Middle);
		Box->RegisterComponent();
	};
	// A floor with a thin wall across most of it, stairs of ten steps, and a platform 200 cm high.
	AddBox(FVector(0, 0, -50), FVector(1000, 600, 50));
	AddBox(FVector(-400, -200, 100), FVector(5, 400, 100));
	AddBox(FVector(800, 0, 100), FVector(200, 600, 100));
	for (int32 Step = 0; Step < 10; ++Step)
	{
		AddBox(FVector(315 + 30 * Step, 0, 10 * (Step + 1)), FVector(15, 100, 10 * (Step + 1)));
	}
	ANavMeshBoundsVolume* Volume = World->SpawnActor<ANavMeshBoundsVolume>();
	UBodySetup* Shape = NewObject<UBodySetup>(Volume->GetBrushComponent());
	Shape->AggGeom.BoxElems.Add(FKBoxElem(2200, 1400, 1000));
	Volume->GetBrushComponent()->BrushBodySetup = Shape;
	Volume->GetBrushComponent()->UpdateBounds();

	FNavigationSystem::AddNavigationSystemToWorld(*World, FNavigationSystemRunMode::EditorMode);
	UNavigationSystemV1* Navigation = FNavigationSystem::GetCurrent<UNavigationSystemV1>(World);
	if (Navigation)
	{
		Navigation->Build();
	}
	ANavigationData* Data = Navigation ? Navigation->GetDefaultNavDataInstance() : nullptr;
	FNavLocation Ground;
	const bool bBuilt = Data && Navigation->ProjectPointToNavigation(FVector(0, 300, 0), Ground, FVector(50, 50, 50), Data);
	TestTrue(TEXT("this test could build a navigation mesh (if not, its set-up is wrong, not the plugin)"), bBuilt);
	for (const bool bSample : {false, true})
	{
		if (!bBuilt)
		{
			break;
		}
		const FString Way = bSample ? TEXT("sampled: ") : TEXT("polygons: ");
		FHordeNavReader Reader(*Data, FVector::ZeroVector, 50, bSample);
		bool bRead = false;
		for (int32 Try = 0; Try < 600 && !bRead; ++Try)
		{
			bRead = Reader.Advance(0.1);
		}
		TestTrue(Way + TEXT("it can be read"), bRead && !Reader.IsTorn());
		FHordeNavBuild Build;
		Build.Config.CellSize = 50;
		Build.Config.Inset = Reader.Inset;
		Build.Surface = MoveTemp(Reader.Surface);
		Build.Run();
		const char* Nonsense = reuse::hordenav::FindNonsense(Build.Stats);
		TestTrue(Way + TEXT("it makes sense"), !Nonsense);
		if (Nonsense)
		{
			AddError(ANSI_TO_TCHAR(Nonsense));
		}
		if (!TestTrue(Way + TEXT("there is a surface"), Build.Result != nullptr))
		{
			continue;
		}
		const reuse::hordenav::Graph& Map = *Build.Result;
		const int32 Left = Map.Locate({-900, -400, 0}, 100), Right = Map.Locate({100, 300, 0}, 100), Top = Map.Locate({850, 400, 200}, 100);
		TestTrue(Way + TEXT("there is ground where it should be"), Left >= 0 && Right >= 0 && Top >= 0);
		if (Left >= 0 && Right >= 0 && Top >= 0)
		{
			TestTrue(Way + TEXT("the way round the wall connects both sides"), Map.Island(Left) == Map.Island(Right));
			TestTrue(Way + TEXT("the stairs lead to the platform"), Map.Island(Right) == Map.Island(Top));
		}
		TestTrue(Way + TEXT("the wall is a wall"), Map.Blocked({-550, -200, 0}, {-250, -200, 0}));
		TestFalse(Way + TEXT("beside it is none"), Map.Blocked({-550, 400, 0}, {-250, 400, 0}));
		float Worst = 0.f;
		for (int32 Cell = 0; Cell < Map.CellCount(); ++Cell)
		{
			const reuse::hordenav::Vec3 P = Map.Position(Cell);
			const float Floor = P.X < 300 ? 0.f : P.X < 600 ? (P.X - 300) * 200 / 300 : 200.f;
			Worst = FMath::Max(Worst, FMath::Abs(P.Z - Floor));
		}
		AddInfo(FString::Printf(TEXT("%s%d cells, %.0f square metres, at most %.0f cm from the ground"), *Way, Map.CellCount(), Build.Stats.Area, Worst));
		TestTrue(Way + TEXT("it follows the ground, also on the stairs"), Worst < 45);
		TestTrue(Way + TEXT("the area is about right"), Build.Stats.Area > 150 && Build.Stats.Area < 230);
	}
	GEngine->DestroyWorldContext(World);
	World->DestroyWorld(false);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
