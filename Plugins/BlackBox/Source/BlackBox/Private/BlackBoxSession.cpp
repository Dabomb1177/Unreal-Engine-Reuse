#include "BlackBoxSession.h"

#if BLACKBOX_ENABLED

#include "BlackBoxSettings.h"
#include "Components/ActorComponent.h"
#include "Core/BlackBoxQuery.h"
#include "CoreGlobals.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Controller.h"
#include "GameFramework/Pawn.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "HAL/RunnableThread.h"
#include "Misc/CoreDelegates.h"
#include "Misc/DateTime.h"
#include "Misc/Guid.h"
#include "Misc/OutputDeviceRedirector.h"
#include "Misc/Paths.h"

#include <chrono>
#include <cstdlib>
#include <limits>
#include <thread>

DEFINE_LOG_CATEGORY(LogBlackBox);

using namespace reuse::blackbox;

namespace
{
constexpr double DrainSeconds = 0.25;
constexpr TimeUs StallAfter = 5'000'000;
constexpr int32 MaxErrorsPerSecond = 50;
constexpr int32 CrashMilliseconds = 1500; // how long a crash may be held up to save the last events

/** Recordings that this process has started. Each gets its own range of event numbers; see RecorderConfig. */
std::atomic<uint64> Recordings{0};
std::atomic<bool> bToldOfTooMuch{false};

/** Once is enough: this is a mistake in the code that records, and it repeats. */
void TellOfTooMuch(FName Event, const TCHAR* Problem)
{
	if (!bToldOfTooMuch.exchange(true))
	{
		UE_LOG(LogBlackBox, Warning, TEXT("\"%s\" is not recorded: %s"), *Event.ToString(), Problem);
	}
}

std::string ToUtf8(const TCHAR* Text, int32 Size)
{
	const FTCHARToUTF8 Converted(Text, Size);
	return std::string(Converted.Get(), std::size_t(Converted.Length()));
}
std::string ToUtf8(const FString& Text) { return ToUtf8(*Text, Text.Len()); }

FString FromUtf8(std::string_view Text)
{
	const FUTF8ToTCHAR Converted(Text.data(), int32(Text.size()));
	return FString(Converted.Length(), Converted.Get());
}

const UObject* Subject(const UObject* About)
{
	if (const UActorComponent* Component = Cast<UActorComponent>(About))
	{
		About = Component->GetOwner() ? static_cast<const UObject*>(Component->GetOwner()) : About;
	}
	if (const AController* Controller = Cast<AController>(About))
	{
		About = Controller->GetPawn() ? static_cast<const UObject*>(Controller->GetPawn()) : About;
	}
	return About;
}

std::int64_t UtcMilliseconds()
{
	return (FDateTime::UtcNow().GetTicks() - 621'355'968'000'000'000) / 10'000; // from the year 1 to 1970
}

RecorderConfig MakeConfig(const FString& Role, const FString& Id)
{
	const std::size_t Memory = std::size_t(FMath::Clamp(GetDefault<UBlackBoxSettings>()->MemoryMegabytes, 1, 256)) << 20;
	RecorderConfig Config;
	Config.Recording = std::strtoull(ToUtf8(Id).c_str(), nullptr, 16);
	Config.FirstEvent = Recordings++ % 100'000 * 1'000'000'000;
	Config.Role = ToUtf8(Role);
	Config.StartedUtcMs = UtcMilliseconds();
	Config.App = ToUtf8(FPaths::GetBaseFilename(FPaths::GetPath(FPaths::ConvertRelativePathToFull(FPaths::ProjectDir()))));
	Config.DetailMemory = Memory / 3 * 2;
	Config.MainMemory = Memory / 3;
	return Config;
}

StorageConfig MakeStorageConfig(const FString& Stem)
{
	StorageConfig Config;
	Config.Stem = ToUtf8(Stem);
	Config.MaxTotalBytes = std::uint64_t(FMath::Max(16, GetDefault<UBlackBoxSettings>()->MaxFolderMegabytes)) << 20;
	Config.MaxFileBytes = std::min<std::uint64_t>(Config.MaxFileBytes, Config.MaxTotalBytes / 8);
	return Config;
}
}

FBlackBoxFolder::FBlackBoxFolder()
	: Path(FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectSavedDir(), FString(TEXT("BlackBox")))))
{
	IFileManager::Get().MakeDirectory(*Path, true);
}

