#pragma once

#include <string>
#include <string_view>

namespace reuse::playtestbots
{
/** A name without what differs between spellings: "bIsDead", "Is Dead?" and "Is_Dead_3_<32 digits>" of a Blueprint struct are all "isdead". */
std::string PlainName(std::string_view Name);
/** Whether a function called so returns the value: GetHealth, IsDead, or just Health. */
bool ReturnsValue(std::string_view Function, std::string_view Value);
/** Whether an input action asset called so stands for a button: IA_Fire, InputAction_Fire or Fire for "Fire". */
bool IsActionFor(std::string_view Asset, std::string_view Button);
}
