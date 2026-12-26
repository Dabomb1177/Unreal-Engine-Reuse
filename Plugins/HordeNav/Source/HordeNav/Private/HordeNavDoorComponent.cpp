#include "HordeNavDoorComponent.h"

#include "GameFramework/Actor.h"
#include "HordeNavSubsystem.h"

UHordeNavDoorComponent::UHordeNavDoorComponent()
{
	InitBoxExtent(FVector(10, 60, 110));
	SetCollisionEnabled(ECollisionEnabled::NoCollision);
	SetGenerateOverlapEvents(false);
	SetCanEverAffectNavigation(false);
}

void UHordeNavDoorComponent::BeginPlay()
{
	Super::BeginPlay();
	UHordeNavSubsystem* Horde = UHordeNavSubsystem::Get(this);
	if (Horde && Horde->IsServer())
	{
		Horde->Doors.Add(this);
		Place(*Horde);
	}
}

void UHordeNavDoorComponent::Place(UHordeNavSubsystem& Horde)
{
	PlacedAt = SeenAt = GetComponentLocation();
	PlacedAlong = GetForwardVector();
	const FVector Extent = GetScaledBoxExtent();
	const FVector Along = GetComponentQuat().RotateVector(Extent.X > Extent.Y ? FVector(Extent.X, 0, 0) : FVector(0, Extent.Y, 0));
	const FVector Floor = GetComponentLocation() - FVector(0, 0, Extent.Z);
	reuse::hordenav::Gate Gate;
	Gate.A = Horde.ToCore(Floor - Along);
	Gate.B = Horde.ToCore(Floor + Along);
	Gate.Height = static_cast<float>(Extent.Z) * 2;
	Gate.Open = bOpen;
	Gate.Penalty = ExtraDistance;
	Horde.Horde.RemoveGate(Handle);
	Handle = Horde.Horde.AddGate(Gate);
}

void UHordeNavDoorComponent::Follow()
{
	const FVector Now = GetComponentLocation();
	const bool bRests = Now.Equals(SeenAt, 1.0);
	SeenAt = Now;
	UHordeNavSubsystem* Horde = UHordeNavSubsystem::Get(this);
	if (Horde && bRests && (!Now.Equals(PlacedAt, 5.0) || !GetForwardVector().Equals(PlacedAlong, 0.05)))
	{
		Place(*Horde);
	}
}

void UHordeNavDoorComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	UHordeNavSubsystem* Horde = UHordeNavSubsystem::Get(this);
	if (Horde && Handle)
	{
		Horde->Horde.RemoveGate(Handle);
	}
	Handle = 0;
	Super::EndPlay(EndPlayReason);
}

void UHordeNavDoorComponent::Update()
{
	UHordeNavSubsystem* Horde = UHordeNavSubsystem::Get(this);
	if (Horde && Handle)
	{
		Horde->Horde.UpdateGate(Handle, bOpen, ExtraDistance);
	}
}

void UHordeNavDoorComponent::SetOpen(bool bNewOpen)
{
	bOpen = bNewOpen;
	Update();
}

void UHordeNavDoorComponent::SetExtraDistance(float NewExtraDistance)
{
	ExtraDistance = NewExtraDistance;
	Update();
}

bool UHordeNavDoorComponent::IsConnected() const
{
	const UHordeNavSubsystem* Horde = UHordeNavSubsystem::Get(this);
	return Horde && Horde->Horde.IsGateConnected(Handle);
}
