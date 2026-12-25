#pragma once

#include "Core/PersistBytes.h"

#include <map>
#include <memory>
#include <string>
#include <unordered_map>

/**
 * A crash-proof table of keys and bytes.
 *
 * A folder holds generations. Generation N is a snapshot (N.snap) and a journal of the commits made after
 * it (N.log). Commits are checksummed and chained, so reading a journal stops at the first byte that is
 * not exactly what was written. The previous good generation is kept: when the newest snapshot turns out
 * damaged, the older snapshot and both journals still lead to the same state.
 */
namespace reuse::worldpersist
{
/**
 * The disk. Paths use '/' and are relative to a root the implementation chooses.
 *
 * What a power cut may do: data that was not flushed can be missing, cut short, or replaced by zeros or garbage, in any
 * file and in any combination. New, renamed and removed names can be undone too, but only the latest ones: names must
 * reach the disk in the order in which they were changed, which is what journaling file systems do (NTFS, ext4, XFS,
 * APFS). A single Store does not even need that order. A call may fail at any time without a reason, and a failed
 * call may have done its work or a part of it.
 */
class IFileSystem
{
public:
	enum class ReadStatus { Ok, Missing, Failed };

	virtual ~IFileSystem() = default;
	/** Names of the files and folders directly in Folder. A missing folder is empty. False: could not look. */
	virtual bool List(const std::string& Folder, std::vector<std::string>& Names) = 0;
	/** Ok only with every byte. Failed: the file may be fine but could not be read now, for instance because it is locked. */
	virtual ReadStatus Read(const std::string& Path, Bytes& Content) = 0;
	/** Adds to the end. Creates the file and its folders when missing. */
	virtual bool Append(const std::string& Path, const std::uint8_t* Data, std::size_t Size) = 0;
	/** Returns once everything appended to the file, and its name, has reached the disk itself. */
	virtual bool Flush(const std::string& Path) = 0;
	/** Never called with a target that exists. Must happen completely or not at all. */
	virtual bool Rename(const std::string& From, const std::string& To) = 0;
	virtual bool Remove(const std::string& Path) = 0;
};

struct Key
{
	/** Separates kinds of entries. The store gives it no meaning. */
	std::uint8_t Space = 0;
	ObjectId Id;

	auto operator<=>(const Key&) const = default;
};

struct KeyHash
{
	std::size_t operator()(const Key& K) const
	{
		const std::uint64_t H = (K.Id.A ^ std::rotl(K.Id.B, 29) ^ K.Space) * 0x9E3779B97F4A7C15ull;
		return static_cast<std::size_t>(H ^ (H >> 32));
	}
};

/** Never changes once made, so threads can share it without locks. */
using Blob = std::shared_ptr<const Bytes>;
using StateMap = std::unordered_map<Key, Blob, KeyHash>;

struct Change
{
	Key Where;
	/** Null removes the entry. */
	Blob What;
};
using ChangeSet = std::vector<Change>;

bool SameBlob(const Blob& L, const Blob& R);
void ApplyChanges(StateMap& State, const ChangeSet& Changes);
/** The changes that turn From into Into, ordered by key. */
ChangeSet FindChanges(const StateMap& From, const StateMap& Into);

/** One place where a file was not what had been written. */
struct Damage
{
	enum class Kind : std::uint8_t
	{
		CutShort,    // The file ends inside a record.
		Altered,     // A record does not match its checksum, or is not a record at all.
		Disconnected // The file is intact but continues a state that could not be recovered.
	};
	std::string File;
	std::uint64_t Offset = 0;
	/** From Offset to the end of the file. */
	std::uint64_t BytesUnused = 0;
	Kind What = Kind::Altered;
};

struct RecoveryReport
{
	enum class Outcome : std::uint8_t
	{
		Empty,         // Nothing was ever saved here.
		Clean,         // Every byte was as written.
		Repaired,      // Files were damaged. See LostCommits for whether that cost anything.
		Unrecoverable, // There are files but no usable snapshot. State is empty.
		Unreadable,    // The disk refused. Nothing is known, so the store refuses to write.
		NewerFormat    // Written by a newer version of this code. The store refuses to write.
	};
	Outcome Result = Outcome::Empty;
	/** Number and time of the last commit that is part of the recovered state. */
	std::uint64_t Sequence = 0;
	std::uint64_t TimeMs = 0;
	std::vector<Damage> Damages;
	/** Commits known to have existed after Sequence. A record too damaged to read is not counted here... */
	std::uint64_t LostCommits = 0;
	/** ...but sets this: an unfinished or unreadable record followed the recovered state. */
	bool bLostUnknown = false;
	/** Entries changed by the lost commits, and when the last of them was made. */
	std::uint64_t LostEntries = 0;
	std::uint64_t LostUntilMs = 0;

