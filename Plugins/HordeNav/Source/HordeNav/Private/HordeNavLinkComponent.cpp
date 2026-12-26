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
		reuse::hordenav::Crossing Way;
		Way.From = Horde->ToCore(GetComponentLocation());
		Way.To = Horde->ToCore(GetComponentTransform().TransformPosition(End));
		Way.Kind = Kind == EHordeNavCrossing::Drop ? reuse::hordenav::LinkKind::Drop
			: Kind == EHordeNavCrossing::Vault ? reuse::hordenav::LinkKind::Vault : reuse::hordenav::LinkKind::Window;
		Way.TwoWay = bTwoWay;
		Way.Open = bOpen;
		Way.Penalty = ExtraDistance;
		Way.MaxUsers = MaxUsers;
		Way.MaxRadius = MaxRadius;
		Handle = Horde->Horde.AddCrossing(Way);
		Horde->Links.Add(Handle, this);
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
