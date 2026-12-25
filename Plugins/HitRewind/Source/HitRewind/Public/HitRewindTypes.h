#pragma once

#include "CoreMinimal.h"
#include "Engine/NetSerialization.h"
#include "GameFramework/DamageType.h"
#include "Templates/SubclassOf.h"
#include "HitRewindTypes.generated.h"

class AActor;

UENUM(BlueprintType)
enum class EHitRewindWeaponKind : uint8
{
	/** Hits at once. Several pellets make a shotgun. */
	Bullet,
	/** A blade that sweeps an arc in front of the shooter. */
	Melee,
	/** Flies. The server moves it; draw it yourself from OnShotFired. */
	Projectile,
};

/** Must be the same on the server and on clients, so set it in the class or on both. */
USTRUCT(BlueprintType)
struct HITREWIND_API FHitRewindWeapon
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HitRewind")
	EHitRewindWeaponKind Kind = EHitRewindWeaponKind::Bullet;

	/** Per pellet, before the damage scale of the shape that was hit. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HitRewind")
	float Damage = 25.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HitRewind")
	TSubclassOf<UDamageType> DamageType;

	/** Until any weapon of the same component can fire again. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HitRewind", meta = (ClampMin = "0.01", Units = "s"))
	float FireInterval = 0.1f;

	/** For melee, the length of the blade measured from the eyes: 200, not the default. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HitRewind", meta = (ClampMin = "1", Units = "cm"))
	float Range = 20000.f;

	/** Thickness of the bullet, blade or projectile. Walls stop bullets by their centre line. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HitRewind", meta = (ClampMin = "0", Units = "cm"))
	float Radius = 0.f;

	/** -1 = not counted. 0 = the weapon has to be given with SetAmmo before it can fire. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HitRewind", meta = (ClampMin = "-1"))
	int32 StartingAmmo = -1;

	/** How many targets one pellet, swing or projectile can hit, up to 8. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HitRewind", meta = (ClampMin = "1", ClampMax = "8"))
	int32 MaxTargets = 1;

	/** Part of the damage that is left after passing through a target. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HitRewind", meta = (ClampMin = "0", ClampMax = "1"))
	float PierceDamageScale = 0.7f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HitRewind", meta = (ClampMin = "1", ClampMax = "32"))
	int32 Pellets = 1;

	/** Half angle of the cone. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HitRewind", meta = (ClampMin = "0", ClampMax = "89", Units = "deg"))
	float SpreadDegrees = 0.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HitRewind|Melee", meta = (ClampMin = "1", ClampMax = "360", Units = "deg"))
	float ArcDegrees = 90.f;

	/** 0 sweeps from right to left, 90 from top to bottom. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HitRewind|Melee", meta = (Units = "deg"))
	float TiltDegrees = 0.f;

	/** Length of the part of the swing that can hit. Call Fire when that part ends. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HitRewind|Melee", meta = (ClampMin = "0", ClampMax = "0.3", Units = "s"))
	float SwingSeconds = 0.15f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HitRewind|Projectile", meta = (ClampMin = "1", Units = "cm/s"))
	float ProjectileSpeed = 5000.f;

	/** 980 for something thrown, 0 to fly straight. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HitRewind|Projectile")
	float ProjectileGravity = 0.f;
};

/** A sphere or capsule that can be hit, attached to a bone. */
USTRUCT(BlueprintType)
struct HITREWIND_API FHitRewindShape
{
	GENERATED_BODY()

