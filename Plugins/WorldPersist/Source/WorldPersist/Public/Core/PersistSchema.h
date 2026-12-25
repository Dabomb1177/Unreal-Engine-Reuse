#pragma once

#include "Core/PersistValue.h"

#include <functional>
#include <map>
#include <unordered_map>

/** Brings data written by older versions of a game up to date. */
namespace reuse::worldpersist
{
using TypeId = std::uint64_t;

/**
 * Migration steps per type. A step for version N turns data of version N into version N + 1, so a type's
 * current version is one more than its highest step, and 1 when it has none. Steps of one version run in
 * the order they were added.
 *
 * Saves hold only what differed from the default. A field that is missing had the default of its time:
 * every step leaves missing fields alone, except Default, which writes the old default down.
 *
 * Fields inside nested structs are written with dots: "Stats.Health".
 */
class SchemaRegistry
{
public:
	/** Changes the fields of one part. Returning false means the data makes no sense to it. */
	using CustomStep = std::function<bool(Value& Fields)>;

	/** Also moves a field into or out of a nested struct. Fails when the new name is already in use. */
	void Rename(std::string_view Type, std::uint32_t From, std::string_view Field, std::string_view NewField);
	/** Fails when a value cannot be converted, such as the text "abc" to a number. */
	void Retype(std::string_view Type, std::uint32_t From, std::string_view Field, ValueType To);
	/** Takes a text apart at Separator, or an array into its elements. Extra pieces stay with the last field. */
	void Split(std::string_view Type, std::uint32_t From, std::string_view Field, const std::vector<std::string>& Into,
		std::string_view Separator);
	/** Joins fields into one text, or into an array when Separator is empty. Give missing fields a Default first. */
	void Merge(std::string_view Type, std::uint32_t From, const std::vector<std::string>& Fields, std::string_view Into,
		std::string_view Separator);
	void Default(std::string_view Type, std::uint32_t From, std::string_view Field, Value Content);
	void Drop(std::string_view Type, std::uint32_t From, std::string_view Field);
	void Custom(std::string_view Type, std::uint32_t From, CustomStep Run);
	/** Says that nothing needs to be done for this version. */
	void Unchanged(std::string_view Type, std::uint32_t From) { Custom(Type, From, nullptr); }

	/** Data saved for OldType now belongs to NewType and continues with its steps. Refuses to form a circle. */
	bool RenameType(std::string_view OldType, std::string_view NewType);
	/** An object placed in a level was renamed or moved to another level. Refuses to form a circle. */
	bool RenameObject(const ObjectId& OldId, const ObjectId& NewId);

	TypeId ResolveType(TypeId Type) const;
	/** The name a type was registered or renamed to. Empty when it never was. */
	std::string_view NameOf(TypeId Type) const;
	ObjectId ResolveObject(const ObjectId& Id) const;
	bool HasRenamedObjects() const { return !RenamedObjects.empty(); }

	std::uint32_t CurrentVersion(TypeId Type) const;

	enum class Outcome : std::uint8_t
	{
		Current,  // Nothing to do.
		Migrated,
		Newer,    // Written by a newer version of the game. Left as it is.
		Failed    // A step refused or is missing. Left as it is.
	};
	/** All or nothing: unless it returns Migrated, the arguments are unchanged. Type is resolved first. */
	Outcome Migrate(TypeId& Type, std::uint32_t& Version, Value& Fields, std::string* Why = nullptr) const;

	/** Mistakes that would make a migration fail: missing versions, and steps for a type that was renamed. */
	std::vector<std::string> Problems() const;

private:
	struct Step
	{
		std::string Label;
		CustomStep Run;
	};
	struct TypeSteps
	{
		std::string Name;
		std::map<std::uint32_t, std::vector<Step>> ByVersion;
	};

	static constexpr std::uint32_t MaxVersion = 1'000'000;

	void Add(std::string_view Type, std::uint32_t From, std::string Label, CustomStep Run);

	std::unordered_map<TypeId, TypeSteps> Types;
	std::unordered_map<TypeId, TypeId> RenamedTypes;
	std::map<ObjectId, ObjectId> RenamedObjects;
	std::vector<std::string> Refused;
};
}
