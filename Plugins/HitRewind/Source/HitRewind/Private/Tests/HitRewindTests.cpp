#include "HitRewindTestActor.h"

#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "HitRewindSubsystem.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
constexpr float Frame = 0.05f;

/** A shooter at the origin and a ball of 30 cm, five metres in front of it, in an empty world. */
struct FShootingRange
{
	FShootingRange()
	{
		World = UWorld::CreateWorld(EWorldType::Game, false);
		GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
		World->InitializeActorsForPlay(FURL());
		World->BeginPlay();
		Rewind = World->GetSubsystem<UHitRewindSubsystem>();
		Rewind->bAlwaysRecord = true;

		By = World->SpawnActor<AHitRewindTestActor>();
		Enemy = World->SpawnActor<AHitRewindTestActor>(FVector(500, 0, 0), FRotator::ZeroRotator);
		FHitRewindShape Ball;
		Ball.Radius = 30.f;
		Ball.DamageScale = 2.f;
		Ball.Zone = TEXT("Ball");
		Enemy->Target->Shapes.Add(Ball);
	}

	~FShootingRange()
	{
		GEngine->DestroyWorldContext(World);
		World->DestroyWorld(false);
	}

	void Begin()
	{
		By->Begin();
		Enemy->Begin();
		Enemy->Target->RefreshShapes(); // in case play had already begun when it was spawned
		Step(1);
	}

	void Step(int32 Frames, const FVector& EnemyMove = FVector::ZeroVector)
	{
		for (int32 I = 0; I < Frames; ++I)
		{
			Enemy->SetActorLocation(Enemy->GetActorLocation() + EnemyMove);
			World->Tick(LEVELTICK_All, Frame);
		}
	}

	/** What arrives from a client that saw the enemy at a place some time ago. */
	void FireFromClient(const FVector& At, double SecondsAgo)
	{
		FHitRewindRequest Request;
		Request.Number = ++Number;
		Request.Direction = At.GetSafeNormal();
		Request.ViewTime = Rewind->Now() - SecondsAgo;
		By->Shooter->ServerFire_Implementation(Request);
	}

	EHitRewindVerdict LastVerdict() const { return By->LastResult.Verdict; }

	UWorld* World = nullptr;
	UHitRewindSubsystem* Rewind = nullptr;
	AHitRewindTestActor* By = nullptr;
	AHitRewindTestActor* Enemy = nullptr;
	int32 Number = 0;
};

