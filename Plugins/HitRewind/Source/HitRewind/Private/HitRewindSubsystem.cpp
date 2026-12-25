#include "HitRewindSubsystem.h"

#include <bit>

#include "CollisionQueryParams.h"
#include "CollisionShape.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/HitResult.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Controller.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "HitRewindConvert.h"
#include "HitRewindSettings.h"
#include "HitRewindShooterComponent.h"
#include "HitRewindTargetComponent.h"
#include "Kismet/GameplayStatics.h"
#include "Stats/Stats.h"
#include "UObject/UObjectIterator.h"

using HitRewindConvert::ToCore;
using HitRewindConvert::ToUnreal;

namespace
{
TAutoConsoleVariable<int32> DebugVariable(TEXT("HitRewind.Debug"), 0,
	TEXT("Set on the server: draws the shapes each shot was tested against, in red, on the shooter's screen."), ECVF_Cheat);

void LogReport(const TArray<FString>&, UWorld* World)
{
	if (const UHitRewindSubsystem* Rewind = UHitRewindSubsystem::Get(World))
	{
		UE_LOG(LogTemp, Display, TEXT("%s"), *Rewind->DescribeShooters());
	}
}

FAutoConsoleCommandWithWorldAndArgs ReportCommand(TEXT("HitRewind.Report"), TEXT("On the server: logs one line per shooter."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&LogReport));

/** The world as the judge sees it: pawns and targets do not count, they are tested by their shapes. */
class FWorldTraces final : public reuse::hitrewind::WorldGeometry
{
public:
	FWorldTraces(const UWorld& InWorld, const AActor* InShooter)
		: World(InWorld), Shooter(InShooter), Channel(GetDefault<UHitRewindSettings>()->WorldChannel) {}

	virtual double ClearDistance(const reuse::hitrewind::Vec3& Origin, const reuse::hitrewind::Vec3& Direction,
		double Length, double Radius) const override
	{
		constexpr int32 MostIgnored = 16;
		const FVector From = ToUnreal(Origin);
		const FVector To = From + ToUnreal(Direction) * Length;
		FCollisionQueryParams Params(FName(TEXT("HitRewind")), false, Shooter);
		double Clear = Length;
		for (int32 I = 0; I < MostIgnored; ++I)
		{
			FHitResult Struck;
			const bool bStruck = Radius >= 0.5
				? World.SweepSingleByChannel(Struck, From, To, FQuat::Identity, Channel, FCollisionShape::MakeSphere(float(Radius)), Params)
				: World.LineTraceSingleByChannel(Struck, From, To, Channel, Params);
			if (!bStruck)
			{
				return Length;
			}
			Clear = FMath::Min(double(Struck.Distance), Length);
			const AActor* Actor = Struck.GetActor();
			if (!IsBody(Actor) && !IsBody(Actor ? Struck.GetActor()->GetAttachParentActor() : nullptr))
			{
				return Clear;
			}
			Params.AddIgnoredActor(Actor);
		}
		return Clear; // nothing gets through this many bodies, and there may be a wall behind them
	}

private:
	/** What a body carries is ignored too. A shield that should stop shots needs shapes of its own. */
	bool IsBody(const AActor* Actor) const
	{
		return Actor && (Actor == Shooter || Actor->IsA<APawn>() || Actor->FindComponentByClass<UHitRewindTargetComponent>());
	}

	const UWorld& World;
	const AActor* Shooter;
	ECollisionChannel Channel;
};

/** The shapes of a target as the history wants them. */
std::vector<reuse::hitrewind::ShapeInfo> ToCoreShapes(const TArray<FHitRewindShape>& From, double Scale)
{
	std::vector<reuse::hitrewind::ShapeInfo> Shapes;
	for (const FHitRewindShape& Shape : From)
	{
		Shapes.push_back({Shape.Radius * Scale, Shape.DamageScale, 0});
	}
	return Shapes;
}

reuse::hitrewind::Weapon ToCoreWeapon(const FHitRewindWeapon& From)
{
	reuse::hitrewind::Weapon W;
	W.Kind = reuse::hitrewind::WeaponKind(From.Kind);
	W.Interval = From.FireInterval;
	W.Range = From.Range;
	W.Radius = From.Radius;
	W.Pellets = From.Pellets;
	W.SpreadDegrees = From.SpreadDegrees;
	W.MostTargets = From.MaxTargets;
	W.PierceScale = From.PierceDamageScale;
	W.ArcDegrees = From.ArcDegrees;
	W.TiltDegrees = From.TiltDegrees;
	W.SwingSeconds = From.SwingSeconds;
	W.Speed = From.ProjectileSpeed;
	W.Gravity = From.ProjectileGravity;
	return W;
}

static_assert(uint8(EHitRewindVerdict::OriginBlocked) + 1 == reuse::hitrewind::VerdictCount);
static_assert(uint8(EHitRewindWeaponKind::Projectile) == uint8(reuse::hitrewind::WeaponKind::Projectile));
}

