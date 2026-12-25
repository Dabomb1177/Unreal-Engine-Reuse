#pragma once

#include "Core/PersistDelta.h"
#include "Core/PersistSchema.h"
#include "Core/PersistStorage.h"

#include <unordered_set>

/** Everything that is remembered about a game: who each object is, what changed, and when to look at it. */
namespace reuse::worldpersist
{
/** Which save an object belongs to. */
enum class Scope : std::uint8_t
{
	World,  // The slot that is loaded. Loading another slot replaces it.
	Profile // The player. Stays the same whichever world is loaded.
};

/** Key::Space of the entries that make up a save. Part of the file format. */
constexpr std::uint8_t ObjectSpace(Scope Where) { return Where == Scope::World ? 0 : 1; }
constexpr std::uint8_t SharedSpace(Scope Where) { return Where == Scope::World ? 2 : 3; }

/** The numbers are part of the file format. */
enum class ObjectKind : std::uint8_t
{
	Placed,  // Exists by itself whenever its level does. Once destroyed, that is remembered.
	Spawned, // Made during play, so it has to be made again on load.
	Player   // Belongs to a player, who comes and goes. A second one with the same id takes over from the first.
};

enum class Tracking : std::uint8_t
{
	Automatic, // Looked at in every save.
	Explicit   // Looked at only after MarkDirty.
};

/** The fields one class contributes to an object, or to one of its components. */
struct Part
{
	/** 0 for the object itself, otherwise the component's name. */
	NameId Slot = 0;
	TypeId Type = 0;
	std::uint32_t Version = 1;
	/** The fields differ from object to object, so a missing one was removed and not written by a newer game. */
	bool bOpen = false;
	Value Fields = Value::MakeStruct();
};
using PartList = std::vector<Part>;

struct ObjectRecord
{
	ObjectKind Kind = ObjectKind::Placed;
	bool bDestroyed = false;
	std::uint64_t Level = 0;
	/** What to make when the object was spawned. 0 for others. */
	TypeId Class = 0;
	PartList Parts;
};
bool EncodeRecord(const ObjectRecord& Record, Bytes& Target);
bool DecodeRecord(std::span<const std::uint8_t> Content, ObjectRecord& Result);

struct ObjectInfo
{
	ObjectId Id;
	Scope Where = Scope::World;
	ObjectKind Kind = ObjectKind::Placed;
	Tracking Track = Tracking::Automatic;
	std::uint64_t Level = 0;
	TypeId Class = 0;
};

/** Names one live object. Handles of objects that are gone are recognised and ignored. 0 is never valid. */
using Handle = std::uint64_t;

struct Registration
{
	enum class Status : std::uint8_t
	{
		Refused,  // Bad input, or the id is in use.
		New,      // Nothing is saved: it keeps its defaults.
		Known,    // Write Changes into the object.
		Destroyed // It was destroyed in an earlier session and must go. It has no handle.
	};
	Status Result = Status::Refused;
	Handle Object = 0;
	PartList Changes;
	/** The record is newer than this game or could not be migrated. It is kept as it is; changes are not saved. */
	bool bReadOnly = false;
	std::string Note;
};

/**
 * Taking a save without stopping the game works like moving a running virtual machine:
 *
 *   BeginGather. Over many frames, look at what Next returns. Objects that change again are only noted.
 *   BeginCut. In one frame, look at what Next returns now: what changed since, and every Automatic object.
 *   EndCut. The result is the exact state at that moment.
 *
 * To look at an object: if it is Automatic, ask NeedsCapture first, then Submit all its current fields.
 * The number of looks before the cut is limited by the number of objects, however fast they change.
 */
class PersistentWorld
{
public:
	explicit PersistentWorld(const SchemaRegistry& InSchema) : Schema(InSchema) {}

	struct LoadReport
	{
		std::size_t Objects = 0;
		std::size_t Destroyed = 0;
		/** Kept in the save as they are, but no use to this game. */
		std::size_t Unreadable = 0;
	};
	/** Replaces all that is known in one scope and lets go of its live objects. Ends a running gather. */
	LoadReport Load(Scope Where, const StateMap& State);

	// Identity.

	/**
	 * Defaults: every field of the object, as it is without a save. Only differences from it are stored.
	 * Now: the fields as they are now, when that is something else; merged with the save by Rules.
	 */
	Registration Register(const ObjectInfo& Info, const PartList& Defaults, const PartList* Now = nullptr, const MergeRules& Rules = {});
	/** The object is no longer live. Submit it first unless it was destroyed. */
	bool Unregister(Handle Object, bool bDestroyed);
	/** What Register was given. An object that leaves and returns changed needs these again, not its new values. */
	PartList DefaultsOf(Handle Object) const;
	bool IsLive(Handle Object) const { return const_cast<PersistentWorld*>(this)->FindLive(Object) != nullptr; }
	Handle FindObject(const ObjectId& Id) const;

	enum class Presence : std::uint8_t { Live, Saved, Destroyed, Unknown };
	/** Unknown includes placed objects that never changed and are not loaded. */
	Presence Locate(const ObjectId& Id) const;
	/** Reads a saved object without registering it. Parts that could not be migrated are empty. */
	bool Read(const ObjectId& Id, ObjectRecord& Result) const;
	/** Saved objects that must be made again when this level is loaded. */
	std::vector<ObjectId> SpawnedIn(std::uint64_t Level) const;
	/** Placed objects with saved changes that nobody registered: deleted or renamed in the level. */
	std::vector<ObjectId> MissingIn(std::uint64_t Level) const;

