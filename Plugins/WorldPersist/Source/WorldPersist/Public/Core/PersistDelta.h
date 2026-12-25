#pragma once

#include "Core/PersistValue.h"

#include <unordered_map>

/**
 * Differences between structs. A field that is null means "not there", so the structs compared here never
 * hold null fields themselves. Nested structs are compared field by field; arrays only as a whole.
 */
namespace reuse::worldpersist
{
/** What must change in Base to get Current. ApplyDelta(Base, MakeDelta(Current, Base)) equals Current. */
Value MakeDelta(const Value& Current, const Value& Base);
Value ApplyDelta(const Value& Base, const Value& Delta);

/** The fields of Saved that Known does not have: written by another version of the game. */
Value UnknownFields(const Value& Saved, const Value& Known);
/** Puts the result of UnknownFields back into a new delta. Fields the delta has win. */
void KeepFields(Value& Delta, const Value& Unknown);

/** What to do with a field when a returning player's saved and current values both count. */
enum class MergeRule : std::uint8_t
{
	Saved, // The saved value, unless only the current one differs from the default. Used when no rule is set.
	Live,  // The current value.
	Add,   // Saved, plus what was gained since the default. For money and experience.
	Most,  // The higher number. For records.
	Least, // The lower number.
	Union, // All elements of both arrays, each once. For unlocks.
	AddOnce // Add, for a current value that may already be a copy of the saved one: the higher, unless Live is the default.
};
using MergeRules = std::unordered_map<NameId, MergeRule>;

/** Joins two sets of changes to the same Base. Rules apply to fields with that name at any depth. */
Value MergeStructs(const Value& Base, const Value& Saved, const Value& Live, const MergeRules& Rules);
}
