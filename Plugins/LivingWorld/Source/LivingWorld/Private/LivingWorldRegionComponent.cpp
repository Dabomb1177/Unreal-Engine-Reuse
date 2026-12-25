#include "LivingWorldRegionComponent.h"

#include "GameFramework/Actor.h"
#include "LivingWorldSubsystem.h"

FString ULivingWorldRegionComponent::GetKey() const { return RegionName.IsEmpty() && GetOwner() ? GetOwner()->GetName() : RegionName; }
FVector ULivingWorldRegionComponent::GetPlaceLocation() const { return GetOwner() ? GetOwner()->GetActorLocation() : FVector::ZeroVector; }

void ULivingWorldRegionComponent::BeginPlay()
{
	Super::BeginPlay();
	if (ULivingWorldSubsystem* Subsystem = ULivingWorldSubsystem::Get(this))
	{
		Subsystem->AddRegionComponent(this);
	}
}

void ULivingWorldRegionComponent::EndPlay(const EEndPlayReason::Type Reason)
{
	if (ULivingWorldSubsystem* Subsystem = ULivingWorldSubsystem::Get(this))
	{
		Subsystem->RemoveRegionComponent(this);
	}
	Super::EndPlay(Reason);
}

void ULivingWorldRegionComponent::SetOwnerFaction(int32 Faction)
{
	if (Faction != OwnerFaction)
	{
		const int32 Old = OwnerFaction;
		OwnerFaction = Faction;
		OnOwnerChanged.Broadcast(Old, Faction);
	}
}
