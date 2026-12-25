#include "HitRewindShooterComponent.h"

#include "DrawDebugHelpers.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Controller.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "HitRewindConvert.h"
#include "HitRewindSettings.h"
#include "HitRewindSubsystem.h"
#include "Misc/Guid.h"
#include "Net/UnrealNetwork.h"

using HitRewindConvert::ToCore;
using HitRewindConvert::ToUnreal;

namespace
{
constexpr double SecondsBetweenStamps = 0.25;
constexpr int32 MostWeapons = 255;
}

UHitRewindShooterComponent::UHitRewindShooterComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
	SetIsReplicatedByDefault(true);
	Weapons.AddDefaulted();
}

void UHitRewindShooterComponent::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME_CONDITION(UHitRewindShooterComponent, State, COND_OwnerOnly);
	DOREPLIFETIME_CONDITION(UHitRewindShooterComponent, bFiringAllowed, COND_OwnerOnly);
	DOREPLIFETIME_CONDITION(UHitRewindShooterComponent, Team, COND_OwnerOnly);
}

void UHitRewindShooterComponent::BeginPlay()
{
	Super::BeginPlay();
	if (GetOwner()->HasAuthority())
	{
		State.SpreadKey = int32(FGuid::NewGuid().A);
		Shooter = reuse::hitrewind::Shooter(uint32(State.SpreadKey));
		AddMissingAmmo();
		for (int32 I = 0; I < State.Ammo.Num(); ++I)
		{
			Shooter.SetAmmo(uint8(I), State.Ammo[I]); // some may have been set before BeginPlay
		}
		PublishState();
	}
	if (UHitRewindSubsystem* Rewind = UHitRewindSubsystem::Get(this))
	{
		Join(*Rewind);
	}
}

void UHitRewindShooterComponent::Join(UHitRewindSubsystem& Rewind)
{
	if (UHitRewindSubsystem* Old = Home.Get())
	{
		Old->Shooters.Remove(this);
	}
	Home = &Rewind;
	Rewind.Shooters.AddUnique(this);
	// Another world may count its time from somewhere else.
	Shooter.Restart();
	Predictor.Restart();
	Clock = {};
	bStampPending = false;
	NextStamp = 0;
}

void UHitRewindShooterComponent::EndPlay(const EEndPlayReason::Type Reason)
{
	if (UHitRewindSubsystem* Rewind = Home.Get())
	{
		Rewind->Shooters.Remove(this);
	}
	Home = nullptr;
	Super::EndPlay(Reason);
}

AController* UHitRewindShooterComponent::FindController() const
{
	for (AActor* At = GetOwner(); At; At = At->GetOwner())
	{
		if (AController* Controller = Cast<AController>(At))
		{
			return Controller;
		}
		const APawn* Pawn = Cast<APawn>(At);
		if (Pawn && Pawn->GetController())
		{
			return Pawn->GetController();
		}
	}
	return nullptr;
}

AActor* UHitRewindShooterComponent::FindBody() const
{
	for (AActor* At = GetOwner(); At; At = At->GetOwner())
	{
		const AController* Controller = Cast<AController>(At);
		if (Controller && Controller->GetPawn())
		{
			return Controller->GetPawn();
		}
		if (Controller || At->IsA<APawn>())
		{
			return At;
		}
	}
	return GetOwner();
}

bool UHitRewindShooterComponent::MayFire() const
{
	return bFiringAllowed && !FindBody()->IsA<AController>();
}

bool UHitRewindShooterComponent::IsRemotePlayer() const
{
	const APlayerController* Player = Cast<APlayerController>(FindController());
	return Player && !Player->IsLocalController();
}

bool UHitRewindShooterComponent::IsControlledHere() const
{
	if (GetOwner()->HasAuthority())
	{
		return !IsRemotePlayer();
	}
	const AController* Controller = FindController();
	return Controller && Controller->IsLocalController();
}

