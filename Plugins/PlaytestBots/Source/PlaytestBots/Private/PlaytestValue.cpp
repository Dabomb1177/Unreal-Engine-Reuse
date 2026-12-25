#include "PlaytestValue.h"

#include "Components/ActorComponent.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Controller.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerState.h"
#include "UObject/UnrealType.h"

namespace
{
/** Follows a dotted name from a class to the value. Empty if any part is missing or the last is not a number or flag. */
TArray<const FProperty*> FindPath(const UStruct* Owner, const FName Name)
{
	TArray<const FProperty*> Path;
	TArray<FString> Parts;
	Name.ToString().ParseIntoArray(Parts, TEXT("."));
	for (const FString& Part : Parts)
	{
		const FProperty* Step = Owner ? FindFProperty<FProperty>(Owner, *Part) : nullptr;
		if (!Step)
		{
			return {};
		}
		Path.Add(Step);
		const FStructProperty* Struct = CastField<FStructProperty>(Step);
		Owner = Struct ? Struct->Struct : nullptr;
	}
	if (Path.IsEmpty() || (!CastField<FNumericProperty>(Path.Last()) && !CastField<FBoolProperty>(Path.Last())))
	{
		return {};
	}
	return Path;
}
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
		for (int32 Index = 0; Index < Names.Num() && Path->IsEmpty(); ++Index)
		{
			*Path = FindPath(Class, Names[Index]);
			if (!Path->IsEmpty())
			{
				Source = FString::Printf(TEXT("%s of %s"), *Names[Index].ToString(), *Class->GetName());
			}
		}
	}
	if (Path->IsEmpty())
	{
		return {};
	}
	const void* Data = Object;
	for (const FProperty* Step : *Path)
	{
		Data = Step->ContainerPtrToValuePtr<void>(Data);
	}
	if (const FBoolProperty* Flag = CastField<FBoolProperty>(Path->Last()))
	{
		return Flag->GetPropertyValue(Data) ? 1. : 0.;
	}
	const FNumericProperty* Number = CastField<FNumericProperty>(Path->Last());
	return Number->IsFloatingPoint() ? Number->GetFloatingPointPropertyValue(Data) : double(Number->GetSignedIntPropertyValue(Data));
}