UHitRewindSubsystem* UHitRewindSubsystem::Get(const UObject* WorldContext)
{
	const UWorld* World = WorldContext ? WorldContext->GetWorld() : nullptr;
	return World ? World->GetSubsystem<UHitRewindSubsystem>() : nullptr;
}

bool UHitRewindSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

void UHitRewindSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	const UHitRewindSettings* Settings = GetDefault<UHitRewindSettings>();
	reuse::hitrewind::Rules Rules;
	Rules.MostRewind = Settings->MaxRewindSeconds;
	Rules.InterpolationDelay = Settings->InterpolationDelaySeconds;
	Rules.ClaimTolerance = Settings->SeenHitToleranceCm;
	Rules.OriginTolerance = Settings->OriginToleranceCm;
	Rules.MostCatchUp = Settings->MaxProjectileCatchUpSeconds;
	Judge = reuse::hitrewind::ShotJudge(Rules);

	constexpr double LongestSwing = 0.3;
	reuse::hitrewind::HistoryConfig Config;
	Config.KeepSeconds = Judge.GetRules().MostRewind + LongestSwing;
	Config.SamplesPerSecond = Settings->PoseSamplesPerSecond;
	History = reuse::hitrewind::PoseHistory(Config);
	PoseInterval = 1.f / FMath::Clamp(Settings->PoseSamplesPerSecond, 5.f, 120.f);
}

TStatId UHitRewindSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UHitRewindSubsystem, STATGROUP_Tickables);
}

double UHitRewindSubsystem::Now() const
{
	return GetWorld()->GetTimeSeconds();
}

bool UHitRewindSubsystem::IsServer() const
{
	return GetWorld()->GetNetMode() != NM_Client;
}

bool UHitRewindSubsystem::IsRecording() const
{
	const ENetMode Mode = GetWorld()->GetNetMode();
	return bAlwaysRecord || Mode == NM_DedicatedServer || Mode == NM_ListenServer;
}

void UHitRewindSubsystem::AddTarget(UHitRewindTargetComponent& Target)
{
	Target.Handle = History.Add(ToCoreShapes(Target.ActiveShapes, Target.GetScale()));
	if (!Target.Handle.IsSet())
	{
		UE_LOG(LogTemp, Error, TEXT("HitRewind: too many targets; %s cannot be hit."), *Target.GetOwner()->GetName());
		return;
	}
	const int32 Slot = int32(Target.Handle.Slot);
	if (Slot >= TargetOfSlot.Num())
	{
		TargetOfSlot.SetNum(Slot + 1);
	}
	TargetOfSlot[Slot] = &Target;
	Target.NextBones = Now() + PoseInterval * (Slot % 4) / 4; // spread the work over the ticks
	Target.Record(History, Now(), true);
	if (IsRecording())
	{
		// Until the next review, wherever it is. Otherwise it would stand far away in its reference pose.
		Target.SetAnimatedOnServer(Target.bAnimateOnServer);
	}
}

bool UHitRewindSubsystem::ReshapeTarget(UHitRewindTargetComponent& Target)
{
	return History.SetShapes(Target.Handle, ToCoreShapes(Target.ActiveShapes, Target.GetScale()), Target.Lines);
}

void UHitRewindSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	const double Time = Now();
	if (IsRecording() || !Flights.IsEmpty())
	{
		SampleAll(Time, DeltaTime);
	}
	if (Time >= NextReview)
	{
		NextReview = Time + 0.5;
		AdoptTravellers();
		if (IsRecording())
		{
			ReviewTargets();
		}
	}
	for (int32 I = 0; I < Shooters.Num(); ++I)
	{
		if (UHitRewindShooterComponent* Shooter = Shooters[I].Get())
		{
			Shooter->Update(Time);
		}
	}
	AdvanceFlights(Time);
	History.Expire(Time);
}