bool UHitRewindShooterComponent::IsReady(int32 Weapon) const
{
	const UHitRewindSubsystem* Rewind = UHitRewindSubsystem::Get(this);
	return Rewind && HasBegunPlay() && Weapons.IsValidIndex(Weapon) && Weapon < MostWeapons
		&& Predictor.IsReady(Rewind->Now()) && MayFire() && GetAmmo(Weapon) != 0 && IsControlledHere();
}

bool UHitRewindShooterComponent::FireFromView(int32 Weapon)
{
	if (!IsReady(Weapon)) // before looking for the aim point, which is not free
	{
		return false;
	}
	UHitRewindSubsystem* Rewind = UHitRewindSubsystem::Get(this);
	FVector Eyes;
	FRotator View;
	FindBody()->GetActorEyesViewPoint(Eyes, View);
	FVector Direction = View.Vector();
	if (const APlayerController* Player = Cast<APlayerController>(FindController()))
	{
		FVector Camera;
		Player->GetPlayerViewPoint(Camera, View);
		Direction = View.Vector();
		if (FVector::DistSquared(Camera, Eyes) > 1)
		{
			// Skip what is between a camera behind the pawn and the pawn itself.
			const FVector Start = Camera + Direction * FMath::Max((Eyes - Camera) | Direction, 0.0);
			const FVector Aim = Rewind->FindAimPoint(*this, Weapons[Weapon], Start, Direction) - Eyes;
			constexpr double Closest = 50; // aiming at something nearer would turn the shot sideways
			Direction = (Aim | Direction) > Closest ? Aim : Direction;
		}
	}
	return Fire(Weapon, Eyes, Direction);
}

bool UHitRewindShooterComponent::Fire(int32 Weapon, FVector Origin, FVector Direction)
{
	if (!IsReady(Weapon) || !Direction.Normalize())
	{
		return false;
	}
	UHitRewindSubsystem* Rewind = UHitRewindSubsystem::Get(this);
	uint32 Number = 0;
	reuse::hitrewind::Weapon Rate;
	Rate.Interval = Weapons[Weapon].FireInterval;
	if (!Predictor.TryFire(Rewind->Now(), Rate, Number))
	{
		return false;
	}

	FHitRewindRequest Request;
	Request.Number = int32(Number);
	Request.Weapon = uint8(Weapon);
	Request.Origin = Origin;
	Request.Direction = Direction;
	const bool bServer = GetOwner()->HasAuthority();
	if (bServer)
	{
		Request.ViewTime = Rewind->Now();
	}
	else
	{
		Unjudged.Add({Request.Number, Weapon});
		if (Clock.IsReady())
		{
			Request.ViewTime = Clock.NewestSeen(Rewind->Now()) - GetDefault<UHitRewindSettings>()->InterpolationDelaySeconds;
		}
	}

	FHitRewindShot Shot = Describe(Request.Number, Weapon, Origin, Direction, Predictor.SpreadIndex(Number));
	Rewind->Predict(*this, Weapons[Weapon], Request, Shot.Hits);
	if (!bServer)
	{
		ServerFire(Request);
	}
	OnShotFired.Broadcast(Shot);
	if (bServer && IsValid(this))
	{
		Rewind->JudgeShot(*this, Request, true);
	}
	return true;
}

void UHitRewindShooterComponent::ServerFire_Implementation(const FHitRewindRequest& Request)
{
	if (UHitRewindSubsystem* Rewind = UHitRewindSubsystem::Get(this))
	{
		Rewind->JudgeShot(*this, Request, false);
	}
}

void UHitRewindShooterComponent::ClientResult_Implementation(const FHitRewindResult& Result)
{
	if (Result.Verdict != EHitRewindVerdict::Accepted)
	{
		// It cost nothing, and State does not count a shot with a weapon the server does not know.
		Unjudged.RemoveAll([&Result](const FUnjudged& Shot) { return Shot.Number == Result.Number; });
	}
	OnShotResult.Broadcast(Result);
}