/** Something that stops traces. */
UBoxComponent* AddBox(AActor& Owner, const FVector& HalfSize)
{
	UBoxComponent* Box = NewObject<UBoxComponent>(&Owner);
	Box->InitBoxExtent(HalfSize);
	Box->SetCollisionProfileName(TEXT("BlockAll"));
	Owner.SetRootComponent(Box);
	Box->RegisterComponent();
	return Box;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHitRewindHitsThePastTest, "Reuse.HitRewind.HitsWhereTheTargetWas",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHitRewindHitsThePastTest::RunTest(const FString& Parameters)
{
	FShootingRange Range;
	Range.Begin();
	Range.Step(6, FVector(0, 100, 0));
	const FVector Seen = Range.Enemy->GetActorLocation();
	Range.Step(2, FVector(0, 100, 0));

	Range.FireFromClient(Seen, 2 * Frame);
	TestTrue(TEXT("the shot is accepted"), Range.LastVerdict() == EHitRewindVerdict::Accepted);
	TestEqual(TEXT("the target is damaged once"), Range.Enemy->TimesDamaged, 1);
	TestEqual(TEXT("by the damage times the scale of the shape"), Range.Enemy->DamageTaken, 50.f);
	if (TestEqual(TEXT("the result names one hit"), Range.By->LastResult.Hits.Num(), 1))
	{
		const FHitRewindHit& Hit = Range.By->LastResult.Hits[0];
		TestTrue(TEXT("on the target"), Hit.Target == Range.Enemy);
		TestTrue(TEXT("in its zone"), Hit.Zone == FName(TEXT("Ball")));
		TestTrue(TEXT("at a point on its body now"), FVector::Dist(Hit.Point, Range.Enemy->GetActorLocation()) < 35.0);
	}

	Range.Step(4);
	Range.FireFromClient(Seen, 0);
	TestTrue(TEXT("a shot at the empty place is accepted"), Range.LastVerdict() == EHitRewindVerdict::Accepted);
	TestEqual(TEXT("but hits nothing"), Range.Enemy->TimesDamaged, 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHitRewindWallTest, "Reuse.HitRewind.WallsStopShots",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHitRewindWallTest::RunTest(const FString& Parameters)
{
	FShootingRange Range;
	AActor* Wall = Range.World->SpawnActor<AActor>();
	AddBox(*Wall, FVector(10, 200, 200));
	Wall->SetActorLocation(FVector(250, 0, 0));
	Range.Begin();

	Range.FireFromClient(FVector(500, 0, 0), 0);
	TestEqual(TEXT("the wall protects the target"), Range.Enemy->TimesDamaged, 0);

	Wall->SetActorLocation(FVector(250, 1000, 0));
	Range.Step(4);
	Range.FireFromClient(FVector(500, 0, 0), 0);
	TestEqual(TEXT("without it the target is hit"), Range.Enemy->TimesDamaged, 1);

	// Targets are tested by their shapes, so what they collide with is looked through, up to a point.
	Wall->SetActorLocation(FVector(450, 0, 0));
	for (int32 I = 0; I < 20; ++I)
	{
		AHitRewindTestActor* Body = Range.World->SpawnActor<AHitRewindTestActor>();
		FHitRewindShape Aside;
		Aside.Start = Aside.End = FVector(0, 0, 1000);
		Body->Target->Shapes.Add(Aside);
		AddBox(*Body, FVector(5, 50, 50));
		Body->SetActorLocation(FVector(50 + 15 * I, 0, 0));
		Body->Begin();
		Body->Target->RefreshShapes();
	}
	Range.Step(4);
	Range.FireFromClient(FVector(500, 0, 0), 0);
	TestTrue(TEXT("the shot past the crowd is accepted"), Range.LastVerdict() == EHitRewindVerdict::Accepted);
	TestEqual(TEXT("a crowd does not open the wall behind it"), Range.Enemy->TimesDamaged, 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHitRewindRefusalTest, "Reuse.HitRewind.RefusesWhatIsNotAllowed",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHitRewindRefusalTest::RunTest(const FString& Parameters)
{
	const FVector At(500, 0, 0);
	FShootingRange Range;
	Range.By->Shooter->Weapons[0].FireInterval = 1.f;
	Range.Begin();
	Range.By->Shooter->SetAmmo(0, 2);

	Range.FireFromClient(At, 0);
	TestTrue(TEXT("the first shot is accepted"), Range.LastVerdict() == EHitRewindVerdict::Accepted);
	TestEqual(TEXT("and uses a round"), Range.By->Shooter->GetAmmo(0), 1);
	Range.FireFromClient(At, 0);
	TestTrue(TEXT("the second comes too soon"), Range.LastVerdict() == EHitRewindVerdict::TooFast);

	Range.Step(30);
	--Range.Number;
	Range.FireFromClient(At, 0);
	TestTrue(TEXT("a number is good for one shot"), Range.LastVerdict() == EHitRewindVerdict::Replayed);
	Range.By->Shooter->SetFiringAllowed(false);
	Range.FireFromClient(At, 0);
	TestTrue(TEXT("a downed player cannot shoot"), Range.LastVerdict() == EHitRewindVerdict::NotAllowed);
	Range.By->Shooter->SetFiringAllowed(true);
	Range.By->Shooter->SetAmmo(0, 0);
	Range.FireFromClient(At, 0);
	TestTrue(TEXT("nor can one without ammunition"), Range.LastVerdict() == EHitRewindVerdict::NoAmmo);
	Range.By->Shooter->SetAmmo(0, 5);
	Range.By->SetActorLocation(FVector(0, 3000, 0));
	Range.Step(20);
	Range.FireFromClient(At, 0);
	TestTrue(TEXT("nor from where the player is not"), Range.LastVerdict() == EHitRewindVerdict::OriginTooFar);

	TestEqual(TEXT("only the accepted shot did damage"), Range.Enemy->TimesDamaged, 1);
	TestEqual(TEXT("refused shots cost nothing"), Range.By->Shooter->GetAmmo(0), 5);
	TestEqual(TEXT("the report counts them all"), Range.By->Shooter->GetReport().Shots, 6);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHitRewindAuthorityTest, "Reuse.HitRewind.ClientsCannotChangeServerState",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHitRewindAuthorityTest::RunTest(const FString& Parameters)
{
	FShootingRange Range;
	Range.Begin();
	Range.By->SetRole(ROLE_SimulatedProxy);
	Range.Enemy->SetRole(ROLE_SimulatedProxy);

	Range.By->Shooter->SetAmmo(0, 99);
	Range.By->Shooter->SetFiringAllowed(false);
	Range.Enemy->Target->SetHittable(false);
	TestEqual(TEXT("ammunition"), Range.By->Shooter->GetAmmo(0), -1);
	TestTrue(TEXT("permission to fire"), Range.By->Shooter->IsFiringAllowed());
	TestTrue(TEXT("what can be hit"), Range.Enemy->Target->IsHittable());
	TestFalse(TEXT("somebody else's pawn cannot be made to shoot"), Range.By->Shooter->Fire(0, FVector::ZeroVector, FVector(1, 0, 0)));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHitRewindDeadTargetTest, "Reuse.HitRewind.DeadTargetsTakeNoDamage",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHitRewindDeadTargetTest::RunTest(const FString& Parameters)
{
	const FVector At(500, 0, 0);
	FShootingRange Range;
	Range.Begin();
	Range.Step(4);
	Range.Enemy->Target->SetHittable(false);
	Range.Step(1);

	Range.FireFromClient(At, 2 * Frame);
	TestEqual(TEXT("the shooter saw it alive, so the shot stops at it"), Range.By->LastResult.Hits.Num(), 1);
	TestEqual(TEXT("without damage"), Range.Enemy->TimesDamaged, 0);

	Range.Step(4);
	Range.Enemy->Target->SetHittable(true);
	Range.Step(1);
	Range.FireFromClient(At, 0);
	TestEqual(TEXT("back from the pool it can be hit again"), Range.Enemy->TimesDamaged, 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHitRewindReshapeTest, "Reuse.HitRewind.ChangedShapesKeepThePast",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHitRewindReshapeTest::RunTest(const FString& Parameters)
{
	FShootingRange Range;
	Range.Begin();
	Range.Step(6, FVector(0, 100, 0));
	const FVector Seen = Range.Enemy->GetActorLocation();
	Range.Step(2, FVector(0, 100, 0));
	Range.Enemy->Target->Shapes[0].Radius = 20.f; // it has lost something
	Range.Enemy->Target->RefreshShapes();

	Range.FireFromClient(Seen, 2 * Frame);
	TestEqual(TEXT("a shot from before the change still counts"), Range.Enemy->TimesDamaged, 1);
	Range.Step(4);
	Range.FireFromClient(Range.Enemy->GetActorLocation() + FVector(0, 0, 25), 0);
	TestEqual(TEXT("with the new shapes"), Range.Enemy->TimesDamaged, 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHitRewindLocalFireTest, "Reuse.HitRewind.LocalShotsReportOnce",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHitRewindLocalFireTest::RunTest(const FString& Parameters)
{
	FShootingRange Range;
	Range.Rewind->bAlwaysRecord = false; // as in a single-player game
	Range.Begin();
	UHitRewindShooterComponent* Shooter = Range.By->Shooter;

	TestTrue(TEXT("the shot is fired"), Shooter->Fire(0, FVector::ZeroVector, FVector(1, 0, 0)));
	TestEqual(TEXT("one event for effects"), Range.By->Shots, 1);
	TestEqual(TEXT("with the hit that is seen"), Range.By->LastShot.Hits.Num(), 1);
	TestEqual(TEXT("one result"), Range.By->Results, 1);
	TestEqual(TEXT("damage once"), Range.Enemy->TimesDamaged, 1);
	TestFalse(TEXT("the trigger can be held"), Shooter->Fire(0, FVector::ZeroVector, FVector(1, 0, 0)));
	Range.Step(4);
	TestTrue(TEXT("and fires when the weapon is ready"), Shooter->FireFromView(0));
	TestEqual(TEXT("along the view"), Range.Enemy->TimesDamaged, 2);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHitRewindProjectileTest, "Reuse.HitRewind.ProjectilesArrive",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHitRewindProjectileTest::RunTest(const FString& Parameters)
{
	FShootingRange Range;
	Range.Rewind->bAlwaysRecord = false;
	FHitRewindWeapon& Launcher = Range.By->Shooter->Weapons[0];
	Launcher.Kind = EHitRewindWeaponKind::Projectile;
	Launcher.ProjectileSpeed = 1000.f;
	Range.Begin();

	Range.By->Shooter->Fire(0, FVector::ZeroVector, FVector(1, 0, 0));
	TestFalse(TEXT("it is on its way"), Range.By->LastResult.bFinal);
	Range.Step(4);
	TestEqual(TEXT("and takes its time"), Range.Enemy->TimesDamaged, 0);
	Range.Step(8);
	TestTrue(TEXT("until it ends"), Range.By->LastResult.bFinal);
	TestTrue(TEXT("at the target"), FMath::Abs(Range.By->LastResult.End.X - 470.0) < 2.0);
	TestEqual(TEXT("which is damaged once"), Range.Enemy->TimesDamaged, 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FHitRewindAutomaticShapesTest, "Reuse.HitRewind.AutomaticShapesFitTheCapsule",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FHitRewindAutomaticShapesTest::RunTest(const FString& Parameters)
{
	FShootingRange Range;
	Range.Enemy->Target->Shapes.Reset();
	UCapsuleComponent* Capsule = NewObject<UCapsuleComponent>(Range.Enemy);
	Capsule->InitCapsuleSize(40.f, 90.f);
	Capsule->SetupAttachment(Range.Enemy->GetRootComponent());
	Capsule->SetRelativeLocation(FVector(0, 0, 50));
	Capsule->RegisterComponent();
	Range.Begin();

	TestEqual(TEXT("a head and a body"), Range.Enemy->Target->GetActiveShapes().Num(), 2);
	Range.FireFromClient(FVector(500, 0, 130), 0);
	TestEqual(TEXT("a shot at the head counts double"), Range.Enemy->DamageTaken, 50.f);
	Range.Step(4);
	Range.FireFromClient(FVector(500, 0, 50), 0);
	TestEqual(TEXT("one at the body does not"), Range.Enemy->DamageTaken, 75.f);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
