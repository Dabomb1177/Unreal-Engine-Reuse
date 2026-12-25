#include "LivingWorldView.h"

#include "GameFramework/PlayerController.h"
#include "LivingWorldSubsystem.h"
#include "Net/UnrealNetwork.h"

ALivingWorldView::ALivingWorldView()
{
	bReplicates = true;
	bOnlyRelevantToOwner = true;
	SetNetUpdateFrequency(2.f);
}

void ALivingWorldView::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME_CONDITION(ALivingWorldView, Known, COND_OwnerOnly);
}

bool ALivingWorldView::GetPlace(int32 Region, FLivingWorldPlace& Place) const
{
	const FLivingWorldPlace* Found = Known.Places.FindByPredicate([Region](const FLivingWorldPlace& One) { return One.Region == Region; });
	Place = Found ? *Found : FLivingWorldPlace();
	return Found != nullptr;
}

bool ALivingWorldView::GetFaction(int32 Faction, FLivingWorldFaction& Info) const
{
	const FLivingWorldFaction* Found = Known.Factions.FindByPredicate([Faction](const FLivingWorldFaction& One) { return One.Faction == Faction; });
	Info = Found ? *Found : FLivingWorldFaction();
	return Found != nullptr;
}

bool ALivingWorldView::GetQuest(int64 Key, FLivingWorldQuest& Quest) const
{
	const FLivingWorldQuest* Found = Known.Quests.FindByPredicate([Key](const FLivingWorldQuest& One) { return One.Key == Key; });
	Quest = Found ? *Found : FLivingWorldQuest();
	return Found != nullptr;
}

APlayerController* ALivingWorldView::GetPlayer() const { return Cast<APlayerController>(GetOwner()); }

void ALivingWorldView::SetKnowledge(const FLivingWorldKnowledge& New)
{
	if (New == Known)
	{
		return;
	}
	const FLivingWorldKnowledge Old = Known;
	Known = New;
	OnRep_Known(Old); // the server is told too
}

void ALivingWorldView::OnRep_Known(const FLivingWorldKnowledge& Old)
{
	if (ULivingWorldSubsystem* Subsystem = ULivingWorldSubsystem::Get(this))
	{
		Subsystem->Announce(GetPlayer(), Old, Known);
	}
}