FBlackBoxFolder::~FBlackBoxFolder()
{
	for (const auto& File : Open)
	{
		delete File.Value;
	}
}

FString FBlackBoxFolder::FullName(const std::string& Name) const
{
	return FPaths::Combine(Path, FromUtf8(Name));
}

bool FBlackBoxFolder::Append(const std::string& Name, std::span<const std::uint8_t> Data)
{
	const FString File = FullName(Name);
	FArchive*& Writer = Open.FindOrAdd(File);
	if (!Writer)
	{
		Writer = IFileManager::Get().CreateFileWriter(*File, FILEWRITE_Append | FILEWRITE_AllowRead);
		if (!Writer)
		{
			return false;
		}
	}
	Writer->Serialize(const_cast<std::uint8_t*>(Data.data()), int64(Data.size()));
	Writer->Flush();
	return !Writer->IsError();
}

void FBlackBoxFolder::Close(const std::string& Name)
{
	const FString File = FullName(Name);
	if (FArchive** Writer = Open.Find(File))
	{
		delete *Writer;
		Open.Remove(File);
	}
}

bool FBlackBoxFolder::Remove(const std::string& Name)
{
	return IFileManager::Get().Delete(*FullName(Name));
}

std::vector<StoredFile> FBlackBoxFolder::List()
{
	TArray<FString> Names;
	IFileManager& Files = IFileManager::Get();
	Files.FindFiles(Names, *FPaths::Combine(Path, FString(TEXT("*.bbox"))), true, false);
	std::vector<StoredFile> Result;
	for (const FString& Name : Names)
	{
		const FString File = FPaths::Combine(Path, Name);
		Result.push_back({ToUtf8(Name), std::uint64_t(FMath::Max<int64>(0, Files.FileSize(*File))), double(Files.GetFileAgeSeconds(*File))});
	}
	return Result;
}

FBlackBoxSession::FBlackBoxSession(const FString& InRole)
	: Role(InRole)
	, bAlone(InRole == TEXT("standalone"))
	, Id(FGuid::NewGuid().ToString().Left(12))
	, Stem(FDateTime::UtcNow().ToString(TEXT("%Y%m%d-%H%M%S")) + TEXT("-") + InRole + TEXT("-") + Id.Left(4))
	, Started(FPlatformTime::Seconds())
	, Core(MakeConfig(Role, Id), &Folder, MakeStorageConfig(Stem))
{
	const UBlackBoxSettings& Settings = *GetDefault<UBlackBoxSettings>();
	using enum Kind;
	const Lane Main = Lane::Main;
	Types.Players = Core.Register({"players", {{"count", Int}}, Main});
	Types.Spawn = Core.Register({"spawn", {{"position", Position}, {"placed", Bool}}, Main});
	Types.End = Core.Register({"end", {{"reason", Text}, {"position", Position}}, Main});
	Types.Position = Core.Register({"position", {{"position", Position}, {"speed", Float}}});
	Types.Damage = Core.Register({"damage", {{"amount", Float}, {"by", Entity}, {"with", Text}, {"damage_type", Text}, {"position", Position}}, Main});
	Types.Frame = Core.Register({"frame", {{"ms", Float}}});
	Types.Hitch = Core.Register({"hitch", {{"ms", Float}}, Main});
	Types.Stall = Core.Register({"stall", {{"seconds", Float}}, Main});
	Types.Crash = Core.Register({"crash", {{"text", Text}}, Main});
	Types.LogError = Core.Register({"log_error", {{"category", Text}, {"text", Text}}, Main});
	Types.LogErrorBurst = Core.Register({"log_error_burst", {{"category", Text}, {"text", Text}}, Lane::Detail, false, MaxErrorsPerSecond});
	Types.LogWarning = Core.Register({"log_warning", {{"category", Text}, {"text", Text}}, Lane::Detail, false, MaxErrorsPerSecond});

	// Both turn up in log messages, for example when a network session takes its name from them.
	for (const TCHAR* const Raw : {FPlatformProcess::ComputerName(), FPlatformProcess::UserName(false)})
	{
		const FString Name(Raw);
		if (Name != TEXT("root") && Name != TEXT("user") && Name != TEXT("admin")) // these are words, and nobody's name
		{
			AlwaysHidden.push_back(ToUtf8(Name));
		}
	}
	HidePlayers({});

	Thread = FRunnableThread::Create(this, TEXT("BlackBox"), 0, TPri_BelowNormal);
	CrashHandle = FCoreDelegates::OnHandleSystemError.AddLambda([this] { Crash.Tell(CrashMilliseconds); });
	if (GLog && (Settings.bRecordLogErrors || Settings.bRecordLogWarnings))
	{
		GLog->AddOutputDevice(this);
	}
}

