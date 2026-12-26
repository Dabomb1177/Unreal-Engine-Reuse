#include "AIController.h"
#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "HAL/FileManager.h"
#include "MapDoctorConvert.h"
#include "MapDoctorFiles.h"
#include "MapDoctorInput.h"
#include "MapDoctorProbe.h"
#include "MapDoctorSettings.h"
#include "MapDoctorSubsystem.h"
#include "MapDoctorTestEnemy.h"
#include "MapDoctorWalkers.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
using reuse::mapdoctor::Cause;
using reuse::mapdoctor::Geometry;

/** A game world without navigation that lasts for one test. */
struct FMapDoctorTestWorld
{
	FMapDoctorTestWorld()
	{
		World = UWorld::CreateWorld(EWorldType::Game, false);
		GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
		World->InitializeActorsForPlay(FURL());
		World->BeginPlay();
	}

	~FMapDoctorTestWorld()
	{
		GEngine->DestroyWorldContext(World);
		World->DestroyWorld(false);
	}

	/** A block that players see. */
	AStaticMeshActor* AddBlock(const FVector& Min, const FVector& Max)
	{
		AStaticMeshActor* Actor = World->SpawnActor<AStaticMeshActor>();
		UStaticMeshComponent* Mesh = Actor->GetStaticMeshComponent();
		Mesh->SetMobility(EComponentMobility::Movable);
		Mesh->SetStaticMesh(LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube")));
		Mesh->SetCollisionProfileName(TEXT("BlockAll"));
		Actor->SetActorTransform(FTransform(FRotator(0, 0, 0), (Min + Max) / 2, (Max - Min) / 100));
		return Actor;
	}

	/** Collision that nobody sees. */
	AActor* AddInvisibleBlock(const FVector& Min, const FVector& Max)
	{
		AActor* Actor = World->SpawnActor<AActor>();
		UBoxComponent* Box = NewObject<UBoxComponent>(Actor);
		Box->SetBoxExtent((Max - Min) / 2);
		Box->SetCollisionProfileName(TEXT("BlockAll"));
		Actor->SetRootComponent(Box);
		Box->RegisterComponent();
		Actor->SetActorLocation((Min + Max) / 2);
		return Actor;
	}

	const UCapsuleComponent& Capsule() const { return *ACharacter::StaticClass()->GetDefaultObject<ACharacter>()->GetCapsuleComponent(); }

	UWorld* World = nullptr;
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMapDoctorProbeTest, "Reuse.MapDoctor.ProbeSeesFloorsAndWalls",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FMapDoctorProbeTest::RunTest(const FString& Parameters)
{
	FMapDoctorTestWorld Test;
	Test.AddBlock(FVector(-500, -500, -20), FVector(500, 500, 0));
	Test.AddBlock(FVector(-500, -500, 300), FVector(500, 500, 320));
	const AActor* Wall = Test.AddBlock(FVector(200, -500, 0), FVector(220, 500, 300));
	const AActor* Unseen = Test.AddInvisibleBlock(FVector(-220, -500, 0), FVector(-200, 500, 300));
	const FMapDoctorProbe Probe(*Test.World, Test.Capsule());

	std::vector<reuse::mapdoctor::Floor> Floors;
	Probe.FindFloors(0, 0, -1000, 1000, Floors);
	if (TestEqual(TEXT("storeys under one point"), static_cast<int32>(Floors.size()), 2))
	{
		TestEqual(TEXT("upper floor"), Floors[0].Z, 320.0, 0.5);
		TestEqual(TEXT("lower floor"), Floors[1].Z, 0.0, 0.5);
		TestEqual(TEXT("slope"), Floors[0].SlopeDegrees, 0.0, 0.5);
	}
	const auto Go = [&Probe](double X, Geometry Shapes) { return Probe.Sweep({0, 0, 3}, {X, 0, 3}, 34, 176, Shapes); };
	const reuse::mapdoctor::Contact AtWall = Go(400, Geometry::Collision), AtUnseen = Go(-400, Geometry::Collision);
	TestTrue(TEXT("the wall blocks"), AtWall.bHit && !AtWall.bStartsInside);
	TestEqual(TEXT("where it blocks"), AtWall.Point.X, 200.0, 1.0);
	TestTrue(TEXT("the wall is named"), MapDoctor::ToUnreal(Probe.Describe(AtWall.Object).Name).StartsWith(Wall->GetActorNameOrLabel()));
	TestTrue(TEXT("the wall is visible"), Go(400, Geometry::Visible).bHit);
	TestTrue(TEXT("the invisible block blocks"), AtUnseen.bHit);
	TestTrue(TEXT("the invisible block is named"), MapDoctor::ToUnreal(Probe.Describe(AtUnseen.Object).Name).StartsWith(Unseen->GetActorNameOrLabel()));
	TestFalse(TEXT("nobody sees the invisible block"), Go(-400, Geometry::Visible).bHit);
	TestTrue(TEXT("a capsule in the wall starts inside"), Probe.Sweep({210, 0, 4}, {210, 0, 3}, 34, 176, Geometry::Collision).bStartsInside);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMapDoctorInvisibleWallTest, "Reuse.MapDoctor.FindsAnInvisibleWall",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FMapDoctorInvisibleWallTest::RunTest(const FString& Parameters)
{
	FMapDoctorTestWorld Test;
	Test.AddBlock(FVector(0, 0, -20), FVector(2000, 600, 0));
	Test.AddBlock(FVector(-20, -20, 0), FVector(2020, 0, 300));
	Test.AddBlock(FVector(-20, 600, 0), FVector(2020, 620, 300));
	Test.AddBlock(FVector(-20, 0, 0), FVector(0, 600, 300));
	Test.AddBlock(FVector(2000, 0, 0), FVector(2020, 600, 300));

	// A navmesh that knows nothing of the invisible wall.
	const ACharacter& Character = *ACharacter::StaticClass()->GetDefaultObject<ACharacter>();
	reuse::mapdoctor::MapInput Input;
	Input.Character = Input.NavAgent = MapDoctor::ReadBody(Character);
	Input.Nav.push_back({{{35, 35, 0}, {35, 565, 0}, {1965, 565, 0}, {1965, 35, 0}}, {}});
	Input.Spawns.push_back({"Spawn", {200, 300, 0}});
	Input.PlayerStarts.push_back({"Start", {1800, 300, 0}});
	reuse::mapdoctor::Settings Options;
	Options.ViewDistance = 0;

	const reuse::mapdoctor::Survey Clean = Examine(FMapDoctorProbe(*Test.World, Test.Capsule()), Input, Options);
	TestTrue(TEXT("the empty room was examined"), Clean.bComplete);
	TestEqual(TEXT("findings in the empty room"), static_cast<int32>(Clean.Findings.size()), 0);

	Test.AddInvisibleBlock(FVector(1000, 0, 0), FVector(1020, 600, 300));
	const reuse::mapdoctor::Survey Blocked = Examine(FMapDoctorProbe(*Test.World, Test.Capsule()), Input, Options);
	if (TestEqual(TEXT("findings with the wall"), static_cast<int32>(Blocked.Findings.size()), 1))
	{
		TestTrue(TEXT("the cause"), Blocked.Findings[0].Why == Cause::InvisibleWall);
		TestEqual(TEXT("the place"), Blocked.Findings[0].Position.X, 1010.0, 60.0);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMapDoctorReportTest, "Reuse.MapDoctor.ReportsSurviveTheirFile",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FMapDoctorReportTest::RunTest(const FString& Parameters)
{
	reuse::mapdoctor::Survey Survey;
	Survey.bComplete = true;
	Survey.Notes = {"a \"note\""};
	reuse::mapdoctor::Finding Finding;
	Finding.Id = "ledge-too-high@1,2,3";
	Finding.Why = Cause::LedgeTooHigh;
	Finding.Level = reuse::mapdoctor::Severity::Critical;
	Finding.Position = {100, 200, 300};
	Finding.Object = "T\xC3\xBCr";
	Finding.Evidence = {"one", "two"};
	Finding.Fix = "Lower it.";
	Finding.RouteShare = 0.25;
	Finding.WalkersStuck = 3;
	Survey.Findings.push_back(Finding);
	reuse::mapdoctor::ReportInfo Info;
	Info.Map = "/Game/Maps/Barn";

	const FString File = FPaths::ProjectSavedDir() / TEXT("MapDoctorTest.json");
	TestTrue(TEXT("saved"), MapDoctor::SaveReport(File, Survey, Info));
	FMapDoctorReport Report;
	if (TestTrue(TEXT("loaded"), MapDoctor::LoadReport(File, Report)) && TestEqual(TEXT("findings"), Report.Findings.Num(), 1))
	{
		const FMapDoctorFinding& One = Report.Findings[0];
		TestTrue(TEXT("map"), Report.Map == TEXT("/Game/Maps/Barn"));
		TestTrue(TEXT("complete and failed"), Report.bComplete && !Report.bPassed);
		TestTrue(TEXT("note"), Report.Notes.Num() == 1 && Report.Notes[0] == TEXT("a \"note\""));
		TestTrue(TEXT("id"), One.Id == TEXT("ledge-too-high@1,2,3"));
		TestTrue(TEXT("cause"), One.Cause == TEXT("ledge-too-high"));
		TestTrue(TEXT("severity"), One.Severity == EMapDoctorSeverity::Critical);
		TestTrue(TEXT("position"), One.Position.Equals(FVector(100, 200, 300), 0.01));
		TestTrue(TEXT("object"), One.Object == FString(TEXT("T")) + FString::Chr(TCHAR(0xFC)) + TEXT("r"));
		TestEqual(TEXT("evidence"), One.Evidence.Num(), 2);
		TestTrue(TEXT("fix"), One.Fix == TEXT("Lower it."));
		TestEqual(TEXT("route share"), static_cast<double>(One.RouteShare), 0.25, 0.001);
		TestEqual(TEXT("walkers"), One.WalkersStuck, 3);

		TestEqual(TEXT("nothing is fixed"), static_cast<int32>(Compare(Survey, MapDoctor::KnownFindings(Report)).size()), 0);
		TestTrue(TEXT("the finding is known"), Survey.Findings[0].Status == reuse::mapdoctor::Change::Unchanged);
	}
	IFileManager::Get().Delete(*File);
	IFileManager::Get().Delete(*(FPaths::ProjectSavedDir() / TEXT("MapDoctorTest.md")));
	TestFalse(TEXT("a missing file is no report"), MapDoctor::LoadReport(File, Report));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMapDoctorNoNavmeshTest, "Reuse.MapDoctor.MapWithoutNavmeshFails",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FMapDoctorNoNavmeshTest::RunTest(const FString& Parameters)
{
	FMapDoctorTestWorld Test;
	Test.AddBlock(FVector(0, 0, -20), FVector(2000, 600, 0));
	AActor* Door = Test.AddInvisibleBlock(FVector(1000, 0, 0), FVector(1020, 600, 300));
	Door->Tags.Add(GetDefault<UMapDoctorSettings>()->OpenTag);
	UMapDoctorSubsystem* Doctor = Test.World->GetSubsystem<UMapDoctorSubsystem>();
	if (!TestNotNull(TEXT("subsystem"), Doctor))
	{
		return false;
	}
	TestTrue(TEXT("started"), Doctor->StartRun());
	TestFalse(TEXT("only one run at a time"), Doctor->StartRun());
	Doctor->Tick(0.1f);
	TestFalse(TEXT("the door is open"), Door->GetActorEnableCollision());
	for (int32 Step = 0; Step < 100 && Doctor->IsRunning(); ++Step)
	{
		Doctor->Tick(0.1f);
	}
	TestFalse(TEXT("finished"), Doctor->IsRunning());
	TestTrue(TEXT("the door is closed again"), Door->GetActorEnableCollision());
	FMapDoctorReport Report;
	if (TestTrue(TEXT("report"), Doctor->GetReport(Report)))
	{
		TestFalse(TEXT("nothing was examined"), Report.bComplete);
		TestFalse(TEXT("so the map did not pass"), Report.bPassed);
		TestTrue(TEXT("and the report says why"), Report.Notes.Num() > 0);
		IFileManager::Get().Delete(*Report.File);
		IFileManager::Get().Delete(*Report.File.Replace(TEXT(".json"), TEXT(".md")));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMapDoctorWalkersTest, "Reuse.MapDoctor.WalkersUseTheirBodyOnlyAndGiveUp",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FMapDoctorWalkersTest::RunTest(const FString& Parameters)
{
	FMapDoctorTestWorld Test;
	Test.AddBlock(FVector(0, 0, -20), FVector(2000, 600, 0));
	UClass& Class = *AMapDoctorTestEnemy::StaticClass();
	reuse::mapdoctor::Survey Survey;
	Survey.Character = MapDoctor::ReadBody(*Class.GetDefaultObject<ACharacter>());
	Survey.Routes.push_back({-1, {100, 300, 0}, {1900, 300, 0}, 1800});

	FMapDoctorWalkers Walkers;
	TestEqual(TEXT("one walker per route"), Walkers.Start(*Test.World, Class, Survey, {}), 1);
	int32 Found = 0;
	for (TActorIterator<ACharacter> It(Test.World); It; ++It)
	{
		++Found;
		TestTrue(TEXT("a plain controller moves it"), It->GetController() && It->GetController()->GetClass() == AAIController::StaticClass());
		TestNull(TEXT("components of the enemy that move it are left out"), It->FindComponentByClass<UBoxComponent>());
		const UCapsuleComponent& Capsule = *It->GetCapsuleComponent();
		TestEqual(TEXT("radius"), Capsule.GetScaledCapsuleRadius(), 50.f, 0.01f);
		TestEqual(TEXT("half height"), Capsule.GetScaledCapsuleHalfHeight(), 110.f, 0.01f);
		TestTrue(TEXT("collision"), Capsule.GetCollisionObjectType() == ECC_Vehicle && Capsule.GetCollisionResponseToChannel(ECC_Camera) == ECR_Overlap);
		TestTrue(TEXT("walkers do not block each other"), Capsule.GetCollisionResponseToChannel(ECC_Vehicle) == ECR_Ignore);
		TestEqual(TEXT("step height"), It->GetCharacterMovement()->MaxStepHeight, 30.f);
		TestEqual(TEXT("slope"), It->GetCharacterMovement()->GetWalkableFloorAngle(), 35.f, 0.1f);
		TestEqual(TEXT("speed"), It->GetCharacterMovement()->MaxWalkSpeed, 210.f);
	}
	TestEqual(TEXT("walkers in the world"), Found, 1);
	bool bDone = false;
	for (int32 Step = 0; Step < 600 && !bDone; ++Step)
	{
		Test.World->Tick(LEVELTICK_All, 0.1f);
		bDone = Walkers.Update(*Test.World);
	}
	TestTrue(TEXT("done"), bDone);
	if (TestEqual(TEXT("results"), static_cast<int32>(Walkers.GetResults().size()), 1))
	{
		TestTrue(TEXT("without a navmesh there is no path"), Walkers.GetResults()[0].Result == reuse::mapdoctor::Outcome::NoPath);
	}
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