	bool CanWrite() const { return Result != Outcome::Unreadable && Result != Outcome::NewerFormat; }
	bool LostSomething() const { return LostCommits > 0 || bLostUnknown || Result == Outcome::Unrecoverable; }
	std::string Describe() const;
};

struct StoreOptions
{
	/** The journal is folded into a new snapshot once it is larger than both of these. */
	std::uint64_t CompactAtBytes = 256 * 1024;
	double CompactAtSnapshotRatio = 1.0;
};

/** Not thread-safe: use one from one thread at a time. */
class Store
{
public:
	Store(IFileSystem& InFiles, std::string InFolder, const StoreOptions& InOptions = {});

	/** Reads the newest state that can be proven intact. Never changes a file. */
	const RecoveryReport& Open();
	const RecoveryReport& Report() const { return LastReport; }

	const StateMap& State() const { return Entries; }
	std::uint64_t Sequence() const { return At.Sequence; }

	/** Makes all changes durable, or none. After a failure the state is as before and the call can be repeated. */
	bool Commit(const ChangeSet& Changes, std::uint64_t TimeMs);

	bool WantsCompaction() const;
	/** Writes the state as a new generation and removes the ones that are no longer needed. */
	bool Compact(std::uint64_t TimeMs);

private:
	/** A point in the history of commits. Chain is a hash over all of them. */
	struct Position
	{
		std::uint64_t Sequence = 0;
		std::uint64_t Chain = 0;
		std::uint64_t TimeMs = 0;
		bool Matches(const Position& Other) const { return Sequence == Other.Sequence && Chain == Other.Chain; }
	};
	struct GenerationFiles
	{
		bool bSnapshot = false;
		bool bJournal = false;
	};
	struct LostCommitScan;
	enum class JournalEnd { Finished, Damaged, NextGeneration };

	bool ListGenerations(std::map<std::uint64_t, GenerationFiles>& Found, std::vector<std::string>* Unfinished);
	bool LoadSnapshot(const std::string& Name, const Bytes& Content, std::uint64_t Generation, StateMap* Result, Position& Base);
	JournalEnd ReplayJournal(const std::string& Name, const Bytes& Content, std::uint64_t Generation, const Position* Next,
		LostCommitScan& Lost);
	void AddDamage(const std::string& Name, const Bytes& Content, std::size_t Offset, Damage::Kind What);
	/** False unless the file was read back and is good. */
	bool WriteSnapshot(const std::string& Path, std::uint64_t Generation, std::uint64_t TimeMs);
	bool StartGeneration(std::uint64_t TimeMs);
	void RemoveOldGenerations(std::uint64_t Oldest);
	std::string PathOf(const std::string& Name) const { return Folder + "/" + Name; }

	IFileSystem& Files;
	std::string Folder;
	StoreOptions Options;
	RecoveryReport LastReport;
	StateMap Entries;
	Position At;
	/** The generation the state was read from or last written to, and whether its journal can take commits. */
	std::uint64_t Current = 0;
	bool bCanAppend = false;
	std::uint64_t HighestSeen = 0;
	std::uint64_t SnapshotBytes = 0;
	std::uint64_t JournalBytes = 0;
};
}