void UHitRewindSubsystem::AdoptTravellers()
{
	const auto Adopt = [this](auto* Component)
	{
		if (Component->GetWorld() == GetWorld() && Component->HasBegunPlay() && Component->Home.Get() != this)
		{
			Component->Join(*this);
		}
	};
	for (TObjectIterator<UHitRewindShooterComponent> It; It; ++It)
	{
		Adopt(*It);
	}
	for (TObjectIterator<UHitRewindTargetComponent> It; It; ++It)
	{
		Adopt(*It);
	}
}

void UHitRewindSubsystem::SampleAll(double Time, float DeltaTime)
{
	for (const TWeakObjectPtr<UHitRewindTargetComponent>& Weak : Targets)
	{
		if (UHitRewindTargetComponent* Target = Weak.Get())
		{
			const bool bBones = Time + DeltaTime / 2 >= Target->NextBones; // the nearest tick, early or late
			if (bBones)
			{
				Target->NextBones = FMath::Max(Target->NextBones + PoseInterval, Time);
			}
			Target->Record(History, Time, bBones);
		}
	}
}

void UHitRewindSubsystem::SampleFor(const FHitRewindWeapon& Weapon, const FVector& Origin, const FVector& Direction)
{
	const double Time = Now();
	const bool bMelee = Weapon.Kind == EHitRewindWeaponKind::Melee;
	const double Cone = FMath::DegreesToRadians(FMath::Clamp(double(Weapon.SpreadDegrees), 0.0, 80.0) + 1);
	const double Widening = FMath::Sin(Cone) / FMath::Cos(Cone);
	for (const TWeakObjectPtr<UHitRewindTargetComponent>& Weak : Targets)
	{
		UHitRewindTargetComponent* Target = Weak.Get();
		if (!Target)
		{
			continue;
		}
		bool bNear = true;
		if (Target->Mesh)
		{
			const FVector To = Target->Mesh->Bounds.Origin - Origin;
			const double Along = FMath::Clamp(To | Direction, 0.0, double(Weapon.Range));
			const double Reach = Target->Mesh->Bounds.SphereRadius + Weapon.Radius + (bMelee ? double(Weapon.Range) : Along * Widening);
			bNear = (bMelee ? To : To - Direction * Along).Size() <= Reach;
		}
		Target->Record(History, Time, bNear);
	}
}

void UHitRewindSubsystem::ReviewTargets()
{
	const double Within = GetDefault<UHitRewindSettings>()->AnimateWithinCm;
	constexpr double CosineOfAim = 0.996; // 5 degrees to every side
	TArray<TPair<FVector, FVector>> Viewers; // eyes and direction
	for (const TWeakObjectPtr<UHitRewindShooterComponent>& Weak : Shooters)
	{
		// Only players: a horde that bites with this component must not animate itself.
		const UHitRewindShooterComponent* Shooter = Weak.Get();
		if (Shooter && Cast<APlayerController>(Shooter->FindController()))
		{
			FVector Eyes;
			FRotator View;
			Shooter->FindBody()->GetActorEyesViewPoint(Eyes, View);
			Viewers.Emplace(Eyes, View.Vector());
		}
	}
	for (const TWeakObjectPtr<UHitRewindTargetComponent>& Weak : Targets)
	{
		if (UHitRewindTargetComponent* Target = Weak.Get())
		{
			const FVector Here = Target->GetRoot().GetLocation();
			const bool bMatters = Viewers.ContainsByPredicate([&](const TPair<FVector, FVector>& Viewer)
			{
				const FVector To = Here - Viewer.Key;
				return To.Size() < Within || (To | Viewer.Value) > To.Size() * CosineOfAim;
			});
			Target->SetAnimatedOnServer(bMatters && Target->bAnimateOnServer && Target->bHittable);
		}
	}
}

reuse::hitrewind::Friends UHitRewindSubsystem::SparedBy(const UHitRewindShooterComponent& By) const
{
	const UHitRewindTargetComponent* Self = By.FindBody()->FindComponentByClass<UHitRewindTargetComponent>();
	return {Self ? Self->Handle : reuse::hitrewind::TargetHandle{}, By.Team};
}