FBlackBoxSession::~FBlackBoxSession()
{
	Finish();
}

void FBlackBoxSession::Finish()
{
	if (bFinished.exchange(true))
	{
		return;
	}
	if (GLog)
	{
		GLog->RemoveOutputDevice(this);
	}
	FCoreDelegates::OnHandleSystemError.Remove(CrashHandle);
	Stop();
	if (Thread)
	{
		Thread->WaitForCompletion();
		delete Thread;
		Thread = nullptr;
	}
	Core.Close(Now());
}

void FBlackBoxSession::Stop()
{
	{
		const std::scoped_lock Guard(WakeLock);
		bStop = true;
	}
	Wake.notify_all();
}

uint32 FBlackBoxSession::Run()
{
	Core.PrepareThread();
	Crash.Watch(true);
	bool bStalled = false, bStorageStopped = false;
	std::unique_lock Guard(WakeLock);
	while (!Wake.wait_for(Guard, std::chrono::duration<double>(DrainSeconds), [this] { return bStop; }))
	{
		Guard.unlock();
		if (Crash.Crashed())
		{
			SaveCrash();
			return 0;
		}
		const TimeUs Quiet = Now() - LastFrame;
		if (Quiet > StallAfter && !bStalled)
		{
			Record(Types.Stall, 0, {Value::OfFloat(double(Quiet) / 1e6)});
		}
		bStalled = Quiet > StallAfter;
		Core.Drain(Now());
		if (Core.Stats().bStorageStopped != bStorageStopped)
		{
			bStorageStopped = !bStorageStopped;
			UE_LOG(LogBlackBox, Warning, TEXT("%s: %s"), bStorageStopped ? TEXT("Cannot write; is the disk full? Trying again every 30 seconds")
				: TEXT("Writing again"), *Folder.Path);
		}
		Guard.lock();
	}
	Crash.Watch(false);
	return 0;
}

