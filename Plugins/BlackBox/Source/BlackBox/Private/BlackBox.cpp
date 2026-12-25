#include "BlackBox.h"

#include "BlackBoxSession.h"
#include "BlackBoxSubsystem.h"
#include "CoreGlobals.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"

namespace
{
thread_local int64 CurrentCause = 0;
}

FBlackBox FBlackBox::For(const UObject* WorldContext)
{
#if BLACKBOX_ENABLED
	if (!ensureMsgf(IsInGameThread(), TEXT("Get the FBlackBox on the game thread and give a copy to the other thread")))
	{
		return FBlackBox();
	}
	const UWorld* World = WorldContext ? WorldContext->GetWorld() : nullptr;
	const UGameInstance* Game = World ? World->GetGameInstance() : nullptr;
	if (UBlackBoxSubsystem* Subsystem = Game ? Game->GetSubsystem<UBlackBoxSubsystem>() : nullptr)
	{
		return Subsystem->Current();
	}
#endif
	return FBlackBox();
}

int64 FBlackBox::Record(FName Name, const UObject* About, TConstArrayView<FBlackBoxValue> Values, bool bImportant, int64 Cause) const
{
#if BLACKBOX_ENABLED
	return Session ? Session->Record(Name, About, Values, nullptr, -1, bImportant, Cause) : 0;
#else
	return 0;
#endif
}

int64 FBlackBox::Decide(FName Name, const UObject* About, TConstArrayView<FBlackBoxValue> Inputs, const TArray<FBlackBoxOption>& Options,
	int32 Chosen, int64 Cause) const
{
#if BLACKBOX_ENABLED
	return Session ? Session->Record(Name, About, Inputs, &Options, Chosen, false, Cause) : 0;
#else
	return 0;
#endif
}

void FBlackBox::SetName(const UObject* Thing, const FString& Name) const
{
#if BLACKBOX_ENABLED
	if (Session)
	{
		Session->SetName(Thing, Name);
	}
#endif
}

FBlackBoxCause::FBlackBoxCause(int64 Event) : Before(CurrentCause)
{
	CurrentCause = Event;
}

FBlackBoxCause::~FBlackBoxCause()
{
	CurrentCause = Before;
}

int64 FBlackBoxCause::Current()
{
	return CurrentCause;
}