void UHitRewindSubsystem::Convert(const std::vector<reuse::hitrewind::ShotHit>& From, float Damage,
	TArray<FHitRewindHit>& OutHits, TArray<FVector>* OutDirections) const
{
	for (const reuse::hitrewind::ShotHit& Hit : From)
	{
		const int32 Slot = int32(Hit.Target.Slot);
		const UHitRewindTargetComponent* Target = TargetOfSlot.IsValidIndex(Slot) ? TargetOfSlot[Slot].Get() : nullptr;
		if (!Target || !Target->ActiveShapes.IsValidIndex(Hit.Shape))
		{
			continue; // its actor is gone
		}
		const FHitRewindShape& Shape = Target->ActiveShapes[Hit.Shape];
		FHitRewindHit& Out = OutHits.AddDefaulted_GetRef();
		Out.Target = Target->GetOwner();
		Out.Zone = Shape.Zone;
		Out.Bone = Shape.Bone;
		Out.Damage = Hit.Outcome == reuse::hitrewind::HitOutcome::Damage ? float(Damage * Hit.Scale) : 0.f;
		Out.Pellets = std::popcount(Hit.Pellets);
		reuse::hitrewind::Transform Then;
		reuse::hitrewind::Vec3 Point = Hit.Point;
		if (History.RootAt(Hit.Target, Hit.Time, Then))
		{
			Point = ToCore(Target->GetRoot()).ToWorld(Then.ToLocal(Hit.Point));
		}
		Out.Point = ToUnreal(Point);
		Out.Normal = ToUnreal(Hit.Normal);
		if (OutDirections)
		{
			OutDirections->Add(ToUnreal(Hit.Direction));
		}
	}
}

void UHitRewindSubsystem::Predict(UHitRewindShooterComponent& By, const FHitRewindWeapon& Weapon,
	FHitRewindRequest& Request, TArray<FHitRewindHit>& OutHits)
{
	if (!IsRecording())
	{
		SampleFor(Weapon, Request.Origin, Request.Direction);
	}
	reuse::hitrewind::Weapon Core = ToCoreWeapon(Weapon);
	Core.SwingSeconds = 0; // only the present is known here
	reuse::hitrewind::ShotRequest Shot;
	Shot.Sequence = uint32(Request.Number);
	Shot.Origin = ToCore(Request.Origin);
	Shot.Direction = ToCore(Request.Direction);
	By.Predictor.Spared = SparedBy(By);
	const FWorldTraces World(*GetWorld(), By.FindBody());
	const reuse::hitrewind::Claim Seen = By.Predictor.Predict(Judge, Core, Shot, Now(), History, World, Scratch);
	Convert(Scratch.Hits, Weapon.Damage, OutHits, nullptr);
	if (Seen.Target.IsSet())
	{
		if (const UHitRewindTargetComponent* Target = TargetOfSlot[int32(Seen.Target.Slot)].Get())
		{
			Request.SeenTarget = Target->GetOwner();
			Request.SeenRoot = ToUnreal(Seen.Root);
			Request.SeenShape = Seen.Shape;
			Request.SeenPellets = int32(Seen.Pellets);
		}
	}
}

FVector UHitRewindSubsystem::FindAimPoint(UHitRewindShooterComponent& By, const FHitRewindWeapon& Weapon,
	const FVector& From, const FVector& Direction)
{
	if (!IsRecording())
	{
		SampleFor(Weapon, From, Direction);
	}
	const FWorldTraces World(*GetWorld(), By.FindBody());
	double Nearest = World.ClearDistance(ToCore(From), ToCore(Direction), Weapon.Range, 0);
	ScratchHits.clear();
	History.TraceRay(Now(), ToCore(From), ToCore(Direction), Nearest, 0, {}, ScratchHits);
	const reuse::hitrewind::TargetHandle Self = SparedBy(By).Self;
	for (const reuse::hitrewind::Hit& Hit : ScratchHits)
	{
		Nearest = Hit.Target == Self ? Nearest : FMath::Min(Nearest, Hit.Distance);
	}
	return From + Direction * Nearest;
}

