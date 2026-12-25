#include "WorldPersistComponent.h"

#include "GameFramework/Actor.h"
#include "Net/UnrealNetwork.h"

UWorldPersistComponent::UWorldPersistComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
	SetIsReplicatedByDefault(true);
}

bool UWorldPersistComponent::SetValue(int32 NewValue)
{
	const AActor* Owner = GetOwner();
	if (!Owner || !Owner->HasAuthority())
	{
		return false;
	}
	if (Rules.Set(NewValue))
	{
		const int32 OldValue = Value;
		Value = Rules.Get();
		OnRep_Value(OldValue); // Unreal calls this on clients only, so the server calls it itself.
	}
	return true;
}

void UWorldPersistComponent::OnRep_Value(int32 OldValue)
{
	OnValueChanged.Broadcast(OldValue, Value);
}

void UWorldPersistComponent::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(UWorldPersistComponent, Value);
}
