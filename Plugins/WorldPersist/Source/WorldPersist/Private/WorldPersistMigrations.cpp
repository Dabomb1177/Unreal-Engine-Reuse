#include "WorldPersistMigrations.h"

#include "WorldPersistLog.h"
#include "WorldPersistSettings.h"
#include "WorldPersistText.h"

namespace
{
TArray<TFunction<void(reuse::worldpersist::SchemaRegistry&)>>& AddedSteps()
{
	static TArray<TFunction<void(reuse::worldpersist::SchemaRegistry&)>> Steps;
	return Steps;
}

std::vector<std::string> ToUtf8List(const TArray<FString>& Texts)
{
	std::vector<std::string> Result;
	for (const FString& Text : Texts)
	{
		Result.push_back(WorldPersistToUtf8(Text));
	}
	return Result;
}

void AddStep(reuse::worldpersist::SchemaRegistry& Schema, const FWorldPersistMigration& Step)
{
	using namespace reuse::worldpersist;
	const std::string Type = WorldPersistToUtf8(Step.Type), Field = WorldPersistToUtf8(Step.Field), NewName = WorldPersistToUtf8(Step.NewName),
		Separator = WorldPersistToUtf8(Step.Separator);
	const std::uint32_t From = uint32(FMath::Max(Step.FromVersion, 0));
	ValueType NewType = ValueType::Int;
	switch (Step.NewType)
	{
	case EWorldPersistFieldType::Bool: NewType = ValueType::Bool; break;
	case EWorldPersistFieldType::Integer: NewType = ValueType::Int; break;
	case EWorldPersistFieldType::Float: NewType = ValueType::Float; break;
	case EWorldPersistFieldType::Double: NewType = ValueType::Double; break;
	case EWorldPersistFieldType::Text: NewType = ValueType::String; break;
	}

	switch (Step.Kind)
	{
	case EWorldPersistMigrationKind::RenameField: Schema.Rename(Type, From, Field, NewName); break;
	case EWorldPersistMigrationKind::RetypeField: Schema.Retype(Type, From, Field, NewType); break;
	case EWorldPersistMigrationKind::SplitField: Schema.Split(Type, From, Field, ToUtf8List(Step.NewFields), Separator); break;
	case EWorldPersistMigrationKind::MergeFields: Schema.Merge(Type, From, ToUtf8List(Step.OldFields), NewName, Separator); break;
	case EWorldPersistMigrationKind::KeepOldDefault:
	{
		Value Content;
		if (Convert(Value::MakeString(WorldPersistToUtf8(Step.Value)), NewType, Content))
		{
			Schema.Default(Type, From, Field, Content);
		}
		else
		{
			UE_LOG(LogWorldPersist, Error, TEXT("Project settings: the old default of %s.%s, \"%s\", does not fit its type."), *Step.Type, *Step.Field, *Step.Value);
		}
		break;
	}
	case EWorldPersistMigrationKind::DropField: Schema.Drop(Type, From, Field); break;
	case EWorldPersistMigrationKind::Nothing: Schema.Unchanged(Type, From); break;
	case EWorldPersistMigrationKind::RenameClass: Schema.RenameType(Type, NewName); break;
	case EWorldPersistMigrationKind::RenameActor: Schema.RenameObject(ObjectId::FromName(Type, Field), ObjectId::FromName(Type, NewName)); break;
	}
}
}

void FWorldPersistMigrations::Add(TFunction<void(reuse::worldpersist::SchemaRegistry&)> Steps)
{
	AddedSteps().Add(MoveTemp(Steps));
}

void FWorldPersistMigrations::Collect(reuse::worldpersist::SchemaRegistry& Schema)
{
	for (const TFunction<void(reuse::worldpersist::SchemaRegistry&)>& Steps : AddedSteps())
	{
		Steps(Schema);
	}
	for (const FWorldPersistMigration& Step : GetDefault<UWorldPersistSettings>()->Migrations)
	{
		AddStep(Schema, Step);
	}
	for (const std::string& Problem : Schema.Problems())
	{
		UE_LOG(LogWorldPersist, Error, TEXT("Migration: %s"), *WorldPersistFromUtf8(Problem));
	}
}
