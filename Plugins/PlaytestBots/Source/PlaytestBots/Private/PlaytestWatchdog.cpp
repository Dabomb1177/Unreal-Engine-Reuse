#include "PlaytestWatchdog.h"

#include "HAL/PlatformMisc.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "HAL/RunnableThread.h"

FPlaytestWatchdog::FPlaytestWatchdog(double InPatience, TFunction<void()> InOnHang)
	: Patience(InPatience), OnHang(MoveTemp(InOnHang)), LastBeat(FPlatformTime::Seconds())
{
	Thread.Reset(FRunnableThread::Create(this, TEXT("PlaytestWatchdog")));
}

FPlaytestWatchdog::~FPlaytestWatchdog()
{
	if (Thread)
	{
		Thread->Kill(true); // Calls Stop() and waits.
	}
}

void FPlaytestWatchdog::Beat()
{
	LastBeat = FPlatformTime::Seconds();
}

uint32 FPlaytestWatchdog::Run()
{
	while (!bStop)
	{
		FPlatformProcess::Sleep(0.5f);
		if (FPlatformMisc::IsDebuggerPresent())
		{
			Beat(); // Somebody is looking at it.
		}
		else if (FPlatformTime::Seconds() - LastBeat > Patience)
		{
			OnHang();
			return 0;
		}
	}
	return 0;
}
