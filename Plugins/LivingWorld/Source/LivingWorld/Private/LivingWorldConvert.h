#pragma once

#include "Core/LivingWorldSim.h"
#include "CoreMinimal.h"

class ULivingWorldSetup;

namespace LivingWorld
{
inline FString ToText(const std::string& Text) { return FString(UTF8_TO_TCHAR(Text.c_str())); }
inline std::string FromText(const FString& Text) { return std::string(TCHAR_TO_UTF8(*Text)); }

/** What the asset says, for the simulation. */
reuse::livingworld::Setup ToCore(const ULivingWorldSetup& Asset);
}
