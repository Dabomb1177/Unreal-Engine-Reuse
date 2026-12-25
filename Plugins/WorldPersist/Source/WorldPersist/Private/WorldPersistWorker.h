#pragma once

#include "CoreMinimal.h"
#include "Core/PersistSlots.h"
#include "HAL/CriticalSection.h"
#include "Misc/ScopeLock.h"
#include "Tasks/Pipe.h"
#include "WorldPersistFiles.h"

/** Does everything with the disk, in order, on other threads. Knows nothing about UObjects. */
class FWorldPersistWorker
{
public:
	FWorldPersistWorker(const FString& Root, const reuse::worldpersist::VaultOptions& Options) : Files(Root), Vault(Files, Options) {}
	~FWorldPersistWorker() { Pipe.WaitUntilEmpty(); }

	/** Job(Vault) runs on another thread. Then(Result) runs on the game thread, in Poll. */
	template <class JobType, class ThenType> void Run(JobType Job, ThenType Then)
	{
		Pipe.Launch(TEXT("WorldPersist"), [this, Job = MoveTemp(Job), Then = MoveTemp(Then)]() mutable
		{
			auto Result = Job(Vault);
			FScopeLock Lock(&Mutex);
			Finished.Add([Result = MoveTemp(Result), Then = MoveTemp(Then)]() mutable { Then(Result); });
		}, UE::Tasks::ETaskPriority::BackgroundNormal);
	}

	void Poll()
	{
		TArray<TUniqueFunction<void()>> Ready;
		{
			FScopeLock Lock(&Mutex);
			Swap(Ready, Finished);
		}
		for (TUniqueFunction<void()>& Then : Ready)
		{
			Then();
		}
	}

	void Wait()
	{
		Pipe.WaitUntilEmpty();
		Poll();
	}

	/** For the game thread, once earlier jobs are done. */
	reuse::worldpersist::SlotVault& WaitForVault()
	{
		Wait();
		return Vault;
	}

private:
	FWorldPersistFiles Files;
	reuse::worldpersist::SlotVault Vault;
	FCriticalSection Mutex;
	TArray<TUniqueFunction<void()>> Finished;
	UE::Tasks::FPipe Pipe{TEXT("WorldPersist")};
};
