#include "PlaytestValue.h"

#include "Components/ActorComponent.h"
#include "Core/Names.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Controller.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerState.h"
#include "PlaytestFiles.h"
#include "UObject/Class.h"
#include "UObject/UObjectHash.h"
#include "UObject/UnrealType.h"

namespace
{
const FProperty* FindMember(const UStruct* Owner, const FString& Name)
{
	if (const FProperty* Exact = FindFProperty<FProperty>(Owner, *Name))
	{
		return Exact;
	}
	const std::string Wanted = reuse::playtestbots::PlainName(PlaytestBots::ToCore(Name));
	for (TFieldIterator<FProperty> It(Owner); It; ++It)
	{
		if (reuse::playtestbots::PlainName(PlaytestBots::ToCore(It->GetName())) == Wanted)
		{
			return *It;
		}
	}
	return nullptr;
}

bool IsValue(const FProperty* Property)
{
	return Property && (CastField<FNumericProperty>(Property) || CastField<FBoolProperty>(Property));
}

/** Known by name, so that games without gameplay abilities do not need that plugin. */
bool IsAttributeSet(const UObject& Object)
{
	static const FName Base(TEXT("AttributeSet"));
	for (const UStruct* Class = Object.GetClass(); Class; Class = Class->GetSuperStruct())
	{
		if (Class->GetFName() == Base)
		{
			return true;
		}
	}
	return false;
}
}

/** Follows a dotted name from a class to the value. No steps if any part is missing or the last is not a number or flag. */
FPlaytestValue::FPath FPlaytestValue::FindPath(const UClass* Class, const FName Name)
{
	FPath Path;
	TArray<FString> Parts;
	Name.ToString().ParseIntoArray(Parts, TEXT("."));
	const UStruct* Owner = Class;
	for (const FString& Part : Parts)
	{
		const FProperty* Step = Owner ? FindMember(Owner, Part) : nullptr;
		if (!Step)
		{
			Path.Steps.Reset();
			break;
		}
		Path.Steps.Add(Step);
		const FStructProperty* Struct = CastField<FStructProperty>(Step);
		Owner = Struct ? Struct->Struct.Get() : nullptr;
	}
	if (!Path.Steps.IsEmpty() && Owner)
	{
		// A gameplay attribute is a struct around its value.
		Path.Steps.Add(FindMember(Owner, TEXT("CurrentValue")));
	}
	if (!Path.Steps.IsEmpty() && IsValue(Path.Steps.Last()))
	{
		return Path;
	}
	Path.Steps.Reset();
	for (TFieldIterator<UFunction> It(Class); It && Parts.Num() == 1; ++It)
	{
		// Only those that promise to change nothing, take nothing and return something.
		if (It->HasAnyFunctionFlags(FUNC_BlueprintPure | FUNC_Const) && It->NumParms == 1 && IsValue(It->GetReturnProperty())
			&& reuse::playtestbots::ReturnsValue(PlaytestBots::ToCore(It->GetName()), PlaytestBots::ToCore(Parts[0])))
		{
			Path.Getter = *It;
			Path.Steps.Add(It->GetReturnProperty());
			break;
		}
	}
	return Path;
}

bool PlaytestBots::VisitParts(const AActor* Actor, TFunctionRef<bool(UObject*)> Visit)
{
	if (!Actor)
	{
		return false;
	}
	const auto VisitOne = [&Visit](AActor* Part)
	{
		if (!Part)
		{
			return false;
		}
		if (Visit(Part))
		{
			return true;
		}
		TArray<UActorComponent*> Components;
		Part->GetComponents(Components);
		for (UActorComponent* Component : Components)
		{
			if (Component && Visit(Component))
			{
				return true;
			}
		}
		TArray<UObject*> Others;
		GetObjectsWithOuter(Part, Others, false);
		for (UObject* Each : Others)
		{
			if (Each && IsAttributeSet(*Each) && Visit(Each))
			{
				return true;
			}
		}
		return false;
	};
	AActor* Whole = const_cast<AActor*>(Actor);
	if (VisitOne(Whole))
	{
		return true;
	}
	if (const APawn* Pawn = Cast<APawn>(Whole); Pawn && (VisitOne(Pawn->GetPlayerState()) || VisitOne(Pawn->GetController())))
	{
		return true;
	}
	TArray<AActor*> Attached;
	Whole->GetAttachedActors(Attached);
	for (AActor* Each : Attached)
	{
		if (VisitOne(Each))
		{
			return true;
		}
	}
	return false;
}

UFunction* PlaytestBots::FindFunctionOnParts(const AActor* Actor, const TArray<FName>& Names, UObject*& Owner)
{
	UFunction* Result = nullptr;
	for (const FName& Name : Names)
	{
		const bool bFound = VisitParts(Actor, [&](UObject* Part)
		{
			UFunction* Function = Part->FindFunction(Name);
			if (!Function || Function->ParmsSize != 0)
			{
				return false;
			}
			Result = Function;
			Owner = Part;
			return true;
		});
		if (bFound)
		{
			break;
		}
	}
	return Result;
}

void FPlaytestValue::SetNames(const TArray<FName>& InNames)
{
	Names = InNames;
	Paths.Reset();
	Source.Reset();
}

TOptional<double> FPlaytestValue::Read(const AActor* Actor)
{
	TOptional<double> Result;
	if (!Names.IsEmpty())
	{
		PlaytestBots::VisitParts(Actor, [&](UObject* Part)
		{
			Result = ReadObject(Part);
			return Result.IsSet();
		});
	}
	return Result;
}

TOptional<double> FPlaytestValue::ReadObject(const UObject* Object)
{
	const UClass* Class = Object->GetClass();
	FPath* Path = Paths.Find(Class);
	if (!Path)
	{
		Path = &Paths.Add(Class);
		for (int32 Index = 0; Index < Names.Num() && Path->Steps.IsEmpty(); ++Index)
		{
			*Path = FindPath(Class, Names[Index]);
			if (!Path->Steps.IsEmpty())
			{
				Source = FString::Printf(TEXT("%s of %s"), *Names[Index].ToString(), *Class->GetName());
			}
		}
	}
	if (Path->Steps.IsEmpty())
	{
		return {};
	}
	const void* Data = Object;
	TArray<uint8> Returned;
	if (Path->Getter)
	{
		Returned.SetNumZeroed(Path->Getter->ParmsSize);
		const_cast<UObject*>(Object)->ProcessEvent(Path->Getter, Returned.GetData());
		Data = Returned.GetData();
	}
	for (const FProperty* Step : Path->Steps)
	{
		Data = Step->ContainerPtrToValuePtr<void>(Data);
	}
	if (const FBoolProperty* Flag = CastField<FBoolProperty>(Path->Steps.Last()))
	{
		return Flag->GetPropertyValue(Data) ? 1. : 0.;
	}
	const FNumericProperty* Number = CastField<FNumericProperty>(Path->Steps.Last());
	return Number->IsFloatingPoint() ? Number->GetFloatingPointPropertyValue(Data) : double(Number->GetSignedIntPropertyValue(Data));
}
