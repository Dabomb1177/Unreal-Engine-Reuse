#include "HordeNavLinkComponent.h"

#include "GameFramework/Actor.h"
#include "HordeNavSubsystem.h"

UHordeNavLinkComponent::UHordeNavLinkComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
}

void UHordeNavLinkComponent::BeginPlay()
{
	Super::BeginPlay();
	UHordeNavSubsystem* Horde = UHordeNavSubsystem::Get(this);
	if (Horde && Horde->IsServer())
	{
		Place(*Horde);
	}
}

void UHordeNavLinkComponent::Place(UHordeNavSubsystem& Horde)
{
	PlacedAt = SeenAt = GetComponentLocation();
	PlacedEnd = GetComponentTransform().TransformPosition(End);
	reuse::hordenav::Crossing Way;
	Way.From = Horde.ToCore(PlacedAt);
	Way.To = Horde.ToCore(PlacedEnd);
	Way.Kind = Kind == EHordeNavCrossing::Drop ? reuse::hordenav::LinkKind::Drop
		: Kind == EHordeNavCrossing::Vault ? reuse::hordenav::LinkKind::Vault : reuse::hordenav::LinkKind::Window;
	Way.TwoWay = bTwoWay;
	Way.Open = bOpen;
	Way.Penalty = ExtraDistance;
	Way.MaxUsers = MaxUsers;
	Way.MaxRadius = MaxRadius;
	Horde.Horde.RemoveCrossing(Handle);
	Horde.Links.Remove(Handle);
	Handle = Horde.Horde.AddCrossing(Way);
	Horde.Links.Add(Handle, this);
}

void UHordeNavLinkComponent::Follow()
{
	const FVector Now = GetComponentLocation();
	const bool bRests = Now.Equals(SeenAt, 1.0);
	SeenAt = Now;
	UHordeNavSubsystem* Horde = UHordeNavSubsystem::Get(this);
	if (Horde && bRests && (!Now.Equals(PlacedAt, 5.0) || !GetComponentTransform().TransformPosition(End).Equals(PlacedEnd, 5.0)))
	{
		Place(*Horde);
	}
}

void UHordeNavLinkComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	UHordeNavSubsystem* Horde = UHordeNavSubsystem::Get(this);
	if (Horde && Handle)
	{
		Horde->Horde.RemoveCrossing(Handle);
		Horde->Links.Remove(Handle);
	}
	Handle = 0;
	Super::EndPlay(EndPlayReason);
}

void UHordeNavLinkComponent::Update()
{
	UHordeNavSubsystem* Horde = UHordeNavSubsystem::Get(this);
	if (Horde && Handle)
	{
		Horde->Horde.UpdateCrossing(Handle, bOpen, ExtraDistance);
	}
}

void UHordeNavLinkComponent::SetOpen(bool bNewOpen)
{
	bOpen = bNewOpen;
	Update();
}

void UHordeNavLinkComponent::SetExtraDistance(float NewExtraDistance)
{
	ExtraDistance = NewExtraDistance;
	Update();
}

bool UHordeNavLinkComponent::IsConnected() const
{
	const UHordeNavSubsystem* Horde = UHordeNavSubsystem::Get(this);
	return Horde && Horde->Horde.IsCrossingConnected(Handle);
}