	// References. A pointer is null when it was cleared, but also when its target is only not loaded. The world
	// remembers who each one means, so that the second kind is saved and connected again. FieldKey identifies
	// the pointer within its owner.

	/** The pointer means Target, whether that is loaded or not. A null Target means nobody. */
	void SetReference(Handle Owner, std::uint64_t FieldKey, const ObjectId& Target);
	ObjectId GetReference(Handle Owner, std::uint64_t FieldKey) const;
	/** The pointer is null in the game. Returns what to save: its target if that is not loaded, otherwise nobody. */
	ObjectId SeeNull(Handle Owner, std::uint64_t FieldKey);
	/** The live objects with a reference that means Target. */
	std::vector<Handle> ReferencesTo(const ObjectId& Target) const;
	/**
	 * When an object goes, the game's pointers to it become null, and nobody can tell any more whether a pointer
	 * was set or cleared since its owner was last looked at. So before an object goes, call SetReference for every
	 * pointer of these owners, and SeeNull for those that are null. When it goes for good, only the few owners that
	 * also refer to something absent matter.
	 */
	std::vector<Handle> LookBeforeLosing(bool bDestroyed) const;

	// Names and bytes that many objects share are stored once.

	TypeId LearnName(std::string_view Name);
	/** Empty when neither this game nor the save knows it. Follows renames. */
	std::string NameOf(TypeId Type) const;
	std::uint64_t Share(Scope Where, const Bytes& Content);
	const Bytes* FindShared(Scope Where, std::uint64_t Id) const;

	// Changes.

	bool MarkDirty(Handle Object);
	/** False when nothing changed since the last look; the look is then complete. */
	bool NeedsCapture(Handle Object, std::uint64_t Fingerprint);
	/** Fails when the object is too large to be read again. Its last record then stays, and NeedsCapture asks again. */
	bool Submit(Handle Object, const PartList& Current);
	/** Saved fields that did not fit into the object. They stay in the save until the object has a value of its own there. */
	void KeepUnfit(Handle Object, const PartList& Unfit);
	/** For finding forgotten MarkDirty calls: false when an Explicit object changed without one. */
	bool Audit(Handle Object, std::uint64_t Fingerprint);

	bool BeginGather();
	bool IsGathering() const { return Phase != PhaseType::Idle; }
	void BeginCut();
	bool Next(Handle& Object);
	/** All changes since the last cut. Fails while Next has more. */
	bool EndCut(ChangeSet& Result);
	/** Objects that kept changing while the last cut was taken. Anything but 0 is a bug in the game. */
	std::size_t Unstable() const { return UnstableCount; }

	std::size_t LiveCount() const { return LiveIndex.size(); }
	std::size_t SavedCount() const { return Entries.size(); }

private:
	struct Entry
	{
		/** Null: removed, but that is not in a cut yet. */
		Blob What;
		std::uint64_t Level = 0;
		ObjectKind Kind = ObjectKind::Placed;
		bool bDestroyed = false;
		bool bReadable = false;
		bool bStaged = false;
	};
	struct Live
	{
		ObjectInfo Info;
		std::uint32_t Generation = 1;
		std::uint8_t LooksInCut = 0;
		bool bInUse = false;
		bool bReadOnly = false;
		bool bDirty = false;
		bool bQueued = false;
		bool bVisited = false;
		bool bHasFingerprint = false;
		std::uint64_t Fingerprint = 0;
		/** The defaults, encoded because there are thousands of them. */
		Bytes Defaults;
		/** Saved fields and parts that this version of the game does not have or cannot use. */
		PartList Unknown;
		std::unordered_map<std::uint64_t, ObjectId> References;
	};
	struct IdHash
	{
		std::size_t operator()(const ObjectId& Id) const { return KeyHash()({0, Id}); }
	};
	enum class PhaseType : std::uint8_t { Idle, Copying, Cutting };

	static Key ObjectKey(const ObjectInfo& Info) { return {ObjectSpace(Info.Where), Info.Id}; }
	static Handle MakeHandle(std::size_t Index, std::uint32_t Generation) { return (std::uint64_t(Generation) << 32) | Index; }
	Live* FindLive(Handle Object);
	const Live* FindLive(Handle Object) const { return const_cast<PersistentWorld*>(this)->FindLive(Object); }
	const Entry* FindEntry(const Key& Where) const;
	void SetEntry(const Key& Where, const ObjectRecord* Header, Bytes&& Content);
	void RemoveEntry(const Key& Where);
	void Stage(const Key& Where, Entry& E);
	void ShareNames(Scope Where, const ObjectRecord& Record);
	/** Migrates every part. False when a part is newer or broken; Note says which. */
	bool Modernize(ObjectRecord& Record, bool& bMigrated, std::string& Note) const;
	void Release(Live& Object);
	void RemoveReferrer(const ObjectId& Target, Handle Owner);
	void Enqueue(std::size_t Index);

	const SchemaRegistry& Schema;
	std::unordered_map<Key, Entry, KeyHash> Entries;
	std::vector<Key> Staged;
	std::vector<Live> Slots;
	std::vector<std::uint32_t> FreeSlots;
	std::unordered_map<Key, std::uint32_t, KeyHash> LiveIndex;
	/** For each target: the owners, and how many of their pointers mean it. */
	std::unordered_map<ObjectId, std::unordered_map<Handle, std::uint32_t>, IdHash> Referrers;
	/** The targets in Referrers that are not live. */
	std::unordered_set<ObjectId, IdHash> Absent;
	std::unordered_map<TypeId, std::string> Names;

	PhaseType Phase = PhaseType::Idle;
	std::vector<Handle> Queue;
	std::size_t QueueAt = 0;
	std::size_t UnstableCount = 0;
};
}