void UHitRewindShooterComponent::MulticastShot_Implementation(uint8 Weapon, FVector_NetQuantize10 Origin,
	FVector_NetQuantizeNormal Direction, float CatchUpSeconds)
{
	if (GetNetMode() != NM_DedicatedServer && !IsControlledHere() && Weapons.IsValidIndex(Weapon))
	{
		FHitRewindShot Shot = Describe(0, Weapon, Origin, Direction, uint32(FMath::Rand()));
		Shot.CatchUpSeconds = CatchUpSeconds;
		OnShotFired.Broadcast(Shot);
	}
}

FHitRewindShot UHitRewindShooterComponent::Describe(int32 Number, int32 Weapon, const FVector& Origin,
	const FVector& Direction, uint32 SpreadIndex) const
{
	FHitRewindShot Shot;
	Shot.Number = Number;
	Shot.Weapon = Weapon;
	Shot.Origin = Origin;
	const FHitRewindWeapon& Gun = Weapons[Weapon];
	const int32 Pellets = Gun.Kind == EHitRewindWeaponKind::Bullet ? FMath::Clamp(Gun.Pellets, 1, 32) : 1;
	const float Spread = Gun.Kind == EHitRewindWeaponKind::Melee ? 0.f : Gun.SpreadDegrees;
	for (int32 I = 0; I < Pellets; ++I)
	{
		Shot.Directions.Add(ToUnreal(reuse::hitrewind::SpreadDirection(ToCore(Direction), Spread, Predictor.SpreadKey, SpreadIndex, uint32(I))));
	}
	return Shot;
}

int32 UHitRewindShooterComponent::GetAmmo(int32 Weapon) const
{
	int32 Rounds = State.Ammo.IsValidIndex(Weapon) ? State.Ammo[Weapon]
		: Weapons.IsValidIndex(Weapon)             ? Weapons[Weapon].StartingAmmo
												   : 0;
	for (const FUnjudged& Shot : Unjudged)
	{
		Rounds -= Rounds > 0 && Shot.Weapon == Weapon ? 1 : 0;
	}
	return Rounds;
}

void UHitRewindShooterComponent::SetAmmo(int32 Weapon, int32 Rounds)
{
	const AActor* Owner = GetOwner();
	if (!Owner || !Owner->HasAuthority() || !Weapons.IsValidIndex(Weapon) || Weapon >= MostWeapons)
	{
		return;
	}
	AddMissingAmmo();
	State.Ammo[Weapon] = FMath::Max(Rounds, -1);
	Shooter.SetAmmo(uint8(Weapon), Rounds);
}

void UHitRewindShooterComponent::SetFiringAllowed(bool bAllowed)
{
	const AActor* Owner = GetOwner();
	if (Owner && Owner->HasAuthority())
	{
		bFiringAllowed = bAllowed;
	}
}

void UHitRewindShooterComponent::AddMissingAmmo()
{
	for (int32 I = State.Ammo.Num(); I < FMath::Min(Weapons.Num(), MostWeapons); ++I)
	{
		State.Ammo.Add(FMath::Max(Weapons[I].StartingAmmo, -1));
		Shooter.SetAmmo(uint8(I), State.Ammo[I]);
	}
}

void UHitRewindShooterComponent::PublishState()
{
	for (int32 I = 0; I < State.Ammo.Num(); ++I)
	{
		State.Ammo[I] = Shooter.GetAmmo(uint8(I));
	}
	State.Judged = uint64(Shooter.AcceptedShots()) << 32 | Shooter.LastSequence();
	OnRep_State(); // Unreal calls this on clients only
}

void UHitRewindShooterComponent::OnRep_State()
{
	Predictor.SpreadKey = uint32(State.SpreadKey);
	Predictor.OnServerState(uint32(State.LastNumber()), State.AcceptedShots());
	Unjudged.RemoveAll([this](const FUnjudged& Shot) { return Shot.Number <= State.LastNumber(); });
}

