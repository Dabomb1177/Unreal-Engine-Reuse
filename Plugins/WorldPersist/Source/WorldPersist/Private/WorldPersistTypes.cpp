#include "WorldPersistTypes.h"

#include "GameFramework/Actor.h"
#include "WorldPersistSettings.h"
#include "WorldPersistSubsystem.h"
#include "WorldPersistText.h"

namespace
{
using reuse::worldpersist::Value;
using reuse::worldpersist::ValueType;

reuse::worldpersist::NameId IdOfName(FName Name)
{
	return reuse::worldpersist::MakeNameId(WorldPersistToUtf8(Name.ToString()));
}

/** The value with this name as T, or null. */
template <class T> const T* FindAs(const FWorldPersistData& Data, FName Name, ValueType Type, Value& Converted)
{
	const Value* Found = Data.Content.Find(IdOfName(Name));
	return Found && Convert(*Found, Type, Converted) ? Converted.As<T>() : nullptr;
}
}

FName UWorldPersistSettings::GetCategoryName() const
{
	return FName(TEXT("Game"));
}

void UWorldPersistDataLibrary::SetNumber(FWorldPersistData& Data, FName Name, double Value)
{
	Data.Content.Set(IdOfName(Name), reuse::worldpersist::Value::MakeDouble(Value));
}

void UWorldPersistDataLibrary::SetInteger(FWorldPersistData& Data, FName Name, int64 Value)
{
	Data.Content.Set(IdOfName(Name), reuse::worldpersist::Value::MakeInt(Value));
}

void UWorldPersistDataLibrary::SetBool(FWorldPersistData& Data, FName Name, bool bValue)
{
	Data.Content.Set(IdOfName(Name), reuse::worldpersist::Value::MakeBool(bValue));
}

void UWorldPersistDataLibrary::SetString(FWorldPersistData& Data, FName Name, const FString& Value)
{
	Data.Content.Set(IdOfName(Name), reuse::worldpersist::Value::MakeString(WorldPersistToUtf8(Value)));
}

void UWorldPersistDataLibrary::SetActor(FWorldPersistData& Data, FName Name, const AActor* Value)
{
	const UWorldPersistSubsystem* Persist = Value ? UWorldPersistSubsystem::Get(Value) : nullptr;
	Data.Content.Set(IdOfName(Name), reuse::worldpersist::Value::MakeRef(Persist ? Persist->FindId(*Value) : reuse::worldpersist::ObjectId()));
}

double UWorldPersistDataLibrary::GetNumber(const FWorldPersistData& Data, FName Name, double Default)
{
	Value Converted;
	const double* Found = FindAs<double>(Data, Name, ValueType::Double, Converted);
	return Found ? *Found : Default;
}

int64 UWorldPersistDataLibrary::GetInteger(const FWorldPersistData& Data, FName Name, int64 Default)
{
	Value Converted;
	const std::int64_t* Found = FindAs<std::int64_t>(Data, Name, ValueType::Int, Converted);
	return Found ? *Found : Default;
}

bool UWorldPersistDataLibrary::GetBool(const FWorldPersistData& Data, FName Name, bool bDefault)
{
	Value Converted;
	const bool* Found = FindAs<bool>(Data, Name, ValueType::Bool, Converted);
	return Found ? *Found : bDefault;
}

FString UWorldPersistDataLibrary::GetString(const FWorldPersistData& Data, FName Name, const FString& Default)
{
	Value Converted;
	const std::string* Found = FindAs<std::string>(Data, Name, ValueType::String, Converted);
	return Found ? WorldPersistFromUtf8(*Found) : Default;
}

AActor* UWorldPersistDataLibrary::GetActor(const UObject* WorldContext, const FWorldPersistData& Data, FName Name)
{
	const Value* Found = Data.Content.Find(IdOfName(Name));
	const reuse::worldpersist::ObjectId* Id = Found ? Found->As<reuse::worldpersist::ObjectId>() : nullptr;
	const UWorldPersistSubsystem* Persist = Id ? UWorldPersistSubsystem::Get(WorldContext) : nullptr;
	return Persist ? Persist->FindActor(*Id) : nullptr;
}
