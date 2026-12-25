#include "BlackBoxClock.h"

#include "BlackBoxSubsystem.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Net/UnrealNetwork.h"

ABlackBoxClock::ABlackBoxClock()
{
	bReplicates = true;
	bAlwaysRelevant = true;
	SetNetUpdateFrequency(1);
}

void ABlackBoxClock::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(ABlackBoxClock, Reading);
	DOREPLIFETIME(ABlackBoxClock, Numbers);
}

void ABlackBoxClock::Show(const FBlackBoxReading& Now, TArray<FBlackBoxNumber>&& Tracked)
{
	Reading = Now;
	Numbers = MoveTemp(Tracked);
	ForceNetUpdate();
}

void ABlackBoxClock::OnRep_Reading()
{
	const UGameInstance* Game = GetWorld() ? GetWorld()->GetGameInstance() : nullptr;
	if (UBlackBoxSubsystem* BlackBox = Game ? Game->GetSubsystem<UBlackBoxSubsystem>() : nullptr)
	{
		BlackBox->HearServer(Reading, Numbers);
	}
}
