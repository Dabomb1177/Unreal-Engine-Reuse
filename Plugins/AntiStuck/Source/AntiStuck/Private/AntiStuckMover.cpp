#include "AntiStuckMover.h"

#include "Components/ActorComponent.h"
#include "GameFramework/Actor.h"
#include "UObject/Class.h"
#include "UObject/UnrealType.h"

namespace
{
/** Room for the parameters of a call. A function that needs more is not one of those looked for. */
struct FCall
{
	static constexpr int32 Size = 128;
	alignas(16) uint8 Bytes[Size] = {};
};

/** Calls Visit for each parameter, the result included. */
template <class TVisit>
void ForEachParameter(const UFunction& Function, TVisit&& Visit)
{
	int32 Left = Function.NumParms; // What follows them are the local variables of a Blueprint.
	for (TFieldIterator<FProperty> It(&Function); It && Left > 0; ++It, --Left)
	{
		Visit(**It);
	}
}

/** The parameters of GetWantedMove. A Blueprint has its answer among them, and numbers of double precision. */
struct FWantedMove
{
	const FStructProperty* Velocity = nullptr;
	const FStructProperty* Next = nullptr;
	const FProperty* Remaining = nullptr;
	const FBoolProperty* Answer = nullptr;

	explicit FWantedMove(const UFunction& Function)
	{
		bool bOthers = Function.ParmsSize > FCall::Size;
		ForEachParameter(Function, [&](const FProperty& Each)
		{
			const FStructProperty* Struct = CastField<FStructProperty>(&Each);
			const FBoolProperty* Bool = CastField<FBoolProperty>(&Each);
			const bool bNumber = CastField<FFloatProperty>(&Each) || CastField<FDoubleProperty>(&Each);
			const bool bVector = Struct && Struct->Struct == TBaseStructure<FVector>::Get();
			bOthers |= !Each.HasAnyPropertyFlags(CPF_OutParm);
			if (bVector && !Next)
			{
				(Velocity ? Next : Velocity) = Struct;
			}
			else if (bNumber && !Remaining)
			{
				Remaining = &Each;
			}
			else if (Bool && !Answer)
			{
				Answer = Bool;
			}
			else
			{
				bOthers = true;
			}
		});
		bRight = !bOthers && Next && Remaining && Answer;
	}
	bool bRight = false;
};

/** The only parameter of the function, if that is its type. */
template <class TProperty>
const TProperty* OnlyParameter(const UFunction& Function)
{
	const TProperty* Found = nullptr;
	ForEachParameter(Function, [&Found](const FProperty& Each) { Found = CastField<TProperty>(&Each); });
	return Function.NumParms == 1 && Function.ParmsSize <= FCall::Size ? Found : nullptr;
}
}

void FAntiStuckMover::Find(const AActor& Character)
{
	const int32 Num = Character.GetComponents().Num();
	if (Num == NumComponents && !Component.IsStale())
	{
		return;
	}
	NumComponents = Num;
	UActorComponent* const Before = Component.Get();
	if (Before && Before->GetOwner() == &Character)
	{
		return;
	}
	Component = nullptr;
	bTold = false;
	for (UActorComponent* Candidate : Character.GetComponents())
	{
		if (Candidate && Use(*Candidate))
		{
			return;
		}
	}
}

bool FAntiStuckMover::Use(UActorComponent& Candidate)
{
	UFunction* const Wanted = Candidate.FindFunction(TEXT("GetWantedMove"));
	UFunction* const Told = Candidate.FindFunction(TEXT("SetMovedByOthers"));
	if (!Wanted || !Told || !FWantedMove(*Wanted).bRight || !OnlyParameter<FBoolProperty>(*Told))
	{
		return false;
	}
	UFunction* const Goal = Candidate.FindFunction(TEXT("GetTarget"));
	const FObjectProperty* const Result = Goal ? OnlyParameter<FObjectProperty>(*Goal) : nullptr;
	const bool bActor = Result && Result->HasAnyPropertyFlags(CPF_OutParm) && Result->PropertyClass->IsChildOf(AActor::StaticClass());
	Component = &Candidate;
	WantedMove = Wanted;
	MovedByOthers = Told;
	Target = bActor ? Goal : nullptr;
	return true;
}

bool FAntiStuckMover::Ask(FVector& Velocity, FVector& Next, double& Remaining) const
{
	UActorComponent* const Mover = Component.Get();
	if (!Mover)
	{
		return false;
	}
	FCall Call;
	Mover->ProcessEvent(WantedMove, Call.Bytes);
	const FWantedMove Move(*WantedMove);
	if (!Move.Answer->GetPropertyValue(Move.Answer->ContainerPtrToValuePtr<uint8>(Call.Bytes)))
	{
		return false;
	}
	Velocity = *Move.Velocity->ContainerPtrToValuePtr<FVector>(Call.Bytes);
	Next = *Move.Next->ContainerPtrToValuePtr<FVector>(Call.Bytes);
	Remaining = CastField<FFloatProperty>(Move.Remaining) ? *Move.Remaining->ContainerPtrToValuePtr<float>(Call.Bytes)
		: *Move.Remaining->ContainerPtrToValuePtr<double>(Call.Bytes);
	return !Velocity.ContainsNaN() && !Next.ContainsNaN();
}

const AActor* FAntiStuckMover::GetTarget() const
{
	UActorComponent* const Mover = Target ? Component.Get() : nullptr;
	if (!Mover)
	{
		return nullptr;
	}
	FCall Call;
	Mover->ProcessEvent(Target, Call.Bytes);
	const FObjectProperty* const Result = OnlyParameter<FObjectProperty>(*Target);
	return Cast<AActor>(Result->GetObjectPropertyValue(Result->ContainerPtrToValuePtr<uint8>(Call.Bytes)));
}

void FAntiStuckMover::SetMovedByOthers(bool bOthers)
{
	UActorComponent* const Mover = Component.Get();
	if (!Mover || bOthers == bTold)
	{
		return;
	}
	bTold = bOthers;
	FCall Call;
	const FBoolProperty* const Others = OnlyParameter<FBoolProperty>(*MovedByOthers);
	Others->SetPropertyValue(Others->ContainerPtrToValuePtr<uint8>(Call.Bytes), bOthers);
	Mover->ProcessEvent(MovedByOthers, Call.Bytes);
}
