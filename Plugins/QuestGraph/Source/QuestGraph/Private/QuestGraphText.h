#pragma once

#include "CoreMinimal.h"

#include <string>

namespace QuestGraph
{
inline FString ToFString(const std::string& Text) { return FString(UTF8_TO_TCHAR(Text.c_str())); }
inline FName ToFName(const std::string& Text) { return FName(UTF8_TO_TCHAR(Text.c_str())); }

/** Names in quest files are in lower case, while an FName shows the case in which it was first used anywhere. */
inline std::string ToCore(FName Name) { return std::string(TCHAR_TO_UTF8(*Name.ToString().ToLower())); }
}