void UHitRewindShooterComponent::Update(double Now)
{
	if (!GetOwner()->HasAuthority())
	{
		if (bStampPending)
		{
			bStampPending = false;
			Clock.AddStamp(PendingStamp, Now);
		}
		return;
	}
	AController* Controller = FindController();
	if (Measured.Get() != Controller)
	{
		// A weapon changed hands, or a pawn its player. The new connection has its own delay.
		Measured = Controller;
		Shooter.Restart();
		NextStamp = 0;
	}
	FVector Eyes;
	FRotator View;
	FindBody()->GetActorEyesViewPoint(Eyes, View);
	Shooter.RecordOrigin(Now, ToCore(Eyes));
	if (Now >= NextStamp && IsRemotePlayer())
	{
		NextStamp = Now + SecondsBetweenStamps;
		ClientStamp(Shooter.Latency.Stamp(Now), Now);
	}
}

void UHitRewindShooterComponent::ClientStamp_Implementation(uint8 Id, double ServerTime)
{
	ServerEcho(Id);
	// Messages are read before the world's time moves on for this frame. What arrives together with
	// them is drawn in this frame, so the stamp is taken in at the end of it.
	PendingStamp = ServerTime;
	bStampPending = true;
}

void UHitRewindShooterComponent::ServerEcho_Implementation(uint8 Id)
{
	if (const UHitRewindSubsystem* Rewind = UHitRewindSubsystem::Get(this))
	{
		Shooter.Latency.Echo(Id, Rewind->Now());
	}
}

FHitRewindReport UHitRewindShooterComponent::GetReport() const
{
	using reuse::hitrewind::ShooterReport;
	const UHitRewindSubsystem* Rewind = UHitRewindSubsystem::Get(this);
	const ShooterReport& From = Shooter.Report;
	FHitRewindReport Report;
	if (!Rewind || From.Shots() <= 0)
	{
		return Report;
	}
	const double Accepted = FMath::Max(From.Accepted(), 1.0);
	const uint32 Flags = From.Flags();
	Report.Shots = FMath::RoundToInt(From.Shots());
	Report.RefusedRate = float(1 - From.Accepted() / From.Shots());
	Report.HitRate = float(From.Hits / Accepted);
	Report.WeakSpotRate = float(From.WeakSpotHits / FMath::Max(From.Hits, 1.0));
	Report.ShiftedTimeRate = float(From.ShiftedTimes / Accepted);
	Report.RoundTripSeconds = float(Shooter.Latency.RoundTrip(Rewind->Now()));
	Report.AverageRewindSeconds = float(From.AverageRewind());
	Report.AverageTimeCorrectionSeconds = float(From.AverageCorrection());
	Report.bManyRefused = (Flags & ShooterReport::ManyRefused) != 0;
	Report.bShiftsTime = (Flags & ShooterReport::ShiftsTime) != 0;
	Report.bNeverMisses = (Flags & ShooterReport::NeverMisses) != 0;
	Report.bOnlyWeakSpots = (Flags & ShooterReport::OnlyWeakSpots) != 0;
	return Report;
}

void UHitRewindShooterComponent::ClientDebug_Implementation(const TArray<FHitRewindDebugShape>& Tested,
	FVector_NetQuantize10 Origin, FVector_NetQuantize10 End)
{
#if ENABLE_DRAW_DEBUG
	constexpr float DebugSeconds = 3.f;
	const UWorld* World = GetWorld();
	DrawDebugLine(World, Origin, End, FColor::Red, false, DebugSeconds);
	for (const FHitRewindDebugShape& Shape : Tested)
	{
		const FVector Half = (Shape.End - Shape.Start) / 2;
		const FVector Axis = Half.GetSafeNormal();
		// The shortest turn from up to the axis; any half turn when it points straight down.
		const reuse::hitrewind::Quat Turn = Axis.Z < -0.9999 ? reuse::hitrewind::Quat{1, 0, 0, 0}
															  : reuse::hitrewind::Normalized(reuse::hitrewind::Quat{-Axis.Y, Axis.X, 0, 1 + Axis.Z});
		DrawDebugCapsule(World, Shape.Start + Half, float(Half.Size()) + Shape.Radius, Shape.Radius,
			FQuat(Turn.X, Turn.Y, Turn.Z, Turn.W), FColor::Red, false, DebugSeconds);
	}
#endif
}