	/** None = the actor's root. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HitRewind")
	FName Bone;

	/** Both ends of the centre line, relative to the bone. The same point twice makes a sphere. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HitRewind")
	FVector Start = FVector::ZeroVector;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HitRewind")
	FVector End = FVector::ZeroVector;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HitRewind", meta = (ClampMin = "0.1", Units = "cm"))
	float Radius = 10.f;

	/** Head, Body and Limb for automatic shapes. Any name you like. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HitRewind")
	FName Zone = TEXT("Body");

	/** Above 1 marks a weak spot. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HitRewind", meta = (ClampMin = "0"))
	float DamageScale = 1.f;
};

/** Why a shot was refused. In the order of Verdict in Core/ShotJudge.h. */
UENUM(BlueprintType)
enum class EHitRewindVerdict : uint8
{
	Accepted,
	Malformed,
	Replayed,
	/** SetFiringAllowed(false). */
	NotAllowed,
	TooFast,
	NoAmmo,
	/** Too far from where the server has the shooter. */
	OriginTooFar,
	/** A wall is between the shooter and the start of the shot. */
	OriginBlocked,
};

/** What one shot did to one target. */
USTRUCT(BlueprintType)
struct HITREWIND_API FHitRewindHit
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "HitRewind")
	TObjectPtr<AActor> Target;

	UPROPERTY(BlueprintReadOnly, Category = "HitRewind")
	FName Zone;

	UPROPERTY(BlueprintReadOnly, Category = "HitRewind")
	FName Bone;

	/** Moved along with the target to where it is now, so effects appear on its body. */
	UPROPERTY(BlueprintReadOnly, Category = "HitRewind")
	FVector Point = FVector::ZeroVector;

	UPROPERTY(BlueprintReadOnly, Category = "HitRewind")
	FVector Normal = FVector::UpVector;

	/** Of all pellets together. 0 when the target had already died or reached cover on the server. */
	UPROPERTY(BlueprintReadOnly, Category = "HitRewind")
	float Damage = 0.f;

	UPROPERTY(BlueprintReadOnly, Category = "HitRewind")
	int32 Pellets = 1;
};

/** For effects: muzzle flash, tracers, blood. */
USTRUCT(BlueprintType)
struct HITREWIND_API FHitRewindShot
{
	GENERATED_BODY()

	/** The result of the shot has the same number. */
	UPROPERTY(BlueprintReadOnly, Category = "HitRewind")
	int32 Number = 0;

	UPROPERTY(BlueprintReadOnly, Category = "HitRewind")
	int32 Weapon = 0;

	UPROPERTY(BlueprintReadOnly, Category = "HitRewind")
	FVector Origin = FVector::ZeroVector;

	/** One per pellet. */
	UPROPERTY(BlueprintReadOnly, Category = "HitRewind")
	TArray<FVector> Directions;

	/** What the shooter sees being hit. Empty on the machines of other players. */
	UPROPERTY(BlueprintReadOnly, Category = "HitRewind")
	TArray<FHitRewindHit> Hits;

	/** A projectile has already flown this long. Start your visual projectile that far along. */
	UPROPERTY(BlueprintReadOnly, Category = "HitRewind")
	float CatchUpSeconds = 0.f;
};

/** The server's decision. */
USTRUCT(BlueprintType)
struct HITREWIND_API FHitRewindResult
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "HitRewind")
	int32 Number = 0;

	UPROPERTY(BlueprintReadOnly, Category = "HitRewind")
	int32 Weapon = 0;

	UPROPERTY(BlueprintReadOnly, Category = "HitRewind")
	EHitRewindVerdict Verdict = EHitRewindVerdict::Malformed;

	UPROPERTY(BlueprintReadOnly, Category = "HitRewind")
	TArray<FHitRewindHit> Hits;

	/** False while a projectile is still flying; more results with this number follow. */
	UPROPERTY(BlueprintReadOnly, Category = "HitRewind")
	bool bFinal = true;

	/** Where a projectile ended. Apply an explosion here, on the server. */
	UPROPERTY(BlueprintReadOnly, Category = "HitRewind")
	FVector End = FVector::ZeroVector;

	/** How far back the server looked. */
	UPROPERTY(BlueprintReadOnly, Category = "HitRewind")
	float RewoundSeconds = 0.f;
};

