#pragma once

#include "CoreMinimal.h"
#include "HAL/Runnable.h"
#include "Templates/UniquePtr.h"

#include <atomic>

class FRunnableThread;

/** Watches the game from a thread of its own. A game that stops responding would keep whoever waits for the playtest waiting for ever. */
class FPlaytestWatchdog : public FRunnable
{
public:
	/** OnHang is called on that thread, once, when Beat() was not called for so many seconds. */
	FPlaytestWatchdog(double InPatience, TFunction<void()> InOnHang);
	virtual ~FPlaytestWatchdog() override;

	void Beat();

private:
	virtual uint32 Run() override;
	virtual void Stop() override { bStop = true; }

	const double Patience;
	const TFunction<void()> OnHang;
	std::atomic<double> LastBeat;
	std::atomic<bool> bStop{false};
	TUniquePtr<FRunnableThread> Thread;
};