void UHitRewindSubsystem::JudgeShot(UHitRewindShooterComponent& By, const FHitRewindRequest& Request, bool bLocal)
{
	FHitRewindResult Result;
	Result.Number = Request.Number;
	Result.Weapon = Request.Weapon;
	if (!By.Weapons.IsValidIndex(Request.Weapon))
	{
		By.ClientResult(Result); // Malformed. Only remote players get here: Fire checks the index.
		return;
	}
	const FHitRewindWeapon Weapon = By.Weapons[Request.Weapon];
	By.AddMissingAmmo();
	const double Time = Now();
	AActor* Body = By.FindBody();

	reuse::hitrewind::ShotRequest Shot;
	Shot.Sequence = uint32(Request.Number);
	Shot.WeaponIndex = Request.Weapon;
	Shot.Origin = ToCore(Request.Origin);
	Shot.Direction = ToCore(Request.Direction);
	Shot.ViewTime = Request.ViewTime;
	const UHitRewindTargetComponent* Seen = IsValid(Request.SeenTarget) ? Request.SeenTarget->FindComponentByClass<UHitRewindTargetComponent>() : nullptr;
	if (Seen)
	{
		Shot.Seen = {Seen->Handle, Request.SeenShape, uint32(Request.SeenPellets), ToCore(Request.SeenRoot)};
	}
	By.Shooter.bLocal = bLocal;
	By.Shooter.bMayFire = By.MayFire();
	By.Shooter.Spared = SparedBy(By);
	if (bLocal)
	{
		By.Shooter.RecordOrigin(Time, Shot.Origin);
	}

	reuse::hitrewind::Weapon Core = ToCoreWeapon(Weapon);
	if (!IsRecording())
	{
		Core.SwingSeconds = 0; // single player: only the present is known
	}
	const FWorldTraces World(*GetWorld(), Body);
	Judge.Judge(By.Shooter, Core, Shot, Time, History, World, Scratch);
	By.PublishState();

	Result.Verdict = EHitRewindVerdict(Scratch.Decision);
	Result.RewoundSeconds = float(Time - Scratch.Time);
	Result.bFinal = !Scratch.Flight.bFlying;
	Result.End = ToUnreal(Scratch.Flight.Position);
	TArray<FVector> Directions;
	Convert(Scratch.Hits, Weapon.Damage, Result.Hits, &Directions);
	if (Scratch.Flight.bFlying)
	{
		FHitRewindFlight& Flight = Flights.AddDefaulted_GetRef();
		Flight.Weapon = Weapon;
		Flight.Core = Scratch.Flight;
		Flight.By = &By;
		Flight.Instigator = By.FindController();
		Flight.Body = Body;
		Flight.Number = Request.Number;
		Flight.WeaponIndex = Request.Weapon;
		Flight.bDealsDamage = By.bApplyDamage;
	}
	if (!bLocal && Result.Verdict == EHitRewindVerdict::Accepted && DebugVariable.GetValueOnGameThread() != 0)
	{
		SendDebug(By, Request, Scratch.Time);
	}

	// Everything needed is copied by now: damage and events run game code, which may fire, kill and
	// destroy whatever it likes.
	const bool bApplyDamage = By.bApplyDamage;
	AController* Instigator = By.FindController();
	if (Result.Verdict == EHitRewindVerdict::Accepted)
	{
		const bool bFlies = Weapon.Kind == EHitRewindWeaponKind::Projectile;
		By.MulticastShot(Request.Weapon, Request.Origin, Request.Direction, bFlies ? FMath::Min(Result.RewoundSeconds, float(Judge.GetRules().MostCatchUp)) : 0.f);
	}
	if (By.IsRemotePlayer())
	{
		By.ClientResult(Result);
	}
	By.OnShotResult.Broadcast(Result);
	if (bApplyDamage)
	{
		Deal(Weapon, Result.Hits, Directions, Instigator, Body);
	}
}

void UHitRewindSubsystem::Deal(const FHitRewindWeapon& Weapon, const TArray<FHitRewindHit>& Hits,
	const TArray<FVector>& Directions, AController* Instigator, AActor* Causer)
{
	for (int32 I = 0; I < Hits.Num(); ++I)
	{
		const FHitRewindHit& Hit = Hits[I];
		if (Hit.Damage > 0 && IsValid(Hit.Target))
		{
			FHitResult Info(Hit.Target, Hit.Target->FindComponentByClass<USkeletalMeshComponent>(), Hit.Point, Hit.Normal);
			Info.BoneName = Hit.Bone;
			Info.bBlockingHit = true;
			UGameplayStatics::ApplyPointDamage(Hit.Target, Hit.Damage, Directions[I], Info,
				IsValid(Instigator) ? Instigator : nullptr, IsValid(Causer) ? Causer : nullptr, Weapon.DamageType);
		}
	}
}

