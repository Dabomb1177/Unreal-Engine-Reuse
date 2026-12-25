// What Plugins/BlackBox needs beyond UEStub.h. Written from knowledge of the public API.
#pragma once

using FOnActorSpawned = TStubMulticast<AActor*>;

namespace ELogVerbosity { enum Type : uint8 { NoLogging, Fatal, Error, Warning, Display, Log, Verbose, VeryVerbose, All = VeryVerbose, NumVerbosity, VerbosityMask = 0xf }; }
class FOutputDevice { public: virtual ~FOutputDevice(); virtual void Serialize(const TCHAR* V, ELogVerbosity::Type Verbosity, const FName& Category) = 0; virtual void Flush(); virtual bool CanBeUsedOnAnyThread() const; virtual bool CanBeUsedOnMultipleThreads() const; };
class FOutputDeviceRedirector : public FOutputDevice { public: void AddOutputDevice(FOutputDevice*); void RemoveOutputDevice(FOutputDevice*); };
extern FOutputDeviceRedirector* GLog;
extern TCHAR GErrorHist[16384];
bool IsInGameThread();
struct FCoreDelegates { static FSimpleMulticastDelegate OnHandleSystemError; };

enum EThreadPriority { TPri_Normal, TPri_AboveNormal, TPri_BelowNormal, TPri_Highest, TPri_Lowest };
class FRunnable { public: virtual ~FRunnable(); virtual bool Init(); virtual uint32 Run() = 0; virtual void Stop(); virtual void Exit(); };
class FRunnableThread { public: virtual ~FRunnableThread(); static FRunnableThread* Create(FRunnable*, const TCHAR* Name, uint32 StackSize = 0, EThreadPriority = TPri_Normal); virtual void WaitForCompletion() = 0; };

using FTickerDelegate = TStubDelegate<bool, float>;
struct FTSTicker { struct FDelegateHandle { }; static FTSTicker& GetCoreTicker(); FDelegateHandle AddTicker(const FTickerDelegate&, float = 0.f); static void RemoveTicker(FDelegateHandle); };

struct FPlatformProcess { static const TCHAR* ComputerName(); static const TCHAR* UserName(bool bOnlyAlphaNumeric = true); };
