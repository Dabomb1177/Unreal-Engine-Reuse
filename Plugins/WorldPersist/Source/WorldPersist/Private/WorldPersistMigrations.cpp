#include "WorldPersistMigrations.h"

#include "WorldPersistLog.h"
#include "WorldPersistText.h"

namespace
{
using FStep = TFunction<void(reuse::worldpersist::SchemaRegistry&)>;

TArray<FStep>& AddedSteps()
{
	static TArray<FStep> Steps;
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
			UE_LOG(LogWorldPersist, Error, TEXT("Migration: the old default of %s.%s, \"%s\", does not fit its type."), *Step.Type, *Step.Field, *Step.Value);
		}
		break;
	}
	case EWorldPersistMigrationKind::DropField: Schema.Drop(Type, From, Field); break;
	case EWorldPersistMigrationKind::Nothing: Schema.Unchanged(Type, From); break;
	case EWorldPersistMigrationKind::RenameClass: Schema.RenameType(Type, NewName); break;
	case EWorldPersistMigrationKind::RenameActor: Schema.RenameObject(ObjectId::FromName(Type, Field), ObjectId::FromName(Type, NewName)); break;
	}
}

FWorldPersistMigration NewStep(EWorldPersistMigrationKind Kind, const FString& Type, int32 FromVersion)
{
	FWorldPersistMigration Step;
	Step.Kind = Kind;
	Step.Type = Type;
	Step.FromVersion = FromVersion;
	return Step;
}

void Remember(const FWorldPersistMigration& Step)
{
	AddedSteps().Add([Step](reuse::worldpersist::SchemaRegistry& Schema) { AddStep(Schema, Step); });
}
}

void FWorldPersistMigrations::RenameField(const FString& Type, int32 FromVersion, const FString& Field, const FString& NewName)
{
	FWorldPersistMigration Step = NewStep(EWorldPersistMigrationKind::RenameField, Type, FromVersion);
	Step.Field = Field;
	Step.NewName = NewName;
	Remember(Step);
}

void FWorldPersistMigrations::RetypeField(const FString& Type, int32 FromVersion, const FString& Field, EWorldPersistFieldType NewType)
{
	FWorldPersistMigration Step = NewStep(EWorldPersistMigrationKind::RetypeField, Type, FromVersion);
	Step.Field = Field;
	Step.NewType = NewType;
	Remember(Step);
}

void FWorldPersistMigrations::SplitField(const FString& Type, int32 FromVersion, const FString& Field, const TArray<FString>& NewFields, const FString& Separator)
{
	FWorldPersistMigration Step = NewStep(EWorldPersistMigrationKind::SplitField, Type, FromVersion);
	Step.Field = Field;
	Step.NewFields = NewFields;
	Step.Separator = Separator;
	Remember(Step);
}

void FWorldPersistMigrations::MergeFields(const FString& Type, int32 FromVersion, const TArray<FString>& OldFields, const FString& NewName, const FString& Separator)
{
	FWorldPersistMigration Step = NewStep(EWorldPersistMigrationKind::MergeFields, Type, FromVersion);
	Step.OldFields = OldFields;
	Step.NewName = NewName;
	Step.Separator = Separator;
	Remember(Step);
}

void FWorldPersistMigrations::KeepOldDefault(const FString& Type, int32 FromVersion, const FString& Field, EWorldPersistFieldType ValueType, const FString& OldDefault)
{
	FWorldPersistMigration Step = NewStep(EWorldPersistMigrationKind::KeepOldDefault, Type, FromVersion);
	Step.Field = Field;
	Step.NewType = ValueType;
	Step.Value = OldDefault;
	Remember(Step);
}

void FWorldPersistMigrations::DropField(const FString& Type, int32 FromVersion, const FString& Field)
{
	FWorldPersistMigration Step = NewStep(EWorldPersistMigrationKind::DropField, Type, FromVersion);
	Step.Field = Field;
	Remember(Step);
}

void FWorldPersistMigrations::Custom(const FString& Type, int32 FromVersion, TFunction<bool(FWorldPersistData&)> Step)
{
	AddedSteps().Add([Type = WorldPersistToUtf8(Type), From = uint32(FMath::Max(FromVersion, 0)), Step = MoveTemp(Step)](reuse::worldpersist::SchemaRegistry& Schema)
	{
		Schema.Custom(Type, From, [Step](reuse::worldpersist::Value& Fields)
		{
			FWorldPersistData Data;
			Data.Content = Fields;
			const bool bDone = Step(Data);
			Fields = Data.Content;
			return bDone;
		});
	});
}

void FWorldPersistMigrations::Nothing(const FString& Type, int32 FromVersion)
{
	Remember(NewStep(EWorldPersistMigrationKind::Nothing, Type, FromVersion));
}

void FWorldPersistMigrations::RenameClass(const FString& OldPath, const FString& NewPath)
{
	FWorldPersistMigration Step = NewStep(EWorldPersistMigrationKind::RenameClass, OldPath, 1);
	Step.NewName = NewPath;
	Remember(Step);
}

void FWorldPersistMigrations::RenameActor(const FString& Map, const FString& OldName, const FString& NewName)
{
	FWorldPersistMigration Step = NewStep(EWorldPersistMigrationKind::RenameActor, Map, 1);
	Step.Field = OldName;
	Step.NewName = NewName;
	Remember(Step);
}

void FWorldPersistMigrations::Collect(reuse::worldpersist::SchemaRegistry& Schema)
{
	for (const FStep& Step : AddedSteps())
	{
		Step(Schema);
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
