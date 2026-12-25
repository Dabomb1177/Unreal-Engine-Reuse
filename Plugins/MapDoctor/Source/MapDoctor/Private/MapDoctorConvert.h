#pragma once

#include "Core/MapDoctorCore.h"
#include "CoreMinimal.h"

DECLARE_LOG_CATEGORY_EXTERN(LogMapDoctor, Log, All);

namespace MapDoctor
{
inline FVector ToUnreal(const reuse::mapdoctor::Vec& V) { return FVector(V.X, V.Y, V.Z); }
inline reuse::mapdoctor::Vec ToCore(const FVector& V) { return {V.X, V.Y, V.Z}; }
inline FString ToUnreal(const std::string& Text) { return FString(UTF8_TO_TCHAR(Text.c_str())); }
inline std::string ToCore(const FString& Text) { return std::string(TCHAR_TO_UTF8(*Text)); }
}
