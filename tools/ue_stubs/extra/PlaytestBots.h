// Classes for Plugins/PlaytestBots that UEStub.h lacks or only names. Members of its classes are in PlaytestBots.members.
#pragma once

#include <atomic>

using FTickerDelegate = TStubDelegate<bool, float>;
class FTSTicker { public: struct FDelegateHandle { }; static FTSTicker& GetCoreTicker(); FDelegateHandle AddTicker(const FTickerDelegate&, float = 0.f); static void RemoveTicker(FDelegateHandle); };
struct FPlatformMemoryStats { uint64 UsedPhysical; };
struct FPlatformMemory { static FPlatformMemoryStats GetStats(); };
struct FPlatformMisc { static void RequestExitWithStatus(bool Force, uint8 ReturnCode, const TCHAR* CallSite = nullptr); static bool IsDebuggerPresent(); };
struct FPlatformProcess { static uint32 GetCurrentProcessId(); static bool IsApplicationRunning(uint32 ProcessId); static const TCHAR* ComputerName(); static void Sleep(float Seconds); };
class FOutputDeviceRedirector { public: void Flush(); };
extern FOutputDeviceRedirector* GLog;
class FRunnable { public: virtual ~FRunnable(); virtual bool Init(); virtual uint32 Run() = 0; virtual void Stop(); virtual void Exit(); };
class FRunnableThread { public: static FRunnableThread* Create(FRunnable* InRunnable, const TCHAR* ThreadName, uint32 InStackSize = 0); virtual bool Kill(bool bShouldWait = true) = 0; virtual ~FRunnableThread(); };

class FProperty { public: FString GetName() const; template <class T> const T* ContainerPtrToValuePtr(const void*, int32 = 0) const; };
class FBoolProperty : public FProperty { public: bool GetPropertyValue(const void*) const; };
class FNumericProperty : public FProperty { public: bool IsFloatingPoint() const; int64 GetSignedIntPropertyValue(const void*) const; double GetFloatingPointPropertyValue(const void*) const; };
class FStructProperty : public FProperty { public: TObjectPtr<UScriptStruct> Struct; };
enum EFunctionFlags : uint32 { FUNC_BlueprintPure = 0x10000000, FUNC_Const = 0x40000000 };
constexpr EFunctionFlags operator|(EFunctionFlags A, EFunctionFlags B) { return EFunctionFlags(uint32(A) | uint32(B)); }
class UFunction : public UStruct { public: uint8 NumParms; uint16 ParmsSize; bool HasAnyFunctionFlags(EFunctionFlags FlagsToCheck) const; FProperty* GetReturnProperty() const; };
template <class T> const T* CastField(const FProperty*);
template <class T> T* FindFProperty(const UStruct*, FName);
template <class T> class TFieldIterator { public: explicit TFieldIterator(const UStruct*); explicit operator bool() const; TFieldIterator& operator++(); T* operator*() const; T* operator->() const; };
void GetObjectsWithOuter(const UObject* Outer, TArray<UObject*>& Results, bool bIncludeNestedObjects = true);

class UPlayer : public UObject { public: TObjectPtr<APlayerController> PlayerController; };
class ULocalPlayer : public UPlayer { public: template <class T> static T* GetSubsystem(const ULocalPlayer* LocalPlayer); };
class UGameViewportClient : public UObject { public: int32 MaxSplitscreenPlayers; };
class UInputComponent : public UActorComponent { };
class UInputAction : public UDataAsset { };
class UInputModifier; class UInputTrigger;
struct FInputActionValue { explicit FInputActionValue(bool); };
struct FEnhancedInputActionEventBinding { const UInputAction* GetAction() const; };
class UEnhancedInputComponent : public UInputComponent { public: const TArray<TUniquePtr<FEnhancedInputActionEventBinding>>& GetActionEventBindings() const; };
class UEnhancedInputLocalPlayerSubsystem : public ULocalPlayerSubsystem { public: virtual void InjectInputForAction(const UInputAction* Action, FInputActionValue RawValue, const TArray<UInputModifier*>& Modifiers, const TArray<UInputTrigger*>& Triggers); };
