#pragma once

#include "Containers/UnrealString.h"
#include "CoreMinimal.h"

#include <string>
#include <string_view>

inline std::string WorldPersistToUtf8(const FString& Text)
{
	const FTCHARToUTF8 Converted(*Text);
	return std::string(Converted.Get(), size_t(Converted.Length()));
}

inline FString WorldPersistFromUtf8(std::string_view Text)
{
	if (Text.empty())
	{
		return FString();
	}
	const FUTF8ToTCHAR Converted(Text.data(), int32(Text.size()));
	return FString(Converted.Length(), Converted.Get());
}
