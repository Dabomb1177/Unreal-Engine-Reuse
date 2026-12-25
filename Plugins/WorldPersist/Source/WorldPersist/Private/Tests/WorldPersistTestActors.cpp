#include "WorldPersistTestActors.h"

#include "Components/SceneComponent.h"
#include "WorldPersistComponent.h"

AWorldPersistTestChest::AWorldPersistTestChest()
{
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	Persist = CreateDefaultSubobject<UWorldPersistComponent>(TEXT("Persist"));
}

void AWorldPersistTestChest::GatherPersistentData_Implementation(FWorldPersistData& Data) const
{
	UWorldPersistDataLibrary::SetNumber(Data, TEXT("Custom"), Custom);
	UWorldPersistDataLibrary::SetActor(Data, TEXT("Partner"), Partner);
}

void AWorldPersistTestChest::ApplyPersistentData_Implementation(const FWorldPersistData& Data)
{
	Custom = UWorldPersistDataLibrary::GetNumber(Data, TEXT("Custom"));
}

void AWorldPersistTestChest::AfterPersistentLoad_Implementation()
{
	bLoadFinished = true;
}

AWorldPersistTestPawn::AWorldPersistTestPawn()
{
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	Persist = CreateDefaultSubobject<UWorldPersistComponent>(TEXT("Persist"));
	Persist->Scope = EWorldPersistScope::PlayerInWorld;
	Persist->RejoinRules.Add(TEXT("Gold"), EWorldPersistMergeRule::Add);
}

AWorldPersistTestPlayerState::AWorldPersistTestPlayerState()
{
	Persist = CreateDefaultSubobject<UWorldPersistComponent>(TEXT("Persist"));
	Persist->Scope = EWorldPersistScope::PlayerProfile;
	Persist->RejoinRules.Add(TEXT("Gold"), EWorldPersistMergeRule::Add);
}
