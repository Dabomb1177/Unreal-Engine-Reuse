#include "Core/PersistSlots.h"

#include <algorithm>

namespace reuse::worldpersist
{
namespace
{
/** The slot's own description, saved in the same commit as the state it describes. */
const Key InfoKey{4, {1, 1}};
constexpr const char* ProfileFolder = "profiles";
constexpr const char* DeletedMarker = "deleted";
constexpr std::string_view InfoPrefix = "info-";

Bytes EncodeInfo(const SlotInfo& Info)
{
	Value V = Value::MakeStruct();
	V.Set(MakeNameId("title"), Value::MakeString(Info.Title));
	V.Set(MakeNameId("map"), Value::MakeString(Info.Map));
	V.Set(MakeNameId("serial"), Value::MakeInt(static_cast<std::int64_t>(Info.Serial)));
	V.Set(MakeNameId("saved"), Value::MakeInt(static_cast<std::int64_t>(Info.SavedAtMs)));
	V.Set(MakeNameId("played"), Value::MakeDouble(Info.PlaySeconds));
	V.Set(MakeNameId("objects"), Value::MakeInt(static_cast<std::int64_t>(Info.Objects)));
	V.Set(MakeNameId("autosave"), Value::MakeBool(Info.bAutosave));
	Bytes Content;
	Encode(V, Content);
	return Content;
}

bool DecodeInfo(std::span<const std::uint8_t> Content, SlotInfo& Info)
{
	ByteReader From(Content);
	Value V;
	if (!Decode(From, V) || !From.Finished() || !V.IsStruct())
	{
		return false;
	}
	const auto Get = [&V](const char* Name, auto& Target)
	{
		using T = std::remove_reference_t<decltype(Target)>;
		using Stored = std::conditional_t<std::is_same_v<T, std::uint64_t>, std::int64_t, T>;
		const Value* Found = V.Find(MakeNameId(Name));
		if (const Stored* Own = Found ? Found->As<Stored>() : nullptr)
		{
			Target = static_cast<T>(*Own);
		}
	};
	Get("title", Info.Title);
	Get("map", Info.Map);
	Get("serial", Info.Serial);
	Get("saved", Info.SavedAtMs);
	Get("played", Info.PlaySeconds);
	Get("objects", Info.Objects);
	Get("autosave", Info.bAutosave);
	return true;
}

bool IsWorldKey(const Key& K)
{
	return K.Space == ObjectSpace(Scope::World) || K.Space == SharedSpace(Scope::World) || K == InfoKey;
}
}

SlotVault::SlotVault(IFileSystem& InFiles, const VaultOptions& InOptions) : Files(InFiles), Options(InOptions)
{
	Options.AutosaveSlots = std::clamp(Options.AutosaveSlots, 2u, 100u);
}

bool SlotVault::CleanName(std::string_view Name, std::string& Result)
{
	Result.clear();
	if (Name.empty() || Name.size() > 40)
	{
		return false;
	}
	for (const char C : Name)
	{
		const bool bUpper = C >= 'A' && C <= 'Z';
		if (!bUpper && !(C >= 'a' && C <= 'z') && !(C >= '0' && C <= '9') && C != '-' && C != '_')
		{
			return false;
		}
		Result.push_back(bUpper ? static_cast<char>(C - 'A' + 'a') : C);
	}
	// Windows keeps these names for devices.
	const bool bNumbered = Result.size() == 4 && Result[3] >= '0' && Result[3] <= '9' && (Result.starts_with("com") || Result.starts_with("lpt"));
	return !bNumbered && Result != "con" && Result != "prn" && Result != "aux" && Result != "nul";
}

Store& SlotVault::Use(const std::string& Folder, bool bAgain)
{
	const auto [Found, bNew] = Stores.try_emplace(Folder, Files, Folder, Options.Storage);
	if (bNew || bAgain || !Found->second.Report().CanWrite())
	{
		Found->second.Open();
	}
	return Found->second;
}

bool SlotVault::FinishDeleting(const std::string& Folder)
{
	std::vector<std::string> Names;
	if (!Files.List(Folder, Names))
	{
		return false;
	}
	if (std::find(Names.begin(), Names.end(), DeletedMarker) == Names.end())
	{
		return true;
	}
	bool bAll = true;
	for (const std::string& Name : Names)
	{
		bAll &= Name == DeletedMarker || Files.Remove(Folder + "/" + Name);
	}
	return bAll && Files.Remove(Folder + "/" + DeletedMarker);
}

std::optional<SlotInfo> SlotVault::ReadInfoFile(const std::string& Folder, std::uint64_t* Sequence)
{
	std::optional<SlotInfo> Best;
	std::vector<std::string> Names;
	Files.List(Folder, Names);
	for (const std::string& Name : Names)
	{
		Bytes Content;
		if (!Name.starts_with(InfoPrefix) || Files.Read(Folder + "/" + Name, Content) != IFileSystem::ReadStatus::Ok)
		{
			continue;
		}
		ByteReader From(Content);
		const std::uint32_t Crc = From.U32();
		if (!From.Ok() || Crc != Crc32(Content.data() + 4, Content.size() - 4))
		{
			continue;
		}
		const std::uint64_t At = From.U64();
		SlotInfo Info;
		if (DecodeInfo(From.Raw(From.Left()), Info) && (!Best || Info.Serial > Best->Serial))
		{
			Best = Info;
			if (Sequence)
			{
				*Sequence = At;
			}
		}
	}
	return Best;
}

void SlotVault::RemoveInfoFiles(const std::string& Folder)
{
	std::vector<std::string> Names;
	Files.List(Folder, Names);
	for (const std::string& Name : Names)
	{
		if (Name.starts_with(InfoPrefix))
		{
			Files.Remove(Folder + "/" + Name);
		}
	}
}

void SlotVault::WriteInfoFile(const std::string& Folder, const Bytes& Info, std::uint64_t Serial, std::uint64_t Sequence)
{
	Bytes Content;
	ByteWriter To(Content);
	To.U32(0);
	To.U64(Sequence);
	To.Raw(Info.data(), Info.size());
	const std::uint32_t Crc = Crc32(Content.data() + 4, Content.size() - 4);
	std::memcpy(Content.data(), &Crc, 4);

	const std::string Path = Folder + "/" + std::string(InfoPrefix) + std::to_string(Serial);
	if (!Files.Append(Path, Content.data(), Content.size()) || !Files.Flush(Path))
	{
		// The state is safe. Without this file, listing the slot reads the state itself.
		Files.Remove(Path);
	}
}

SlotVault::LoadResult SlotVault::LoadProfiles()
{
	LoadResult Result;
	Store& S = Use(ProfileFolder, true);
	Result.Report = S.Report();
	Profiles = S.State();
	Result.State = S.State();
	Result.Result = !Result.Report.CanWrite() || Result.Report.Result == RecoveryReport::Outcome::Unrecoverable ? LoadResult::Status::Failed
		: Result.State.empty() ? LoadResult::Status::Empty : LoadResult::Status::Loaded;
	return Result;
}

SlotVault::LoadResult SlotVault::Load(std::string_view Slot)
{
	using Outcome = RecoveryReport::Outcome;
	LoadResult Result;
	std::string Name;
	if (!CleanName(Slot, Name))
	{
		Result.Result = LoadResult::Status::BadName;
		return Result;
	}
	const std::string Folder = FolderOf(Name);
	if (!FinishDeleting(Folder))
	{
		Result.Report.Result = Outcome::Unreadable;
		return Result;
	}
	Store& S = Use(Folder, true);
	Result.Report = S.Report();
	Result.Info.Slot = Name;
	switch (Result.Report.Result)
	{
	case Outcome::Empty: Result.Result = LoadResult::Status::Empty; return Result;
	case Outcome::Clean:
	case Outcome::Repaired: break;
	default: return Result;
	}

	// A journal cut off exactly between two commits looks intact. The info file knows better.
	std::uint64_t Expected = 0;
	const std::optional<SlotInfo> FromFile = ReadInfoFile(Folder, &Expected);
	if (Expected > S.Sequence() + Result.Report.LostCommits)
	{
		Result.Report.Result = Outcome::Repaired;
		Result.Report.LostCommits = Expected - S.Sequence();
		Result.Report.LostUntilMs = std::max(Result.Report.LostUntilMs, FromFile->SavedAtMs);
	}
	const auto Own = S.State().find(InfoKey);
	if (Own == S.State().end() || !DecodeInfo(*Own->second, Result.Info))
	{
		// Nothing was ever saved completely: the first commit did not make it.
		Result.Result = LoadResult::Status::Empty;
		return Result;
	}
	World = S.State();
	Result.State = World;
	Result.Result = LoadResult::Status::Loaded;
	return Result;
}

SlotVault::LoadResult SlotVault::LoadNewest()
{
	LoadResult Result;
	Result.Result = LoadResult::Status::Empty;
	std::vector<std::string> Skipped;
	for (const SlotInfo& Info : List())
	{
		Result = Load(Info.Slot);
		if (Result.Result == LoadResult::Status::Loaded)
		{
			break;
		}
		Skipped.push_back(Info.Slot + ": " + Result.Report.Describe());
	}
	Result.Skipped = std::move(Skipped);
	return Result;
}

bool SlotVault::WriteState(Store& S, const StateMap& Target, std::uint64_t TimeMs, SaveResult& Result)
{
	if (!S.Report().CanWrite())
	{
		Result.Problem = S.Report().Describe();
		return false;
	}
	const ChangeSet Changes = FindChanges(S.State(), Target);
	if (!S.Commit(Changes, TimeMs))
	{
		Result.Problem = "the disk did not take the data";
		return false;
	}
	Result.EntriesWritten += Changes.size();
	for (const Change& C : Changes)
	{
		Result.BytesWritten += C.What ? C.What->size() : 0;
	}
	return true;
}

void SlotVault::TakeIn(const ChangeSet& Changes)
{
	for (const Change& C : Changes)
	{
		StateMap& Target = IsWorldKey(C.Where) ? World : Profiles;
		if (C.What)
		{
			Target[C.Where] = C.What;
		}
		else
		{
			Target.erase(C.Where);
		}
	}
}

SlotVault::SaveResult SlotVault::Save(std::string_view Slot, const ChangeSet& Changes, SlotInfo Info)
{
	SaveResult Result;
	TakeIn(Changes);
	if (!CleanName(Slot, Info.Slot))
	{
		Result.Problem = "not a usable slot name";
		return Result;
	}
	Result.Slot = Info.Slot;
	const std::string Folder = FolderOf(Info.Slot);
	if (!FinishDeleting(Folder))
	{
		Result.Problem = "an earlier version of the slot could not be removed";
		return Result;
	}
	if (!FindSlots())
	{
		Result.Problem = "the existing slots could not be read";
		return Result;
	}
	Info.Serial = 1;
	for (const auto& [Name, Other] : *Known)
	{
		Info.Serial = std::max(Info.Serial, Other.Serial + 1);
	}
	Info.Objects = static_cast<std::uint64_t>(std::count_if(World.begin(), World.end(), [](const auto& E) { return E.first.Space == ObjectSpace(Scope::World); }));
	const Bytes InfoBytes = EncodeInfo(Info);
	World[InfoKey] = std::make_shared<const Bytes>(InfoBytes);

	Store& S = Use(Folder, false);
	// Before the state changes, so that no crash can leave a description that is older than the state: that
	// would put the slots in the wrong order. File systems keep the order of removing one file and flushing another.
	RemoveInfoFiles(Folder);
	const bool bWorld = WriteState(S, World, Info.SavedAtMs, Result);
	if (bWorld)
	{
		WriteInfoFile(Folder, InfoBytes, Info.Serial, S.Sequence());
		(*Known)[Info.Slot] = Info;
	}
	Store& P = Use(ProfileFolder, false);
	Result.bOk = WriteState(P, Profiles, Info.SavedAtMs, Result) && bWorld;

	// Everything is safe by now. Folding the journals only makes the next load faster.
	for (Store* Each : {&S, &P})
	{
		if (Each->WantsCompaction())
		{
			Each->Compact(Info.SavedAtMs);
		}
	}
	return Result;
}

SlotVault::SaveResult SlotVault::Autosave(const ChangeSet& Changes, SlotInfo Info)
{
	std::string Oldest = "autosave-1";
	std::uint64_t Age = ~0ull;
	// When the slots cannot be read, Save fails for the same reason and says so.
	for (std::uint32_t I = 1; I <= Options.AutosaveSlots && FindSlots(); ++I)
	{
		const std::string Name = "autosave-" + std::to_string(I);
		if (!Use(FolderOf(Name), false).Report().CanWrite())
		{
			continue; // From a newer version of the game. The others still work.
		}
		const auto Found = Known->find(Name);
		const std::uint64_t Serial = Found == Known->end() || !Found->second.bUsable ? 0 : Found->second.Serial;
		if (Serial < Age)
		{
			Oldest = Name;
			Age = Serial;
		}
	}
	Info.bAutosave = true;
	return Save(Oldest, Changes, std::move(Info));
}

bool SlotVault::FindSlots()
{
	if (Known)
	{
		return true;
	}
	std::vector<std::string> Folders;
	if (!Files.List("slots", Folders))
	{
		return false;
	}
	std::map<std::string, SlotInfo> Found;
	for (const std::string& Name : Folders)
	{
		std::string Clean;
		if (!CleanName(Name, Clean) || Clean != Name)
		{
			continue;
		}
		const std::string Folder = FolderOf(Name);
		std::vector<std::string> Content;
		if (!FinishDeleting(Folder) || !Files.List(Folder, Content))
		{
			// Half a list would make the order of saves wrong and overwrite the wrong autosave.
			return false;
		}
		if (Content.empty())
		{
			continue;
		}
		SlotInfo Info;
		if (const std::optional<SlotInfo> FromFile = ReadInfoFile(Folder, nullptr))
		{
			Info = *FromFile;
		}
		else
		{
			const Store& S = Use(Folder, true);
			const auto Own = S.State().find(InfoKey);
			Info.bUsable = Own != S.State().end() && DecodeInfo(*Own->second, Info);
		}
		Info.Slot = Name;
		Found[Name] = Info;
	}
	Known = std::move(Found);
	return true;
}

std::vector<SlotInfo> SlotVault::List()
{
	Known.reset();
	std::vector<SlotInfo> All;
	if (FindSlots())
	{
		for (const auto& [Name, Info] : *Known)
		{
			All.push_back(Info);
		}
	}
	std::stable_sort(All.begin(), All.end(), [](const SlotInfo& L, const SlotInfo& R) { return L.Serial > R.Serial; });
	return All;
}

bool SlotVault::Delete(std::string_view Slot)
{
	std::string Name;
	if (!CleanName(Slot, Name))
	{
		return false;
	}
	const std::string Folder = FolderOf(Name);
	std::vector<std::string> Content;
	if (!Files.List(Folder, Content))
	{
		return false;
	}
	Stores.erase(Folder);
	if (Known)
	{
		Known->erase(Name);
	}
	if (Content.empty())
	{
		return true;
	}
	const std::string Marker = Folder + "/" + DeletedMarker;
	const std::uint8_t Byte = 1;
	return Files.Append(Marker, &Byte, 1) && Files.Flush(Marker) && FinishDeleting(Folder);
}
}
