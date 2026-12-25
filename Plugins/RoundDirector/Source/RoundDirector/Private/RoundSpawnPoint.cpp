#include "RoundSpawnPoint.h"

#include "Components/ArrowComponent.h"
#include "Engine/World.h"
#include "RoundDirectorIds.h"
#include "RoundDirectorSubsystem.h"

void URoundSpawnPointComponent::SetPointEnabled(bool bEnabled)
{
	if (bPointEnabled != bEnabled)
	{
		bPointEnabled = bEnabled;
		RefreshPoint();
	}
}

void URoundSpawnPointComponent::RefreshPoint()
{
	if (URoundDirectorSubsystem* Registry = URoundDirectorSubsystem::Get(this))
	{
		Registry->AddPoint(this);
	}
}

void URoundSpawnPointComponent::OnRegister()
{
	Super::OnRegister();
	PointId = RoundDirectorIds::FromText(UWorld::RemovePIEPrefix(GetPathName()));
	RefreshPoint();
}

void URoundSpawnPointComponent::OnUnregister()
{
	if (URoundDirectorSubsystem* Registry = URoundDirectorSubsystem::Get(this))
	{
		Registry->RemovePoint(this);
	}
	Super::OnUnregister();
}

ARoundSpawnPoint::ARoundSpawnPoint()
{
	SpawnPoint = CreateDefaultSubobject<URoundSpawnPointComponent>(TEXT("SpawnPoint"));
	SetRootComponent(SpawnPoint);
	UArrowComponent* Arrow = CreateDefaultSubobject<UArrowComponent>(TEXT("Arrow")); // Shows the point in the editor.
	Arrow->SetupAttachment(SpawnPoint);
}
