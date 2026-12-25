#include "Core/RoundDirectorCore.h"

#include <algorithm>

namespace reuse::rounddirector
{
BoundedValue::BoundedValue(std::int32_t InLow, std::int32_t InHigh)
	: Low(std::min(InLow, InHigh)), High(std::max(InLow, InHigh)), Value(std::clamp(0, Low, High))
{
}

bool BoundedValue::Set(std::int32_t NewValue)
{
	const std::int32_t Clamped = std::clamp(NewValue, Low, High);
	const bool bChanged = Clamped != Value;
	Value = Clamped;
	return bChanged;
}
}
