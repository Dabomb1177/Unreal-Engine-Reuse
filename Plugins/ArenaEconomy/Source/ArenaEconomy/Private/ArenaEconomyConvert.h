#pragma once

#include "Core/Definition.h"
#include "CoreMinimal.h"

#include <string>
#include <vector>

struct FArenaOffer;
class UArenaEconomyData;

DECLARE_LOG_CATEGORY_EXTERN(LogArenaEconomy, Log, All);

/** Between the types of Unreal and of the core. */
namespace ArenaEconomy
{
std::string ToCore(const FString& Text);
std::string ToCore(FName Name);
reuse::arenaeconomy::OfferDef ToCore(const FArenaOffer& Offer);
reuse::arenaeconomy::Definition ToCore(const UArenaEconomyData& Data);

FString FromCore(const std::string& Text);
FName NameFromCore(const std::string& Text);

/** The map check and the balance simulation, as text. */
FString MakeReport(const reuse::arenaeconomy::Definition& Definition, int32 Players, int32 Rounds);
}
