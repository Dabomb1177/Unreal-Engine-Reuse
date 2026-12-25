#include "Core/PersistStorage.h"

#include <algorithm>
#include <cstdio>

namespace reuse::worldpersist
{
namespace
{
constexpr std::uint32_t FrameMagic = 0x31465057; // "WPF1"
constexpr std::uint32_t FormatVersion = 1;
constexpr std::size_t HeaderSize = 48;
constexpr std::size_t SnapshotFrameBytes = 256 * 1024;
constexpr std::uint64_t MaxFrameBody = 0x7FFFFFFF;

enum class FrameType : std::uint32_t { SnapshotBegin = 1, SnapshotData, SnapshotEnd, JournalBegin, Commit };

struct Frame
{
	FrameType Type = FrameType::Commit;
	/** Commits: their number. Begin frames: the number of the commit the file starts from. */
	std::uint64_t Sequence = 0;
	/** The hash of everything before this frame. */
	std::uint64_t Chain = 0;
	std::uint64_t TimeMs = 0;
	std::uint32_t Entries = 0;
	std::uint32_t BodySize = 0;
	std::uint32_t BodyCrc = 0;

	std::uint64_t NextChain = 0;
	std::span<const std::uint8_t> Body = {};
};

/** Appends a frame and returns the chain value after it. */
std::uint64_t WriteFrame(Bytes& Target, const Frame& F, const Bytes& Body)
{
	const std::size_t Start = Target.size();
	ByteWriter To(Target);
	To.U32(FrameMagic);
	To.U32(static_cast<std::uint32_t>(F.Type));
	To.U64(F.Sequence);
	To.U64(F.Chain);
	To.U64(F.TimeMs);
	To.U32(F.Entries);
	To.U32(static_cast<std::uint32_t>(Body.size()));
	To.U32(Crc32(Body.data(), Body.size()));
	To.U32(Crc32(Target.data() + Start, HeaderSize - 4));
	const std::uint64_t Next = Hash64(Target.data() + Start, HeaderSize, F.Chain);
	To.Raw(Body.data(), Body.size());
	return Next;
}

enum class FrameStatus { Good, EndOfFile, CutShort, Altered };

bool ReadHeader(const Bytes& File, std::size_t Offset, Frame& F)
{
	if (File.size() - Offset < HeaderSize)
	{
		return false;
	}
	ByteReader From(std::span<const std::uint8_t>(File.data() + Offset, HeaderSize));
	const std::uint32_t Magic = From.U32();
	F.Type = static_cast<FrameType>(From.U32());
	F.Sequence = From.U64();
	F.Chain = From.U64();
	F.TimeMs = From.U64();
	F.Entries = From.U32();
	F.BodySize = From.U32();
	F.BodyCrc = From.U32();
	F.NextChain = Hash64(File.data() + Offset, HeaderSize, F.Chain);
	return Magic == FrameMagic && From.U32() == Crc32(File.data() + Offset, HeaderSize - 4);
}

/** Reads the frame at Offset and moves Offset past it. Offset stays when the frame is not good. */
FrameStatus ReadFrame(const Bytes& File, std::size_t& Offset, Frame& F)
{
	const std::size_t Left = File.size() - Offset;
	if (Left == 0)
	{
		return FrameStatus::EndOfFile;
	}
	if (!ReadHeader(File, Offset, F))
	{
		return Left < HeaderSize ? FrameStatus::CutShort : FrameStatus::Altered;
	}
	if (F.BodySize > Left - HeaderSize)
	{
		return FrameStatus::CutShort;
	}
	F.Body = {File.data() + Offset + HeaderSize, F.BodySize};
	if (Crc32(F.Body.data(), F.Body.size()) != F.BodyCrc)
	{
		return FrameStatus::Altered;
	}
	Offset += HeaderSize + F.BodySize;
	return FrameStatus::Good;
}

void WriteEntry(ByteWriter& To, const Key& Where, const Bytes* What)
{
	To.U8(Where.Space);
	To.Id(Where.Id);
	// The size plus one, so that 0 can mean "removed".
	To.Varint(What ? What->size() + 1 : 0);
	if (What)
	{
		To.Raw(What->data(), What->size());
	}
}

/** Reads all entries of a frame, or none. */
bool ReadEntries(const Frame& F, ChangeSet& Result)
{
	ByteReader From(F.Body);
	Result.clear();
	for (std::uint32_t I = 0; I < F.Entries && From.Ok(); ++I)
	{
		Change C;
		C.Where.Space = From.U8();
		C.Where.Id = From.Id();
		const std::uint64_t Size = From.Varint();
		if (Size > 0)
		{
			const std::span<const std::uint8_t> Part = From.Raw(Size - 1);
			C.What = std::make_shared<const Bytes>(Part.begin(), Part.end());
		}
		Result.push_back(std::move(C));
	}
	return From.Finished();
}

Bytes BeginBody(std::uint64_t Generation)
{
	Bytes Body;
	ByteWriter To(Body);
	To.U32(FormatVersion);
	To.U64(Generation);
	return Body;
}

/** Checks the first frame of a file. bNewer: the file is intact but a newer version of this code wrote it. */
FrameStatus ReadBegin(const Bytes& File, std::size_t& Offset, FrameType Type, std::uint64_t Generation, Frame& F, bool& bNewer)
{
	const FrameStatus Status = ReadFrame(File, Offset, F);
	if (Status != FrameStatus::Good)
	{
		return Status == FrameStatus::EndOfFile ? FrameStatus::CutShort : Status;
	}
	ByteReader From(F.Body);
	const std::uint32_t Version = From.U32();
	bNewer = From.Ok() && F.Type == Type && Version > FormatVersion;
	const bool bRight = F.Type == Type && Version == FormatVersion && From.U64() == Generation && From.Finished();
	if (!bRight)
	{
		Offset = 0;
	}
	return bRight ? FrameStatus::Good : FrameStatus::Altered;
}

std::string GenerationName(std::uint64_t Generation, const char* Extension)
{
	char Buffer[40];
	std::snprintf(Buffer, sizeof(Buffer), "%08llu.%s", static_cast<unsigned long long>(Generation), Extension);
	return Buffer;
}

/** Splits "00000012.snap" into 12 and "snap". */
bool ParseGenerationName(const std::string& Name, std::uint64_t& Generation, std::string& Extension)
{
	const std::size_t Dot = Name.find('.');
	if (Dot < 8 || Dot > 18 || Name.find_first_not_of("0123456789") != Dot)
	{
		return false;
	}
	Generation = 0;
	for (std::size_t I = 0; I < Dot; ++I)
	{
		Generation = Generation * 10 + static_cast<std::uint64_t>(Name[I] - '0');
	}
	Extension = Name.substr(Dot + 1);
	return Extension == "snap" || Extension == "log" || Extension == "tmp";
}
}

bool SameBlob(const Blob& L, const Blob& R)
{
	return L == R || (L && R && *L == *R);
}

void ApplyChanges(StateMap& State, const ChangeSet& Changes)
{
	for (const Change& C : Changes)
	{
		if (C.What)
		{
			State[C.Where] = C.What;
		}
		else
		{
			State.erase(C.Where);
		}
	}
}

ChangeSet FindChanges(const StateMap& From, const StateMap& Into)
{
	ChangeSet Changes;
	for (const auto& [Where, What] : Into)
	{
		const auto Old = From.find(Where);
		if (Old == From.end() || !SameBlob(Old->second, What))
		{
			Changes.push_back({Where, What});
		}
	}
	for (const auto& [Where, What] : From)
	{
		if (!Into.contains(Where))
		{
			Changes.push_back({Where, nullptr});
		}
	}
	std::sort(Changes.begin(), Changes.end(), [](const Change& L, const Change& R) { return L.Where < R.Where; });
	return Changes;
}

std::string RecoveryReport::Describe() const
{
	static constexpr const char* Outcomes[] = {"nothing saved yet", "read without errors", "damaged files were repaired",
		"no usable snapshot is left", "the files could not be read", "written by a newer version"};
	std::string Text = Outcomes[static_cast<std::size_t>(Result)];
	if (Result == Outcome::Clean || Result == Outcome::Repaired)
	{
		Text += "; recovered up to commit " + std::to_string(Sequence);
	}
	if (LostCommits > 0)
	{
		Text += "; lost " + std::to_string(LostCommits) + " later commits with " + std::to_string(LostEntries) + " changed entries";
	}
	else if (bLostUnknown)
	{
		Text += "; the commit after it was unfinished";
	}
	else if (Result == Outcome::Repaired)
	{
		Text += "; nothing was lost";
	}
	for (const Damage& D : Damages)
	{
		static constexpr const char* Kinds[] = {"ends inside a record", "was altered", "continues a state that is lost"};
		Text += "; " + D.File + " " + Kinds[static_cast<std::size_t>(D.What)] + " at byte " + std::to_string(D.Offset)
			+ " (" + std::to_string(D.BytesUnused) + " bytes unused)";
	}
	return Text;
}

/** Collects the commits that exist on disk but could not become part of the state. */
struct Store::LostCommitScan
{
	std::map<std::uint64_t, Frame> Found;
	bool bUnknown = false;

