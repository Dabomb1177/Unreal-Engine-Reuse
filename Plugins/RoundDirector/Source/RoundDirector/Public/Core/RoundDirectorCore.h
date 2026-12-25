#pragma once

#include <cstdint>

/** The rules, free of Unreal so they can be tested anywhere. Template example: replace it. */
namespace reuse::rounddirector
{
/** A value that cannot leave its range. */
class BoundedValue
{
public:
	BoundedValue(std::int32_t InLow, std::int32_t InHigh);

	/** Returns whether the value changed. */
	bool Set(std::int32_t NewValue);
	std::int32_t Get() const { return Value; }

private:
	std::int32_t Low;
	std::int32_t High;
	std::int32_t Value;
};
}
