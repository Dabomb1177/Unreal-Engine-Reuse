#include "Core/PersistSchema.h"

#include <algorithm>

namespace reuse::worldpersist
{
namespace
{
/** "Stats.Health" as ids, outermost first. */
using FieldPath = std::vector<NameId>;

FieldPath ParsePath(std::string_view Text)
{
	FieldPath Path;
	while (true)
	{
		const std::size_t Dot = Text.find('.');
		Path.push_back(MakeNameId(Text.substr(0, Dot)));
		if (Dot == std::string_view::npos)
		{
			return Path;
		}
		Text.remove_prefix(Dot + 1);
	}
}

const Value* FindAt(const Value& Fields, const FieldPath& Path)
{
	const Value* At = &Fields;
	for (std::size_t I = 0; I < Path.size() && At; ++I)
	{
		At = At->Find(Path[I]);
	}
	return At;
}

/** A null field only marks that the game removed it, so its name can be used. */
bool IsFree(const Value& Fields, const FieldPath& Path)
{
	const Value* Found = FindAt(Fields, Path);
	return !Found || Found->IsNull();
}

/** Fails when something on the way exists and is not a struct. */
bool SetAt(Value& Fields, const FieldPath& Path, Value Content)
{
	Value* At = &Fields;
	for (std::size_t I = 0; I + 1 < Path.size(); ++I)
	{
		Value* Inner = At->Find(Path[I]);
		At = Inner ? Inner : &At->Set(Path[I], Value::MakeStruct());
		if (!At->IsStruct())
		{
			return false;
		}
	}
	At->Set(Path.back(), std::move(Content));
	return true;
}

/** Also removes structs that become empty, so nothing is left of a field that moved away. */
void RemoveAt(Value& Fields, const FieldPath& Path, std::size_t Depth = 0)
{
	if (Depth + 1 == Path.size())
	{
		Fields.Remove(Path[Depth]);
		return;
	}
	if (Value* Inner = Fields.Find(Path[Depth]))
	{
		RemoveAt(*Inner, Path, Depth + 1);
		if (Inner->IsStruct() && Inner->Fields().empty())
		{
			Fields.Remove(Path[Depth]);
		}
	}
}

/** Takes a field out. Null when it is missing. */
Value TakeAt(Value& Fields, const FieldPath& Path)
{
	const Value* Found = FindAt(Fields, Path);
	Value Taken = Found ? *Found : Value();
	RemoveAt(Fields, Path);
	return Taken;
}

template <class K, class M> K FollowRenames(const M& Renames, K Id)
{
	// RenameType and RenameObject refuse circles, so this ends.
	for (auto Next = Renames.find(Id); Next != Renames.end(); Next = Renames.find(Id))
	{
		Id = Next->second;
	}
	return Id;
}

std::vector<FieldPath> ParsePaths(const std::vector<std::string>& Texts)
{
	std::vector<FieldPath> Paths;
	for (const std::string& Text : Texts)
	{
		Paths.push_back(ParsePath(Text));
	}
	return Paths;
}
}

void SchemaRegistry::Add(std::string_view Type, std::uint32_t From, std::string Label, CustomStep Run)
{
	if (From == 0 || From > MaxVersion)
	{
		Refused.push_back(std::string(Type) + " cannot have a version " + std::to_string(From));
		return;
	}
	TypeSteps& Steps = Types[MakeLongId(Type)];
	Steps.Name = Type;
	Steps.ByVersion[From].push_back({std::move(Label), std::move(Run)});
}

void SchemaRegistry::Rename(std::string_view Type, std::uint32_t From, std::string_view Field, std::string_view NewField)
{
	Add(Type, From, "rename " + std::string(Field) + " to " + std::string(NewField),
		[Old = ParsePath(Field), New = ParsePath(NewField)](Value& Fields)
		{
			Value Taken = TakeAt(Fields, Old);
			return Taken.IsNull() || (IsFree(Fields, New) && SetAt(Fields, New, std::move(Taken)));
		});
}

void SchemaRegistry::Retype(std::string_view Type, std::uint32_t From, std::string_view Field, ValueType To)
{
	Add(Type, From, "change the type of " + std::string(Field), [Path = ParsePath(Field), To](Value& Fields)
	{
		const Value* Old = FindAt(Fields, Path);
		Value New;
		return !Old || Old->IsNull() || (Convert(*Old, To, New) && SetAt(Fields, Path, std::move(New)));
	});
}

void SchemaRegistry::Split(std::string_view Type, std::uint32_t From, std::string_view Field,
	const std::vector<std::string>& Into, std::string_view Separator)
{
	Add(Type, From, "split " + std::string(Field),
		[Path = ParsePath(Field), Targets = ParsePaths(Into), Between = std::string(Separator)](Value& Fields)
		{
			const Value Whole = TakeAt(Fields, Path);
			if (Whole.IsNull())
			{
				return true;
			}
			ValueArray Pieces;
			if (const ValueArray* Array = Whole.As<ValueArray>())
			{
				Pieces = *Array;
			}
			else if (const std::string* Text = Whole.As<std::string>(); Text && !Between.empty())
			{
				std::string_view Rest = *Text;
				for (std::size_t At = Rest.find(Between); At != std::string_view::npos && Pieces.size() + 1 < Targets.size(); At = Rest.find(Between))
				{
					Pieces.push_back(Value::MakeString(Rest.substr(0, At)));
					Rest.remove_prefix(At + Between.size());
				}
				Pieces.push_back(Value::MakeString(Rest));
			}
			else
			{
				return false;
			}
			if (Pieces.size() > Targets.size())
			{
				return false;
			}
			for (std::size_t I = 0; I < Pieces.size(); ++I)
			{
				if (!IsFree(Fields, Targets[I]) || !SetAt(Fields, Targets[I], std::move(Pieces[I])))
				{
					return false;
				}
			}
			return true;
		});
}

void SchemaRegistry::Merge(std::string_view Type, std::uint32_t From, const std::vector<std::string>& Fields,
	std::string_view Into, std::string_view Separator)
{
	Add(Type, From, "merge into " + std::string(Into) + " (fields that can be missing need a Default step first)",
		[Sources = ParsePaths(Fields), Target = ParsePath(Into), Between = std::string(Separator)](Value& All)
		{
			ValueArray Parts;
			std::string Joined;
			std::size_t Missing = 0;
			for (const FieldPath& Source : Sources)
			{
				Value Part = TakeAt(All, Source);
				Missing += Part.IsNull();
				if (!Between.empty() && !Part.IsNull())
				{
					Value Text;
					if (!Convert(Part, ValueType::String, Text))
					{
						return false;
					}
					Joined += (&Source == &Sources.front() ? "" : Between) + *Text.As<std::string>();
				}
				Parts.push_back(std::move(Part));
			}
			if (Missing > 0)
			{
				// All missing means all at their defaults. Some missing cannot be joined without guessing.
				return Missing == Sources.size();
			}
			return IsFree(All, Target)
				&& SetAt(All, Target, Between.empty() ? Value::MakeArray(std::move(Parts)) : Value::MakeString(Joined));
		});
}

void SchemaRegistry::Default(std::string_view Type, std::uint32_t From, std::string_view Field, Value Content)
{
	Add(Type, From, "give " + std::string(Field) + " its old default",
		[Path = ParsePath(Field), Old = std::move(Content)](Value& Fields)
		{
			return FindAt(Fields, Path) || SetAt(Fields, Path, Old);
		});
}

void SchemaRegistry::Drop(std::string_view Type, std::uint32_t From, std::string_view Field)
{
	Add(Type, From, "drop " + std::string(Field), [Path = ParsePath(Field)](Value& Fields)
	{
		RemoveAt(Fields, Path);
		return true;
	});
}

void SchemaRegistry::Custom(std::string_view Type, std::uint32_t From, CustomStep Run)
{
	Add(Type, From, "custom step", std::move(Run));
}

bool SchemaRegistry::RenameType(std::string_view OldType, std::string_view NewType)
{
	const TypeId Old = MakeLongId(OldType);
	const TypeId New = MakeLongId(NewType);
	if (ResolveType(New) == Old)
	{
		return false;
	}
	if (const auto Known = RenamedTypes.find(Old); Known != RenamedTypes.end())
	{
		return Known->second == New;
	}
	RenamedTypes[Old] = New;
	Types[New].Name = NewType;
	return true;
}

bool SchemaRegistry::RenameObject(const ObjectId& OldId, const ObjectId& NewId)
{
	if (ResolveObject(NewId) == OldId)
	{
		return false;
	}
	if (const auto Known = RenamedObjects.find(OldId); Known != RenamedObjects.end())
	{
		return Known->second == NewId;
	}
	RenamedObjects[OldId] = NewId;
	return true;
}

TypeId SchemaRegistry::ResolveType(TypeId Type) const
{
	return FollowRenames(RenamedTypes, Type);
}

std::string_view SchemaRegistry::NameOf(TypeId Type) const
{
	const auto Found = Types.find(Type);
	return Found == Types.end() ? std::string_view() : std::string_view(Found->second.Name);
}

ObjectId SchemaRegistry::ResolveObject(const ObjectId& Id) const
{
	return FollowRenames(RenamedObjects, Id);
}

std::uint32_t SchemaRegistry::CurrentVersion(TypeId Type) const
{
	const auto Found = Types.find(Type);
	return Found == Types.end() || Found->second.ByVersion.empty() ? 1 : Found->second.ByVersion.rbegin()->first + 1;
}

SchemaRegistry::Outcome SchemaRegistry::Migrate(TypeId& Type, std::uint32_t& Version, Value& Fields, std::string* Why) const
{
	const TypeId Now = ResolveType(Type);
	const std::uint32_t Target = CurrentVersion(Now);
	const auto Explain = [&](const std::string& Reason)
	{
		if (Why)
		{
			*Why = (NameOf(Now).empty() ? "type " + std::to_string(Now) : std::string(NameOf(Now))) + " version "
				+ std::to_string(Version) + ": " + Reason;
		}
	};
	if (Version > Target)
	{
		Explain("this game only knows version " + std::to_string(Target));
		return Outcome::Newer;
	}
	if (Version == 0)
	{
		Explain("there is no version 0");
		return Outcome::Failed;
	}
	if (Version == Target && Now == Type)
	{
		return Outcome::Current;
	}

	Value Work = Fields;
	for (std::uint32_t At = Version; At < Target; ++At)
	{
		// The type has steps, or its current version would be 1 and the loop would not run.
		const auto& ByVersion = Types.find(Now)->second.ByVersion;
		const auto Steps = ByVersion.find(At);
		if (Steps == ByVersion.end())
		{
			Explain("no step leads on from version " + std::to_string(At));
			return Outcome::Failed;
		}
		for (const Step& S : Steps->second)
		{
			if (S.Run && (!S.Run(Work) || !Work.IsStruct()))
			{
				Explain("could not " + S.Label + " at version " + std::to_string(At));
				return Outcome::Failed;
			}
		}
	}
	Type = Now;
	Version = Target;
	Fields = std::move(Work);
	return Outcome::Migrated;
}

std::vector<std::string> SchemaRegistry::Problems() const
{
	std::vector<std::string> Found = Refused;
	for (const auto& [Type, Steps] : Types)
	{
		if (Steps.ByVersion.empty())
		{
			continue;
		}
		if (RenamedTypes.contains(Type))
		{
			Found.push_back(Steps.Name + " was renamed; register its steps for " + std::string(NameOf(ResolveType(Type))));
		}
		std::uint32_t Expected = 1;
		for (const auto& [Version, Unused] : Steps.ByVersion)
		{
			if (Version != Expected)
			{
				Found.push_back(Steps.Name + " has no step for version " + std::to_string(Expected));
			}
			Expected = Version + 1;
		}
	}
	std::sort(Found.begin(), Found.end());
	return Found;
}
}
