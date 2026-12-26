#include "RoundDirectorSigns.h"

#include "Components/ActorComponent.h"
#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "UObject/Class.h"
#include "UObject/UnrealType.h"

namespace
{
struct FAnswer
{
	bool bGiven = false;
	bool bYes = false;
	double Number = 0.;
};

/** Calls a function that takes nothing and answers with one bool, and perhaps with a number and vectors. */
FAnswer Ask(UActorComponent& Component, const TCHAR* Name)
{
	constexpr int32 Room = 128;
	UFunction* const Function = Component.FindFunction(Name);
	if (!Function || Function->ParmsSize > Room)
	{
		return {};
	}
	const FBoolProperty* Yes = nullptr;
	const FProperty* Number = nullptr;
	int32 Left = Function->NumParms; // What follows them are the local variables of a Blueprint.
	for (TFieldIterator<FProperty> It(Function); It && Left > 0; ++It, --Left)
	{
		const FStructProperty* Struct = CastField<FStructProperty>(*It);
		const bool bVector = Struct && Struct->Struct == TBaseStructure<FVector>::Get();
		const bool bNumber = CastField<FFloatProperty>(*It) || CastField<FDoubleProperty>(*It);
		const FBoolProperty* Bool = CastField<FBoolProperty>(*It);
		if (!It->HasAnyPropertyFlags(CPF_OutParm) || (Bool && Yes) || !(Bool || bVector || bNumber))
		{
			return {}; // Another function that happens to have this name.
		}
		Yes = Bool ? Bool : Yes;
		Number = bNumber ? *It : Number;
	}
	if (!Yes)
	{
		return {};
	}
	alignas(16) uint8 Bytes[Room] = {};
	Component.ProcessEvent(Function, Bytes);
	FAnswer Answer;
	Answer.bGiven = true;
	Answer.bYes = Yes->GetPropertyValue(Yes->ContainerPtrToValuePtr<uint8>(Bytes));
	if (Number)
	{
		Answer.Number = CastField<FFloatProperty>(Number) ? *Number->ContainerPtrToValuePtr<float>(Bytes) : *Number->ContainerPtrToValuePtr<double>(Bytes);
	}
	return Answer;
}
}

reuse::rounddirector::EnemySigns RoundDirectorSigns::Read(const AActor& Enemy)
{
	reuse::rounddirector::EnemySigns Signs;
	for (UActorComponent* Component : Enemy.GetComponents())
	{
		if (!Component)
		{
			continue;
		}
		if (const FAnswer Move = Ask(*Component, TEXT("GetWantedMove")); Move.bGiven)
		{
			Signs.bSteered = true;
			Signs.bWantsToMove |= Move.bYes;
			Signs.Remaining = Move.Number;
		}
		Signs.bBeingFreed |= Ask(*Component, TEXT("IsRecovering")).bYes;
		const FAnswer GivenUp = Ask(*Component, TEXT("HasGivenUp"));
		Signs.bWatched |= GivenUp.bGiven;
		Signs.bGivenUp |= GivenUp.bYes;
		Signs.bQueued |= Ask(*Component, TEXT("IsQueued")).bYes;
	}
	return Signs;
}
