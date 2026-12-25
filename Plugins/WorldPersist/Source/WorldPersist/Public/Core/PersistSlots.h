#pragma once

#include "Core/PersistStorage.h"
#include "Core/PersistWorld.h"

#include <optional>
#include <set>

/** Save slots on disk. This half never touches the game, so it can live on another thread. */
namespace reuse::worldpersist
{
struct SlotInfo
{
	/** Lower-case letters, digits, '-' and '_'. */
	std::string Slot;
	std::string Title;
	std::string Map;
	/** Higher means later, across all slots, whatever the clock says. */
	std::uint64_t Serial = 0;
	std::uint64_t SavedAtMs = 0;
	double PlaySeconds = 0;
	std::uint64_t Objects = 0;
	bool bAutosave = false;
	/** False: there are files, but no state could be recovered from them. */
	bool bUsable = true;
};

struct VaultOptions
{
	StoreOptions Storage;
	/** At least 2, so that the newest autosave is never the one being replaced. More are used while some of them cannot be. */
	std::uint32_t AutosaveSlots = 3;
};

/**
 * Holds the state as of the last cut and writes it to any slot. A slot that already holds an earlier
 * state receives only the differences. Players' profiles have a store of their own.
 */
class SlotVault
{
public:
	explicit SlotVault(IFileSystem& InFiles, const VaultOptions& InOptions = {});

	/** Turns a name into the form used on disk. Fails for names that are empty, too long or unsafe as a folder. */
	static bool CleanName(std::string_view Name, std::string& Result);

	struct LoadResult
	{
		enum class Status : std::uint8_t { Loaded, Empty, BadName, Failed };
		Status Result = Status::Failed;
		RecoveryReport Report;
		/** Give this to PersistentWorld::Load. */
		StateMap State;
		SlotInfo Info;
		/** Newer slots that LoadNewest had to pass over, and why. */
		std::vector<std::string> Skipped;
	};
	/** While this fails to read the profiles, no save writes them. It can be called again. */
	LoadResult LoadProfiles();
	LoadResult Load(std::string_view Slot);
	/** The slot that was saved last, or the newest one that still works. No autosave replaces a slot that this could not read. */
	LoadResult LoadNewest();
	/** Forgets the world but not the profiles. */
	void NewWorld() { World.clear(); }

	struct SaveResult
	{
		bool bOk = false;
		std::string Slot;
		std::size_t EntriesWritten = 0;
		std::size_t BytesWritten = 0;
		std::string Problem;
	};
	/** Makes changes part of the next save without writing anything. */
	void TakeIn(const ChangeSet& Changes);
	/** Takes in the changes, also when writing fails: the next save then writes them. */
	SaveResult Save(std::string_view Slot, const ChangeSet& Changes, SlotInfo Info);
	/** Saves over the oldest autosave. */
	SaveResult Autosave(const ChangeSet& Changes, SlotInfo Info);

	/** Newest first. Empty also when the disk cannot be read. */
	std::vector<SlotInfo> List();
	/** A crash half way leaves the slot deleted, not half there. */
	bool Delete(std::string_view Slot);

private:
	/** Deleted: files are left that could not be removed yet. */
	enum class FolderState : std::uint8_t { Ready, Deleted, Unknown };
	enum class ProfileState : std::uint8_t { Unasked, Known, Unreadable };

	static std::string FolderOf(const std::string& Slot) { return "slots/" + Slot; }
	/** Opens the store on first use and again after a failure. */
	Store& Use(const std::string& Folder, bool bAgain);
	bool WriteState(Store& S, const StateMap& Target, std::uint64_t TimeMs, SaveResult& Result);
	/** Goes on with a deletion that was interrupted. */
	FolderState FinishDeleting(const std::string& Folder);
	std::optional<SlotInfo> ReadInfoFile(const std::string& Folder, std::uint64_t* Sequence);
	bool RemoveInfoFiles(const std::string& Folder);
	bool WriteInfoFile(const std::string& Folder, const Bytes& Content, std::uint64_t Serial, std::uint64_t Sequence);
	bool FindSlots();

	IFileSystem& Files;
	VaultOptions Options;
	StateMap World;
	StateMap Profiles;
	ProfileState ProfilesAre = ProfileState::Unasked;
	std::unordered_map<std::string, Store> Stores;
	/** All slots, once FindSlots has looked. */
	std::optional<std::map<std::string, SlotInfo>> Known;
	/** Slots that could not be read, but may be fine and newer than what the game goes on with. */
	std::set<std::string> Keep;
	bool bKeepAll = false;
};
}