/** On the thread of this session, while the one that crashed waits. Whatever lock that one holds is never released. */
void FBlackBoxSession::SaveCrash()
{
	Record(Types.Crash, 0, {Value::OfText(ToUtf8(FString(GErrorHist).Left(int32(MaxText))))});
	for (int32 Waited = 0; Waited < CrashMilliseconds; Waited += 10)
	{
		if (Core.TryFlush(Now()))
		{
			Crash.Saved();
			return;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
}

void FBlackBoxSession::Serialize(const TCHAR* Text, ELogVerbosity::Type Verbosity, const FName& Category)
{
	if (Crash.Crashed())
	{
		return; // the engine logs the call stack now, on a thread that must not take any locks
	}
	const int32 Level = int32(Verbosity) & int32(ELogVerbosity::VerbosityMask);
	const UBlackBoxSettings& Settings = *GetDefault<UBlackBoxSettings>();
	const bool bError = Level == ELogVerbosity::Error || Level == ELogVerbosity::Fatal;
	if (bError ? !Settings.bRecordLogErrors : Level != ELogVerbosity::Warning || !Settings.bRecordLogWarnings)
	{
		return;
	}
	TypeId Type = Types.LogWarning;
	if (bError)
	{
		const int64 Second = Now() / 1'000'000;
		if (ErrorSecond.exchange(Second) != Second)
		{
			ErrorsThisSecond = 0;
		}
		Type = ErrorsThisSecond++ < MaxErrorsPerSecond ? Types.LogError : Types.LogErrorBurst;
	}
	const std::string From = ToUtf8(Category.ToString()), Message = ToUtf8(FString(Text).Left(int32(MaxText)));
	Record(Type, 0, {Value::OfText(From), Value::OfText(Message)});
}

TimeUs FBlackBoxSession::Now() const
{
	return TimeUs((FPlatformTime::Seconds() - Started) * 1e6);
}

int64 FBlackBoxSession::Record(TypeId Type, uint64 Entity, std::initializer_list<Value> Values)
{
	return int64(Core.Record(Type, Now(), Entity, std::span(Values.begin(), Values.size()), EventId(FBlackBoxCause::Current())));
}

TypeId FBlackBoxSession::FindType(FName Name, TConstArrayView<FBlackBoxValue> Values, bool bDecision, bool bImportant)
{
	uint32 Hash = GetTypeHash(Name) + uint32(bDecision);
	for (const FBlackBoxValue& V : Values)
	{
		Hash = (Hash ^ (GetTypeHash(V.Name) + uint32(V.Kind))) * 0x01000193u;
	}
	const auto IsSame = [&](const FKnownType& Known)
	{
		if (Known.Name != Name || Known.bDecision != bDecision || Known.Fields.Num() != Values.Num())
		{
			return false;
		}
		for (int32 I = 0; I < Values.Num(); ++I)
		{
			if (Known.Fields[I].Key != Values[I].Name || Known.Fields[I].Value != Values[I].Kind)
			{
				return false;
			}
		}
		return true;
	};
	{
		const std::shared_lock Guard(Lock);
		for (auto [It, Last] = KnownTypes.equal_range(Hash); It != Last; ++It)
		{
			if (IsSame(It->second))
			{
				return It->second.Number;
			}
		}
	}
	constexpr Kind Kinds[] = {Kind::Float, Kind::Int, Kind::Bool, Kind::Text, Kind::Entity, Kind::Position};
	Schema Shape{ToUtf8(Name.ToString()), {}, bImportant ? Lane::Main : Lane::Detail, bDecision,
		std::uint32_t(FMath::Max(1, GetDefault<UBlackBoxSettings>()->MaxEventsPerSecond))};
	FKnownType Known{Name, bDecision, {}, 0};
	for (const FBlackBoxValue& V : Values)
	{
		Shape.Fields.push_back({ToUtf8(V.Name.ToString()), Kinds[int32(V.Kind)]});
		Known.Fields.Add(TPair<FName, EBlackBoxKind>(V.Name, V.Kind));
	}
	Known.Number = Core.Register(Shape);
	if (!Known.Number)
	{
		TellOfTooMuch(Name, TEXT("there are too many kinds of events. Put what varies into the values, not into the names"));
	}
	const std::unique_lock Guard(Lock);
	if (KnownTypes.size() < 8192) // more only when names are made up at run time; those are not worth remembering
	{
		KnownTypes.emplace(Hash, Known);
	}
	return Known.Number;
}

int64 FBlackBoxSession::Record(FName Name, const UObject* About, TConstArrayView<FBlackBoxValue> Values,
	const TArray<FBlackBoxOption>* Options, int32 Chosen, bool bImportant, int64 Cause)
{
	if (bFinished)
	{
		return 0;
	}
	if (Values.Num() > int32(MaxFields))
	{
		TellOfTooMuch(Name, TEXT("it has more than 32 values"));
		return 0;
	}
	// All texts of the event, one after the other. The room is reserved first, so views into it stay valid.
	std::string Texts;
	std::size_t Room = 0;
	for (const FBlackBoxValue& V : Values)
	{
		Room += std::size_t(V.Text.Len());
	}
	for (int32 I = 0; Options && I < Options->Num(); ++I)
	{
		Room += std::size_t((*Options)[I].Name.Len());
	}
	Texts.reserve(Room * 3);
	const auto Keep = [&Texts](const FString& Text)
	{
		const FTCHARToUTF8 Converted(*Text, FMath::Min(Text.Len(), int32(MaxText)));
		const std::size_t At = Texts.size();
		Texts.append(Converted.Get(), std::size_t(Converted.Length()));
		return std::string_view(Texts).substr(At);
	};

	Value Known[MaxFields];
	for (int32 I = 0; I < Values.Num(); ++I)
	{
		const FBlackBoxValue& V = Values[I];
		switch (V.Kind)
		{
		case EBlackBoxKind::Number: Known[I] = Value::OfFloat(V.Vector.X); break;
		case EBlackBoxKind::Whole: Known[I] = Value::OfInt(V.Whole); break;
		case EBlackBoxKind::Bool: Known[I] = Value::OfBool(V.Whole != 0); break;
		case EBlackBoxKind::Text: Known[I] = Value::OfText(Keep(V.Text)); break;
		case EBlackBoxKind::Thing: Known[I] = Value::OfEntity(Find(V.Thing)); break;
		case EBlackBoxKind::Position: Known[I] = Value::OfPosition(V.Vector.X, V.Vector.Y, V.Vector.Z); break;
		}
	}
	const TypeId Type = FindType(Name, Values, Options != nullptr, bImportant);
	const uint64 Entity = Find(About);
	const EventId Before = EventId(Cause ? Cause : FBlackBoxCause::Current());
	const std::span<const Value> Inputs(Known, std::size_t(Values.Num()));
	if (!Options)
	{
		return int64(Core.Record(Type, Now(), Entity, Inputs, Before));
	}
	std::vector<Option> Choices;
	std::vector<double> Weights;
	Choices.reserve(std::size_t(Options->Num()));
	Weights.reserve(std::size_t(Options->Num() * Values.Num()));
	for (const FBlackBoxOption& O : *Options)
	{
		Option& Choice = Choices.emplace_back();
		Choice.Name = Keep(O.Name);
		Choice.Score = O.bAvailable ? O.Score : std::numeric_limits<double>::quiet_NaN();
		if (O.Weights.Num() > 0)
		{
			const std::size_t First = Weights.size();
			for (const FBlackBoxValue& V : Values)
			{
				const double* Weight = O.Weights.Find(V.Name);
				Weights.push_back(Weight ? *Weight : 0);
			}
			Choice.Weights = std::span<const double>(Weights).subspan(First);
		}
	}
	return int64(Core.Decide(Type, Now(), Entity, Inputs, Choices, Options->IsValidIndex(Chosen) ? Chosen : -1, Before));
}

std::string FBlackBoxSession::KindOf(const UObject& Thing)
{
	FString Name = Thing.GetClass()->GetName();
	Name.RemoveFromEnd(TEXT("_C"));
	Name.RemoveFromStart(TEXT("BP_"));
	return ToUtf8(Name);
}

uint64 FBlackBoxSession::Find(const UObject* Thing)
{
	Thing = Subject(Thing);
	if (!Thing)
	{
		return 0;
	}
	const TObjectKey<UObject> Key(Thing);
	{
		const std::shared_lock Guard(Lock);
		if (const auto Known = Things.find(Key); Known != Things.end())
		{
			return Known->second;
		}
	}
	const std::unique_lock Guard(Lock);
	const auto [Known, bNew] = Things.try_emplace(Key, LastThing + 1);
	if (bNew)
	{
		++LastThing;
		Core.DefineEntity(LastThing, KindOf(*Thing), ToUtf8(Thing->GetName()));
	}
	return Known->second;
}

void FBlackBoxSession::SetName(const UObject* Thing, const FString& Name)
{
	if (const uint64 Entity = Find(Thing))
	{
		Core.DefineEntity(Entity, KindOf(*Subject(Thing)), ToUtf8(Name.Left(int32(MaxText))));
	}
}

void FBlackBoxSession::Sweep()
{
	const std::unique_lock Guard(Lock);
	std::erase_if(Things, [this](const auto& Known)
	{
		if (Known.first.ResolveObjectPtr())
		{
			return false;
		}
		Core.EndEntity(Known.second);
		return true;
	});
	if (!Thread) // a platform or a command line without threads
	{
		Core.Drain(Now());
	}
}

void FBlackBoxSession::HidePlayers(const TArray<FString>& Names)
{
	std::vector<std::string> All = AlwaysHidden;
	for (const FString& Name : Names)
	{
		All.push_back(ToUtf8(Name));
	}
	Core.HidePlayers(All);
}

void FBlackBoxSession::Sync(const FString& ServerSession, int64 ServerTime, double RoundTripMs)
{
	Core.Sync(Now(), ToUtf8(ServerSession), ServerTime, RoundTripMs);
}

void FBlackBoxSession::SameAs(const UObject* Thing, const FString& ServerSession, uint64 Theirs)
{
	if (const uint64 Mine = Find(Thing))
	{
		Core.SameAs(Now(), Mine, ToUtf8(ServerSession), Theirs);
	}
}

FString FBlackBoxSession::Ask(const FString& Question)
{
	std::vector<std::unique_ptr<ByteSource>> Files;
	Files.push_back(std::make_unique<MemorySource>(Core.Snapshot(Now())));
	const std::shared_ptr<Recording> Recent = OpenRecording(std::move(Files));
	return Recent ? FromUtf8(reuse::blackbox::Ask(*Recent, ToUtf8(Question))) : FString(TEXT("{\"ok\": false, \"error\": \"nothing is recorded yet\"}"));
}

#endif