/** Server only. Facts for a person to look at; the plugin never acts on them. */
USTRUCT(BlueprintType)
struct HITREWIND_API FHitRewindReport
{
	GENERATED_BODY()

	/** Older shots fade away, so this describes the last thousand or two. */
	UPROPERTY(BlueprintReadOnly, Category = "HitRewind")
	int32 Shots = 0;

	UPROPERTY(BlueprintReadOnly, Category = "HitRewind")
	float RefusedRate = 0.f;

	UPROPERTY(BlueprintReadOnly, Category = "HitRewind")
	float HitRate = 0.f;

	/** Part of the hits on shapes with a damage scale above 1. */
	UPROPERTY(BlueprintReadOnly, Category = "HitRewind")
	float WeakSpotRate = 0.f;

	/** Part of the shots that claimed a moment this connection cannot have been showing. */
	UPROPERTY(BlueprintReadOnly, Category = "HitRewind")
	float ShiftedTimeRate = 0.f;

	UPROPERTY(BlueprintReadOnly, Category = "HitRewind")
	float RoundTripSeconds = 0.f;

	UPROPERTY(BlueprintReadOnly, Category = "HitRewind")
	float AverageRewindSeconds = 0.f;

	/** If this stays at -0.03, clients draw 0.03 s later than InterpolationDelaySeconds says: add it. */
	UPROPERTY(BlueprintReadOnly, Category = "HitRewind")
	float AverageTimeCorrectionSeconds = 0.f;

	/** The following are set only when chance is a very unlikely explanation. */
	UPROPERTY(BlueprintReadOnly, Category = "HitRewind")
	bool bManyRefused = false;

	UPROPERTY(BlueprintReadOnly, Category = "HitRewind")
	bool bShiftsTime = false;

	UPROPERTY(BlueprintReadOnly, Category = "HitRewind")
	bool bNeverMisses = false;

	UPROPERTY(BlueprintReadOnly, Category = "HitRewind")
	bool bOnlyWeakSpots = false;
};

/** Client to server: one shot. */
USTRUCT()
struct FHitRewindRequest
{
	GENERATED_BODY()

	UPROPERTY()
	int32 Number = 0;

	UPROPERTY()
	uint8 Weapon = 0;

	UPROPERTY()
	FVector_NetQuantize100 Origin = FVector::ZeroVector;

	UPROPERTY()
	FVector_NetQuantizeNormal Direction = FVector::ForwardVector;

	/** Server time of what was on screen. 0 = not known yet. */
	UPROPERTY()
	double ViewTime = 0;

	/** What the shooter saw being hit, and where it was drawn. Hints, never trusted. */
	UPROPERTY()
	TObjectPtr<AActor> SeenTarget;

	UPROPERTY()
	FVector_NetQuantize10 SeenRoot = FVector::ZeroVector;

	UPROPERTY()
	uint8 SeenShape = 255;

	UPROPERTY()
	int32 SeenPellets = 0;
};

/** Server to the owning client. */
USTRUCT()
struct FHitRewindShooterState
{
	GENERATED_BODY()

	UPROPERTY()
	TArray<int32> Ammo;

	/** The number of the last shot judged, and above it the count of accepted ones. Properties can arrive
	 *  separately; the prediction of spread needs both from the same moment. */
	UPROPERTY()
	uint64 Judged = 0;

	UPROPERTY()
	int32 SpreadKey = 0;

	int32 LastNumber() const { return int32(uint32(Judged)); }
	uint32 AcceptedShots() const { return uint32(Judged >> 32); }
};

/** A capsule the server tested, for debug drawing. */
USTRUCT()
struct FHitRewindDebugShape
{
	GENERATED_BODY()

	UPROPERTY()
	FVector_NetQuantize10 Start = FVector::ZeroVector;

	UPROPERTY()
	FVector_NetQuantize10 End = FVector::ZeroVector;

	UPROPERTY()
	float Radius = 0.f;
};