void UHitRewindSubsystem::AdvanceFlights(double Time)
{
	TArray<FHitRewindFlight> Current;
	Swap(Current, Flights); // damage may fire new ones
	for (FHitRewindFlight& Flight : Current)
	{
		Scratch.Hits.clear();
		const FWorldTraces World(*GetWorld(), Flight.Body.Get());
		Judge.Advance(Flight.Core, Time, History, World, Scratch.Hits);

		FHitRewindResult Result;
		Result.Number = Flight.Number;
		Result.Weapon = Flight.WeaponIndex;
		Result.Verdict = EHitRewindVerdict::Accepted;
		Result.bFinal = !Flight.Core.bFlying;
		Result.End = ToUnreal(Flight.Core.Position);
		TArray<FVector> Directions;
		Convert(Scratch.Hits, Flight.Weapon.Damage, Result.Hits, &Directions);
		if (!Result.bFinal)
		{
			Flights.Add(Flight);
		}
		if (UHitRewindShooterComponent* By = Flight.By.Get(); By && (Result.bFinal || !Result.Hits.IsEmpty()))
		{
			if (By->IsRemotePlayer())
			{
				By->ClientResult(Result);
			}
			By->OnShotResult.Broadcast(Result);
		}
		if (Flight.bDealsDamage)
		{
			Deal(Flight.Weapon, Result.Hits, Directions, Flight.Instigator.Get(), Flight.Body.Get());
		}
	}
}

void UHitRewindSubsystem::SendDebug(UHitRewindShooterComponent& By, const FHitRewindRequest& Request, double Time)
{
	constexpr int32 MostShapesSent = 40;
	TArray<FHitRewindDebugShape> Tested;
	std::vector<reuse::hitrewind::Capsule> Shapes;
	ScratchHits.clear();
	History.TraceRay(Time, ToCore(Request.Origin), ToCore(Request.Direction), 1e6, 30, {}, ScratchHits);
	for (const reuse::hitrewind::Hit& Near : ScratchHits)
	{
		History.ShapesAt(Near.Target, Time, Shapes);
		for (const reuse::hitrewind::Capsule& Shape : Shapes)
		{
			if (Tested.Num() < MostShapesSent)
			{
				FHitRewindDebugShape& Out = Tested.AddDefaulted_GetRef();
				Out.Start = ToUnreal(Shape.Line.A);
				Out.End = ToUnreal(Shape.Line.B);
				Out.Radius = float(Shape.Radius);
			}
		}
	}
	const FVector End = Request.Origin + Request.Direction * By.Weapons[Request.Weapon].Range;
	By.ClientDebug(Tested, Request.Origin, End);
}

FString UHitRewindSubsystem::DescribeShooters() const
{
	FString Text = FString::Printf(TEXT("HitRewind: %d targets, %d kB of history, %d projectiles"), int32(History.Num()),
		int32(History.MemoryBytes() / 1024), Flights.Num());
	for (const TWeakObjectPtr<UHitRewindShooterComponent>& Weak : Shooters)
	{
		if (const UHitRewindShooterComponent* Shooter = Weak.Get())
		{
			const FHitRewindReport R = Shooter->GetReport();
			Text += FString::Printf(TEXT("\n  %s: %d shots, %.0f%% refused, %.0f%% hit, %.0f%% of hits on weak spots, round trip %.0f ms, rewound %.0f ms, correction %.0f ms, shifted time %.0f%%%s%s%s%s"),
				*Shooter->FindBody()->GetName(), R.Shots, R.RefusedRate * 100, R.HitRate * 100, R.WeakSpotRate * 100,
				R.RoundTripSeconds * 1000, R.AverageRewindSeconds * 1000, R.AverageTimeCorrectionSeconds * 1000, R.ShiftedTimeRate * 100,
				R.bManyRefused ? TEXT(" MANY-REFUSED") : TEXT(""), R.bShiftsTime ? TEXT(" SHIFTS-TIME") : TEXT(""),
				R.bNeverMisses ? TEXT(" NEVER-MISSES") : TEXT(""), R.bOnlyWeakSpots ? TEXT(" ONLY-WEAK-SPOTS") : TEXT(""));
		}
	}
	return Text;
}
