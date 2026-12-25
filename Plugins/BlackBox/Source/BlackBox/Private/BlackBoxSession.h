#pragma once

#include "BlackBox.h"

#if BLACKBOX_ENABLED

#include "Core/BlackBoxCrash.h"
#include "Core/BlackBoxRecorder.h"
#include "HAL/Runnable.h"
#include "Misc/OutputDevice.h"
#include "UObject/ObjectKey.h"

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>

class FRunnableThread;

DECLARE_LOG_CATEGORY_EXTERN(LogBlackBox, Log, All);

/** Recordings are files in Saved/BlackBox. */
class FBlackBoxFolder final : public reuse::blackbox::Storage
{
public:
	FBlackBoxFolder();
	virtual ~FBlackBoxFolder() override;
	virtual bool Append(const std::string& Name, std::span<const std::uint8_t> Data) override;
	virtual void Close(const std::string& Name) override;
	virtual bool Remove(const std::string& Name) override;
	virtual std::vector<reuse::blackbox::StoredFile> List() override;

	const FString Path;

private:
	FString FullName(const std::string& Name) const;

	TMap<FString, FArchive*> Open;
};

/**
 * One recording. Everything but Finish may be called from any thread. Its own thread writes the files, so that
 * a slow disk does not hold up the game, and the last events before it hangs or crashes are saved too.
 */
class FBlackBoxSession final : private FRunnable, private FOutputDevice
{
public:
	explicit FBlackBoxSession(const FString& InRole);
	virtual ~FBlackBoxSession() override;
	/** Completes the files. Events that come later are ignored. */
	void Finish();

	reuse::blackbox::TimeUs Now() const;
	int64 Record(FName Name, const UObject* About, TConstArrayView<FBlackBoxValue> Values, const TArray<FBlackBoxOption>* Options,
		int32 Chosen, bool bImportant, int64 Cause);
	int64 Record(reuse::blackbox::TypeId Type, uint64 Entity, std::initializer_list<reuse::blackbox::Value> Values);
	/** The number of what events about this object are about. Names it the first time. 0 for null. */
	uint64 Find(const UObject* Thing);
	void SetName(const UObject* Thing, const FString& Name);
	/** The class name without BP_ and _C. */
	static std::string KindOf(const UObject& Thing);
	/** Forgets objects that no longer exist. Call it now and then on the game thread. */
	void Sweep();
	void HidePlayers(const TArray<FString>& Names);
	void Sync(const FString& ServerSession, int64 ServerTime, double RoundTripMs);
	/** Notes what the server's recording calls this. */
	void SameAs(const UObject* Thing, const FString& ServerSession, uint64 Theirs);
	FString Ask(const FString& Question);
	/** Without this for five seconds, the game is reported as stalled. */
	void NoteFrame() { LastFrame = Now(); }

	const FString Role;
	const bool bAlone; // no network
	const FString Id;
	const FString Stem;
	FBlackBoxFolder Folder;
	const double Started;
	reuse::blackbox::Recorder Core;

	struct
	{
		reuse::blackbox::TypeId Players, Spawn, End, Position, Damage, Frame, Hitch, Stall, Crash, LogError, LogErrorBurst, LogWarning;
	} Types;

private:
	struct FKnownType
	{
		FName Name;
		bool bDecision;
		TArray<TPair<FName, EBlackBoxKind>> Fields;
		reuse::blackbox::TypeId Number;
	};
	struct FKeyHash
	{
		std::size_t operator()(const TObjectKey<UObject>& Key) const { return GetTypeHash(Key); }
	};

	virtual uint32 Run() override;
	virtual void Stop() override;
	virtual void Serialize(const TCHAR* Text, ELogVerbosity::Type Verbosity, const FName& Category) override;
	virtual bool CanBeUsedOnAnyThread() const override { return true; }
	virtual bool CanBeUsedOnMultipleThreads() const override { return true; }
	void SaveCrash();
	reuse::blackbox::TypeId FindType(FName Name, TConstArrayView<FBlackBoxValue> Values, bool bDecision, bool bImportant);

	std::shared_mutex Lock; // for the two maps
	std::unordered_map<TObjectKey<UObject>, uint64, FKeyHash> Things;
	std::unordered_multimap<uint32, FKnownType> KnownTypes;
	uint64 LastThing = 0;

	FRunnableThread* Thread = nullptr;
	std::mutex WakeLock;
	std::condition_variable Wake;
	bool bStop = false; // guarded by WakeLock
	std::atomic<bool> bFinished{false};
	std::atomic<int64> LastFrame{0};
	std::atomic<int64> ErrorSecond{0};
	std::atomic<int32> ErrorsThisSecond{0};
	reuse::blackbox::CrashNote Crash;
	FDelegateHandle CrashHandle;
	std::vector<std::string> AlwaysHidden;
};

#endif