	/** Looks for readable commit headers from Offset on, even behind damaged bytes. */
	void Scan(const Bytes& File, std::size_t Offset)
	{
		bool bAny = false;
		while (Offset + HeaderSize <= File.size())
		{
			const void* Next = std::memchr(File.data() + Offset, static_cast<int>(FrameMagic & 0xFF), File.size() - HeaderSize - Offset + 1);
			if (!Next)
			{
				break;
			}
			Offset = static_cast<std::size_t>(static_cast<const std::uint8_t*>(Next) - File.data());
			Frame F;
			if (!ReadHeader(File, Offset, F))
			{
				++Offset;
				continue;
			}
			Offset += HeaderSize;
			if (F.Type == FrameType::Commit)
			{
				bAny = true;
				Found[F.Sequence] = F;
			}
		}
		bUnknown |= !bAny;
	}
};

Store::Store(IFileSystem& InFiles, std::string InFolder, const StoreOptions& InOptions)
	: Files(InFiles), Folder(std::move(InFolder)), Options(InOptions)
{
	// Until Open has looked, nothing may be written.
	LastReport.Result = RecoveryReport::Outcome::Unreadable;
}

bool Store::ListGenerations(std::map<std::uint64_t, GenerationFiles>& Found, std::vector<std::string>* Unfinished)
{
	std::vector<std::string> Names;
	if (!Files.List(Folder, Names))
	{
		return false;
	}
	for (const std::string& Name : Names)
	{
		std::uint64_t Generation = 0;
		std::string Extension;
		if (!ParseGenerationName(Name, Generation, Extension))
		{
			continue;
		}
		HighestSeen = std::max(HighestSeen, Generation);
		if (Extension == "tmp")
		{
			if (Unfinished)
			{
				Unfinished->push_back(Name);
			}
			continue;
		}
		(Extension == "snap" ? Found[Generation].bSnapshot : Found[Generation].bJournal) = true;
	}
	return true;
}

void Store::AddDamage(const std::string& Name, const Bytes& Content, std::size_t Offset, Damage::Kind What)
{
	LastReport.Damages.push_back({Name, Offset, Content.size() - Offset, What});
}

bool Store::LoadSnapshot(const std::string& Name, const Bytes& Content, std::uint64_t Generation, StateMap* Result, Position& Base)
{
	std::size_t Offset = 0;
	Frame F;
	bool bNewer = false;
	FrameStatus Status = ReadBegin(Content, Offset, FrameType::SnapshotBegin, Generation, F, bNewer);
	if (bNewer)
	{
		LastReport.Result = RecoveryReport::Outcome::NewerFormat;
		return false;
	}
	if (Status == FrameStatus::Good)
	{
		Base = {F.Sequence, F.Chain, F.TimeMs};
		const std::uint32_t Expected = F.Entries;
		std::uint64_t Chain = F.NextChain;
		std::uint64_t Read = 0;
		ChangeSet Part;
		while (true)
		{
			const std::size_t Start = Offset;
			Status = ReadFrame(Content, Offset, F);
			if (Status == FrameStatus::Good && F.Chain == Chain)
			{
				Chain = F.NextChain;
				if (F.Type == FrameType::SnapshotEnd && Read == Expected && Offset == Content.size())
				{
					return true;
				}
				if (F.Type == FrameType::SnapshotData && ReadEntries(F, Part))
				{
					Read += Part.size();
					if (Result)
					{
						ApplyChanges(*Result, Part);
					}
					continue;
				}
			}
			Offset = Start;
			break;
		}
	}
	AddDamage(Name, Content, Offset, Status == FrameStatus::CutShort || Status == FrameStatus::EndOfFile
		? Damage::Kind::CutShort : Damage::Kind::Altered);
	return false;
}

Store::JournalEnd Store::ReplayJournal(const std::string& Name, const Bytes& Content, std::uint64_t Generation,
	const Position* Next, LostCommitScan& Lost)
{
	std::size_t Offset = 0;
	Frame F;
	bool bNewer = false;
	FrameStatus Status = ReadBegin(Content, Offset, FrameType::JournalBegin, Generation, F, bNewer);
	if (bNewer)
	{
		LastReport.Result = RecoveryReport::Outcome::NewerFormat;
		return JournalEnd::Damaged;
	}
	if (Status == FrameStatus::Good && !At.Matches({F.Sequence, F.Chain, 0}))
	{
		AddDamage(Name, Content, Offset, Damage::Kind::Disconnected);
		if (Offset < Content.size())
		{
			Lost.Scan(Content, Offset);
		}
		return JournalEnd::Damaged;
	}
	ChangeSet Part;
	while (Status == FrameStatus::Good)
	{
		// The next generation says where this journal ended. Anything after that was abandoned on purpose.
		if (Next && At.Matches(*Next))
		{
			return JournalEnd::NextGeneration;
		}
		const std::size_t Start = Offset;
		Status = ReadFrame(Content, Offset, F);
		if (Status == FrameStatus::Good)
		{
			if (F.Type != FrameType::Commit || F.Sequence != At.Sequence + 1 || F.Chain != At.Chain || !ReadEntries(F, Part))
			{
				Status = FrameStatus::Altered;
				Offset = Start;
				break;
			}
			ApplyChanges(Entries, Part);
			At = {F.Sequence, F.NextChain, F.TimeMs};
		}
	}
	if (Status == FrameStatus::EndOfFile)
	{
		return JournalEnd::Finished;
	}
	AddDamage(Name, Content, Offset, Status == FrameStatus::CutShort ? Damage::Kind::CutShort : Damage::Kind::Altered);
	// A file no longer than its first record never held a commit.
	if (Content.size() > HeaderSize + BeginBody(Generation).size())
	{
		Lost.Scan(Content, Offset);
	}
	return JournalEnd::Damaged;
}

const RecoveryReport& Store::Open()
{
	using Outcome = RecoveryReport::Outcome;
	LastReport = {};
	Entries.clear();
	At = {};
	Current = HighestSeen = SnapshotBytes = JournalBytes = 0;
	bCanAppend = false;

	const auto GiveUp = [this](Outcome Why) -> const RecoveryReport&
	{
		LastReport.Result = Why;
		Entries.clear();
		At = {};
		return LastReport;
	};

	std::map<std::uint64_t, GenerationFiles> Found;
	if (!ListGenerations(Found, nullptr))
	{
		return GiveUp(Outcome::Unreadable);
	}
	if (Found.empty())
	{
		return LastReport;
	}

	Bytes Content;
	for (auto It = Found.rbegin(); It != Found.rend() && Current == 0; ++It)
	{
		if (!It->second.bSnapshot)
		{
			continue;
		}
		const std::string Name = GenerationName(It->first, "snap");
		if (Files.Read(PathOf(Name), Content) != IFileSystem::ReadStatus::Ok)
		{
			return GiveUp(Outcome::Unreadable); // Also when it is missing: it was just listed.
		}
		Entries.clear();
		if (LoadSnapshot(Name, Content, It->first, &Entries, At))
		{
			Current = It->first;
			SnapshotBytes = Content.size();
		}
		else if (LastReport.Result == Outcome::NewerFormat)
		{
			return GiveUp(Outcome::NewerFormat);
		}
	}
	if (Current == 0)
	{
		return GiveUp(Outcome::Unrecoverable);
	}

	// Replay this generation's journal and those of any newer generation whose snapshot was unusable.
	std::vector<std::pair<std::uint64_t, Bytes>> Journals;
	for (auto It = Found.find(Current); It != Found.end(); ++It)
	{
		if (It->second.bJournal)
		{
			if (Files.Read(PathOf(GenerationName(It->first, "log")), Content) != IFileSystem::ReadStatus::Ok)
			{
				return GiveUp(Outcome::Unreadable);
			}
			Journals.emplace_back(It->first, std::move(Content));
		}
	}
	LostCommitScan Lost;
	bool bIntact = LastReport.Damages.empty();
	for (std::size_t I = 0; I < Journals.size(); ++I)
	{
		Position Next;
		const Position* NextStart = nullptr;
		if (I + 1 < Journals.size())
		{
			std::size_t Offset = 0;
			Frame F;
			bool bNewer = false;
			if (ReadBegin(Journals[I + 1].second, Offset, FrameType::JournalBegin, Journals[I + 1].first, F, bNewer) == FrameStatus::Good)
			{
				Next = {F.Sequence, F.Chain, 0};
				NextStart = &Next;
			}
		}
		const JournalEnd End = ReplayJournal(GenerationName(Journals[I].first, "log"), Journals[I].second, Journals[I].first, NextStart, Lost);
		if (LastReport.Result == Outcome::NewerFormat)
		{
			return GiveUp(Outcome::NewerFormat);
		}
		bIntact &= End != JournalEnd::Damaged;
		JournalBytes = Journals[I].second.size();
	}

	LastReport.Result = bIntact ? Outcome::Clean : Outcome::Repaired;
	LastReport.Sequence = At.Sequence;
	LastReport.TimeMs = At.TimeMs;
	LastReport.bLostUnknown = Lost.bUnknown;
	for (const auto& [Sequence, F] : Lost.Found)
	{
		if (Sequence > At.Sequence)
		{
			// Numbers have no gaps, so this also counts the commits before it that are unreadable.
			LastReport.LostCommits = Sequence - At.Sequence;
			LastReport.LostEntries += F.Entries;
			LastReport.LostUntilMs = std::max(LastReport.LostUntilMs, F.TimeMs);
		}
	}
	// Damaged files are never appended to. The next commit starts a new generation instead.
	bCanAppend = bIntact && Journals.size() == 1 && Found.rbegin()->first == Current;
	return LastReport;
}

bool Store::WriteSnapshot(const std::string& Path, std::uint64_t Generation, std::uint64_t TimeMs)
{
	std::vector<const StateMap::value_type*> Sorted;
	Sorted.reserve(Entries.size());
	for (const StateMap::value_type& Entry : Entries)
	{
		Sorted.push_back(&Entry);
	}
	std::sort(Sorted.begin(), Sorted.end(), [](const auto* L, const auto* R) { return L->first < R->first; });

	SnapshotBytes = 0;
	Bytes Buffer;
	const auto Send = [&]()
	{
		const bool bOk = Files.Append(Path, Buffer.data(), Buffer.size());
		SnapshotBytes += Buffer.size();
		Buffer.clear();
		return bOk;
	};
	Frame Begin{FrameType::SnapshotBegin, At.Sequence, At.Chain, TimeMs, static_cast<std::uint32_t>(Sorted.size())};
	std::uint64_t Chain = WriteFrame(Buffer, Begin, BeginBody(Generation));
	Bytes Body;
	std::uint32_t InBody = 0;
	for (std::size_t I = 0; I < Sorted.size(); ++I)
	{
		ByteWriter To(Body);
		WriteEntry(To, Sorted[I]->first, Sorted[I]->second.get());
		++InBody;
		if (Body.size() >= SnapshotFrameBytes || I + 1 == Sorted.size())
		{
			if (Body.size() > MaxFrameBody)
			{
				return false;
			}
			Chain = WriteFrame(Buffer, {FrameType::SnapshotData, At.Sequence, Chain, TimeMs, InBody}, Body);
			Body.clear();
			InBody = 0;
			if (!Send())
			{
				return false;
			}
		}
	}
	WriteFrame(Buffer, {FrameType::SnapshotEnd, At.Sequence, Chain, TimeMs, 0}, {});
	if (!Send() || !Files.Flush(Path))
	{
		return false;
	}

	// Read it back before anything older is given up. This catches a disk that is full or failing.
	Position Base;
	const std::size_t DamagesBefore = LastReport.Damages.size();
	const bool bGood = Files.Read(Path, Buffer) == IFileSystem::ReadStatus::Ok
		&& LoadSnapshot(Path, Buffer, Generation, nullptr, Base) && Base.Matches(At);
	LastReport.Damages.resize(DamagesBefore);
	return bGood;
}

bool Store::StartGeneration(std::uint64_t TimeMs)
{
	// What an earlier attempt left behind may be the very thing that fills the disk.
	std::map<std::uint64_t, GenerationFiles> Found;
	std::vector<std::string> Unfinished;
	if (!ListGenerations(Found, &Unfinished))
	{
		return false;
	}
	for (const std::string& Name : Unfinished)
	{
		Files.Remove(PathOf(Name));
	}

	const std::uint64_t Generation = ++HighestSeen;
	const std::string Temporary = PathOf(GenerationName(Generation, "tmp"));
	const std::string Final = PathOf(GenerationName(Generation, "snap"));
	const std::string Journal = PathOf(GenerationName(Generation, "log"));
	if (!WriteSnapshot(Temporary, Generation, TimeMs))
	{
		Files.Remove(Temporary);
		return false;
	}
	if (!Files.Rename(Temporary, Final))
	{
		// The old journal can only go on when the new snapshot is certainly not there, because whoever reads the
		// folder next starts from the newest snapshot and looks at no older journal.
		Found.clear();
		bCanAppend &= ListGenerations(Found, nullptr) && !Found.contains(Generation);
		Files.Remove(Temporary);
		return false;
	}
	bCanAppend = false;
	Bytes Begin;
	WriteFrame(Begin, {FrameType::JournalBegin, At.Sequence, At.Chain, TimeMs, 0}, BeginBody(Generation));
	if (!Files.Flush(Final) || !Files.Append(Journal, Begin.data(), Begin.size()) || !Files.Flush(Journal))
	{
		return false;
	}
	RemoveOldGenerations(Current);
	Current = Generation;
	bCanAppend = true;
	JournalBytes = Begin.size();
	return true;
}

void Store::RemoveOldGenerations(std::uint64_t Oldest)
{
	std::map<std::uint64_t, GenerationFiles> Found;
	if (!ListGenerations(Found, nullptr))
	{
		return;
	}
	// Failures do not matter: the next generation tries again.
	for (const auto& [Generation, Kinds] : Found)
	{
		if (Generation >= Oldest)
		{
			break;
		}
		if (Kinds.bSnapshot)
		{
			Files.Remove(PathOf(GenerationName(Generation, "snap")));
		}
		if (Kinds.bJournal)
		{
			Files.Remove(PathOf(GenerationName(Generation, "log")));
		}
	}
}

bool Store::Commit(const ChangeSet& Changes, std::uint64_t TimeMs)
{
	if (!LastReport.CanWrite())
	{
		return false;
	}
	if (Changes.empty())
	{
		return true;
	}
	Bytes Body;
	ByteWriter To(Body);
	for (const Change& C : Changes)
	{
		WriteEntry(To, C.Where, C.What.get());
	}
	if (Body.size() > MaxFrameBody || (!bCanAppend && !StartGeneration(TimeMs)))
	{
		return false;
	}
	Bytes Record;
	const std::uint64_t Next = WriteFrame(Record,
		{FrameType::Commit, At.Sequence + 1, At.Chain, TimeMs, static_cast<std::uint32_t>(Changes.size())}, Body);
	const std::string Journal = PathOf(GenerationName(Current, "log"));
	if (!Files.Append(Journal, Record.data(), Record.size()) || !Files.Flush(Journal))
	{
		// Part of the record may be in the file, so nothing can follow it there.
		bCanAppend = false;
		return false;
	}
	JournalBytes += Record.size();
	At = {At.Sequence + 1, Next, TimeMs};
	ApplyChanges(Entries, Changes);
	return true;
}

bool Store::WantsCompaction() const
{
	return bCanAppend && JournalBytes > Options.CompactAtBytes
		&& static_cast<double>(JournalBytes) > static_cast<double>(SnapshotBytes) * Options.CompactAtSnapshotRatio;
}

bool Store::Compact(std::uint64_t TimeMs)
{
	return LastReport.CanWrite() && StartGeneration(TimeMs);
}
}
