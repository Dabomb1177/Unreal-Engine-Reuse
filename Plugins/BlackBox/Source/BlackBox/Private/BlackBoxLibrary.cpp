#include "BlackBoxLibrary.h"

#include "BlackBoxSubsystem.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"

namespace
{
UBlackBoxSubsystem* FindSubsystem(const UObject* WorldContext)
{
	const UWorld* World = WorldContext ? WorldContext->GetWorld() : nullptr;
	const UGameInstance* Game = World ? World->GetGameInstance() : nullptr;
	return Game ? Game->GetSubsystem<UBlackBoxSubsystem>() : nullptr;
}
}

int64 UBlackBoxLibrary::RecordEvent(const UObject* WorldContextObject, FName Event, const UObject* About, const TArray<FBlackBoxValue>& Values,
	bool bImportant, int64 Cause)
{
	return FBlackBox::For(WorldContextObject).Record(Event, About, Values, bImportant, Cause);
}

int64 UBlackBoxLibrary::RecordDecision(const UObject* WorldContextObject, FName Decision, const UObject* About, const TArray<FBlackBoxValue>& Inputs,
	const TArray<FBlackBoxOption>& Options, int32 Chosen, int64 Cause)
{
	return FBlackBox::For(WorldContextObject).Decide(Decision, About, Inputs, Options, Chosen, Cause);
}

void UBlackBoxLibrary::TrackActor(AActor* Actor)
{
	if (UBlackBoxSubsystem* Subsystem = FindSubsystem(Actor))
	{
		Subsystem->Track(Actor);
	}
}

void UBlackBoxLibrary::SetBlackBoxName(const UObject* WorldContextObject, const UObject* Thing, const FString& Name)
{
	FBlackBox::For(WorldContextObject).SetName(Thing, Name);
}

FString UBlackBoxLibrary::AskBlackBox(const UObject* WorldContextObject, const FString& Question)
{
	UBlackBoxSubsystem* Subsystem = FindSubsystem(WorldContextObject);
	return Subsystem ? Subsystem->Ask(Question) : FString(TEXT("{\"ok\": false, \"error\": \"recording is off\"}"));
}
