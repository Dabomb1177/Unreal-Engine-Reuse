#include "Core/PersistWorld.h"

#include <algorithm>

namespace reuse::worldpersist
{
namespace
{
constexpr std::uint8_t RecordFormat = 1;
constexpr std::uint8_t DestroyedFlag = 0x80;
constexpr std::uint64_t MaxParts = 4096;
/** Looks at one object within one cut before it counts as unstable. */
constexpr std::uint8_t MaxLooksInCut = 8;

/** The second half of a shared entry's id. */
constexpr std::uint64_t SharedName = 1;
constexpr std::uint64_t SharedBytes = 2;

bool PartBefore(const Part& L, const Part& R)
{
	return L.Slot != R.Slot ? L.Slot < R.Slot : L.Type < R.Type;
}

const Part* FindPart(const PartList& Parts, NameId Slot, TypeId Type)
{
	const auto Found = std::find_if(Parts.begin(), Parts.end(), [&](const Part& P) { return P.Slot == Slot && P.Type == Type; });
	return Found == Parts.end() ? nullptr : &*Found;
}

bool EncodeParts(const PartList& Parts, Bytes& Target)
{
	std::vector<const Part*> Sorted;
	Sorted.reserve(Parts.size());
	for (const Part& P : Parts)
	{
		Sorted.push_back(&P);
	}
	std::sort(Sorted.begin(), Sorted.end(), [](const Part* L, const Part* R) { return PartBefore(*L, *R); });
	ByteWriter To(Target);
	To.Varint(Parts.size());
	for (std::size_t I = 0; I < Sorted.size(); ++I)
	{
		const Part& P = *Sorted[I];
		To.U32(P.Slot);
		To.U64(P.Type);
		To.Varint(P.Version);
		const bool bTwice = I > 0 && !PartBefore(*Sorted[I - 1], P);
		if (bTwice || !P.Fields.IsStruct() || !Encode(P.Fields, Target))
		{
			return false;
		}
	}
	return Parts.size() <= MaxParts;
}

bool DecodeParts(ByteReader& From, PartList& Parts)
{
	Parts.clear();
	const std::uint64_t Count = From.Varint();
	for (std::uint64_t I = 0; I < Count && Count <= MaxParts && From.Ok(); ++I)
	{
		Part P;
		P.Slot = From.U32();
		P.Type = From.U64();
		const std::uint64_t Version = From.Varint();
		P.Version = static_cast<std::uint32_t>(std::min<std::uint64_t>(Version, 0xFFFFFFFFu));
		if (!Decode(From, P.Fields) || !P.Fields.IsStruct() || P.Version != Version || (!Parts.empty() && !PartBefore(Parts.back(), P)))
		{
			From.Fail();
		}
		Parts.push_back(std::move(P));
	}
	return From.Ok() && Count <= MaxParts;
}

void RedirectReferences(Value& V, const SchemaRegistry& Schema)
{
	if (ObjectId* Id = V.As<ObjectId>())
	{
		*Id = Schema.ResolveObject(*Id);
	}
	else if (ValueArray* Array = V.As<ValueArray>())
	{
		for (Value& Element : *Array)
		{
			RedirectReferences(Element, Schema);
		}
	}
	else if (FieldList* Fields = V.As<FieldList>())
	{
		for (Field& F : *Fields)
		{
			RedirectReferences(F.Content, Schema);
		}
	}
}
}

bool EncodeRecord(const ObjectRecord& Record, Bytes& Target)
{
	const std::size_t Before = Target.size();
	ByteWriter To(Target);
	To.U8(RecordFormat);
	To.U8(static_cast<std::uint8_t>(Record.Kind) | (Record.bDestroyed ? DestroyedFlag : 0));
	To.U64(Record.Level);
	To.U64(Record.Class);
	if (!EncodeParts(Record.Parts, Target))
	{
		Target.resize(Before);
		return false;
	}
	return true;
}

bool DecodeRecord(std::span<const std::uint8_t> Content, ObjectRecord& Result)
{
	ByteReader From(Content);
	const bool bFormat = From.U8() == RecordFormat;
	const std::uint8_t Flags = From.U8();
	Result.bDestroyed = (Flags & DestroyedFlag) != 0;
	const std::uint8_t Kind = Flags & ~DestroyedFlag;
	Result.Kind = static_cast<ObjectKind>(Kind);
	Result.Level = From.U64();
	Result.Class = From.U64();
	return bFormat && Kind <= static_cast<std::uint8_t>(ObjectKind::Player) && DecodeParts(From, Result.Parts) && From.Finished();
}

PersistentWorld::LoadReport PersistentWorld::Load(Scope Where, const StateMap& State)
{
	LoadReport Report;
	for (Live& L : Slots)
	{
		if (L.bInUse && L.Info.Where == Where)
		{
			Release(L);
		}
	}
	const auto InScope = [Where](const Key& K) { return K.Space == ObjectSpace(Where) || K.Space == SharedSpace(Where); };
	std::erase_if(Entries, [&](const auto& E) { return InScope(E.first); });
	std::erase_if(Staged, InScope);
	Phase = PhaseType::Idle;
	Queue.clear();
	QueueAt = 0;

	ObjectRecord Record;
	std::vector<Key> Moved;
	for (const auto& [K, What] : State)
	{
		if (!InScope(K) || !What)
		{
			continue;
		}
		Entry& E = Entries[K];
		E.What = What;
		if (K.Space != ObjectSpace(Where))
		{
			continue;
		}
		E.bReadable = DecodeRecord(*What, Record);
		if (!E.bReadable)
		{
			++Report.Unreadable;
			continue;
		}
		E.Kind = Record.Kind;
		E.Level = Record.Level;
		E.bDestroyed = Record.bDestroyed;
		++(E.bDestroyed ? Report.Destroyed : Report.Objects);
		if (Schema.HasRenamedObjects() && Schema.ResolveObject(K.Id) != K.Id)
		{
			Moved.push_back(K);
		}
	}
	// In a fixed order, because two old names may lead to the same new one.
	std::sort(Moved.begin(), Moved.end());
	for (const Key& Old : Moved)
	{
		const Key New{Old.Space, Schema.ResolveObject(Old.Id)};
		if (!FindEntry(New))
		{
			Entry Copy = Entries[Old];
			Copy.bStaged = false;
			Stage(New, Entries[New] = Copy);
		}
		RemoveEntry(Old);
	}
	return Report;
}

PersistentWorld::Live* PersistentWorld::FindLive(Handle Object)
{
	const std::size_t Index = static_cast<std::uint32_t>(Object);
	if (Index >= Slots.size() || !Slots[Index].bInUse || Slots[Index].Generation != Object >> 32)
	{
		return nullptr;
	}
	return &Slots[Index];
}

const PersistentWorld::Entry* PersistentWorld::FindEntry(const Key& Where) const
{
	const auto Found = Entries.find(Where);
	return Found != Entries.end() && Found->second.What ? &Found->second : nullptr;
}

void PersistentWorld::Stage(const Key& Where, Entry& E)
{
	if (!E.bStaged)
	{
		E.bStaged = true;
		Staged.push_back(Where);
	}
}

void PersistentWorld::SetEntry(const Key& Where, const ObjectRecord* Header, Bytes&& Content)
{
	Entry& E = Entries[Where];
	if (E.What && *E.What == Content)
	{
		return;
	}
	E.What = std::make_shared<const Bytes>(std::move(Content));
	E.bReadable = true;
	if (Header)
	{
		E.Kind = Header->Kind;
		E.Level = Header->Level;
		E.bDestroyed = Header->bDestroyed;
	}
	Stage(Where, E);
}

void PersistentWorld::RemoveEntry(const Key& Where)
{
	const auto Found = Entries.find(Where);
	if (Found != Entries.end() && Found->second.What)
	{
		Found->second.What = nullptr;
		Stage(Where, Found->second);
	}
}

bool PersistentWorld::Modernize(ObjectRecord& Record, bool& bMigrated, std::string& Note) const
{
	bool bAll = true;
	bMigrated = false;
	for (Part& P : Record.Parts)
	{
		std::string Why;
		switch (Schema.Migrate(P.Type, P.Version, P.Fields, &Why))
		{
		case SchemaRegistry::Outcome::Current: break;
		case SchemaRegistry::Outcome::Migrated: bMigrated = true; break;
		case SchemaRegistry::Outcome::Newer:
			bAll = false;
			Note += (Note.empty() ? "" : "; ") + Why;
			break;
		case SchemaRegistry::Outcome::Failed:
			bAll = false;
			Note += (Note.empty() ? "" : "; ") + Why;
			// Old fields mean nothing to the current class.
			P.Fields = Value::MakeStruct();
			break;
		}
		if (Schema.HasRenamedObjects())
		{
			RedirectReferences(P.Fields, Schema);
		}
	}
	if (Record.Class != 0 && Schema.ResolveType(Record.Class) != Record.Class)
	{
		Record.Class = Schema.ResolveType(Record.Class);
		bMigrated = true;
	}
	return bAll;
}

Registration PersistentWorld::Register(const ObjectInfo& Info, const PartList& Defaults, const PartList* Now, const MergeRules& Rules)
{
	Registration Result;
	const Key Where = ObjectKey(Info);
	const auto Existing = LiveIndex.find(Where);
	Bytes Encoded, Unused;
	if (Info.Id.IsNull() || !EncodeParts(Defaults, Encoded) || (Now && !EncodeParts(*Now, Unused)))
	{
		Result.Note = Info.Id.IsNull() ? "the id is empty" : "the values are too large or name a part twice";
		return Result;
	}
	if (Existing != LiveIndex.end())
	{
		if (Info.Kind != ObjectKind::Player)
		{
			Result.Note = "another live object has the same id";
			return Result;
		}
		Release(Slots[Existing->second]);
	}

	const Entry* Saved = FindEntry(Where);
	ObjectRecord Record;
	bool bMigrated = false;
	if (Saved)
	{
		if (Saved->bDestroyed)
		{
			Result.Result = Registration::Status::Destroyed;
			return Result;
		}
		if (!Saved->bReadable || !DecodeRecord(*Saved->What, Record))
		{
			Result.bReadOnly = true;
			Result.Note = "the saved record is not readable";
			Record.Parts.clear();
		}
		else
		{
			Result.bReadOnly = !Modernize(Record, bMigrated, Result.Note);
		}
	}

	std::uint32_t Index = static_cast<std::uint32_t>(Slots.size());
	if (FreeSlots.empty())
	{
		Slots.emplace_back();
	}
	else
	{
		Index = FreeSlots.back();
		FreeSlots.pop_back();
	}
	Live& L = Slots[Index];
	L.bInUse = true;
	L.Info = Info;
	L.bReadOnly = Result.bReadOnly;
	L.Defaults.assign(Encoded.begin(), Encoded.end()); // A copy, because it takes no more memory than needed.
	LiveIndex[Where] = Index;
	Absent.erase(Info.Id);
	Result.Object = MakeHandle(Index, L.Generation);
	Result.Result = Saved ? Registration::Status::Known : Registration::Status::New;

	for (Part& P : Record.Parts)
	{
		const Part* Base = FindPart(Defaults, P.Slot, P.Type);
		if (!Base)
		{
			L.Unknown.push_back(std::move(P));
			continue;
		}
		if (!Base->bOpen)
		{
			Value Extra = UnknownFields(P.Fields, Base->Fields);
			if (!Extra.Fields().empty())
			{
				L.Unknown.push_back({P.Slot, P.Type, P.Version, false, std::move(Extra)});
			}
		}
		if (const Part* Mine = Now ? FindPart(*Now, P.Slot, P.Type) : nullptr)
		{
			const Value Merged = MergeStructs(Base->Fields, ApplyDelta(Base->Fields, P.Fields), Mine->Fields, Rules);
			P.Fields = MakeDelta(Merged, Mine->Fields);
		}
		Result.Changes.push_back(std::move(P));
	}
	// A spawned object must be in the save even if it never changes, and migrated data is written in its new form.
	L.bDirty = bMigrated || Now || (!Saved && Info.Kind != ObjectKind::Placed);
	if (Phase != PhaseType::Idle && L.bDirty)
	{
		MarkDirty(Result.Object);
	}
	return Result;
}

void PersistentWorld::Release(Live& L)
{
	const std::uint32_t Index = static_cast<std::uint32_t>(&L - Slots.data());
	const Handle Self = MakeHandle(Index, L.Generation);
	for (const auto& [FieldKey, Target] : L.References)
	{
		RemoveReferrer(Target, Self);
	}
	LiveIndex.erase(ObjectKey(L.Info));
	if (Referrers.contains(L.Info.Id))
	{
		Absent.insert(L.Info.Id);
	}
	const std::uint32_t Generation = L.Generation + 1;
	L = {};
	L.Generation = Generation ? Generation : 1;
	FreeSlots.push_back(Index);
}

bool PersistentWorld::Unregister(Handle Object, bool bDestroyed)
{
	Live* L = FindLive(Object);
	if (!L)
	{
		return false;
	}
	const Key Where = ObjectKey(L->Info);
	if (bDestroyed)
	{
		if (!L->bReadOnly)
		{
			if (L->Info.Kind == ObjectKind::Placed)
			{
				ObjectRecord Tombstone;
				Tombstone.bDestroyed = true;
				Tombstone.Level = L->Info.Level;
				Bytes Content;
				EncodeRecord(Tombstone, Content);
				SetEntry(Where, &Tombstone, std::move(Content));
			}
			else
			{
				RemoveEntry(Where);
			}
		}
		for (const Handle Owner : ReferencesTo(L->Info.Id))
		{
			std::erase_if(FindLive(Owner)->References, [&](const auto& R) { return R.second == L->Info.Id; });
		}
		Referrers.erase(L->Info.Id);
	}
	Release(*L);
	return true;
}

PartList PersistentWorld::DefaultsOf(Handle Object) const
{
	PartList Defaults;
	if (const Live* L = FindLive(Object))
	{
		ByteReader From(L->Defaults);
		DecodeParts(From, Defaults);
	}
	return Defaults;
}

Handle PersistentWorld::FindObject(const ObjectId& Id) const
{
	for (const Scope Where : {Scope::World, Scope::Profile})
	{
		const auto Found = LiveIndex.find({ObjectSpace(Where), Id});
		if (Found != LiveIndex.end())
		{
			return MakeHandle(Found->second, Slots[Found->second].Generation);
		}
	}
	return 0;
}

PersistentWorld::Presence PersistentWorld::Locate(const ObjectId& Id) const
{
	if (FindObject(Id))
	{
		return Presence::Live;
	}
	for (const Scope Where : {Scope::World, Scope::Profile})
	{
		if (const Entry* E = FindEntry({ObjectSpace(Where), Id}))
		{
			return E->bDestroyed ? Presence::Destroyed : Presence::Saved;
		}
	}
	return Presence::Unknown;
}

bool PersistentWorld::Read(const ObjectId& Id, ObjectRecord& Result) const
{
	const Entry* E = FindEntry({ObjectSpace(Scope::World), Id});
	E = E ? E : FindEntry({ObjectSpace(Scope::Profile), Id});
	if (!E || !DecodeRecord(*E->What, Result))
	{
		return false;
	}
	bool bMigrated = false;
	std::string Note;
	Modernize(Result, bMigrated, Note);
	return true;
}

std::vector<ObjectId> PersistentWorld::SpawnedIn(std::uint64_t Level) const
{
	std::vector<ObjectId> Found;
	for (const auto& [K, E] : Entries)
	{
		if (K.Space == ObjectSpace(Scope::World) && E.What && E.bReadable && E.Kind == ObjectKind::Spawned && E.Level == Level && !LiveIndex.contains(K))
		{
			Found.push_back(K.Id);
		}
	}
	std::sort(Found.begin(), Found.end());
	return Found;
}

std::vector<ObjectId> PersistentWorld::MissingIn(std::uint64_t Level) const
{
	std::vector<ObjectId> Found;
	for (const auto& [K, E] : Entries)
	{
		if (K.Space == ObjectSpace(Scope::World) && E.What && E.bReadable && E.Kind == ObjectKind::Placed && !E.bDestroyed && E.Level == Level && !LiveIndex.contains(K))
		{
			Found.push_back(K.Id);
		}
	}
	std::sort(Found.begin(), Found.end());
	return Found;
}

void PersistentWorld::RemoveReferrer(const ObjectId& Target, Handle Owner)
{
	const auto Owners = Referrers.find(Target);
	const auto Count = Owners->second.find(Owner);
	if (--Count->second == 0)
	{
		Owners->second.erase(Count);
		if (Owners->second.empty())
		{
			Referrers.erase(Owners);
			Absent.erase(Target);
		}
	}
}

void PersistentWorld::SetReference(Handle Owner, std::uint64_t FieldKey, const ObjectId& Target)
{
	Live* L = FindLive(Owner);
	if (!L)
	{
		return;
	}
	const auto Old = L->References.find(FieldKey);
	if (Old != L->References.end())
	{
		if (Old->second == Target)
		{
			return;
		}
		RemoveReferrer(Old->second, Owner);
		L->References.erase(Old);
	}
	if (!Target.IsNull())
	{
		L->References[FieldKey] = Target;
		++Referrers[Target][Owner];
		if (!FindObject(Target))
		{
			Absent.insert(Target);
		}
	}
}

ObjectId PersistentWorld::GetReference(Handle Owner, std::uint64_t FieldKey) const
{
	if (const Live* L = FindLive(Owner))
	{
		if (const auto Found = L->References.find(FieldKey); Found != L->References.end())
		{
			return Found->second;
		}
	}
	return {};
}

ObjectId PersistentWorld::SeeNull(Handle Owner, std::uint64_t FieldKey)
{
	const ObjectId Target = GetReference(Owner, FieldKey);
	const Presence Where = Target.IsNull() ? Presence::Destroyed : Locate(Target);
	if (Where == Presence::Saved || Where == Presence::Unknown)
	{
		return Target;
	}
	// The target is there and the pointer does not point to it, so the game cleared it.
	SetReference(Owner, FieldKey, {});
	return {};
}

std::vector<Handle> PersistentWorld::ReferencesTo(const ObjectId& Target) const
{
	std::vector<Handle> Owners;
	if (const auto Found = Referrers.find(Target); Found != Referrers.end())
	{
		for (const auto& [Owner, Count] : Found->second)
		{
			Owners.push_back(Owner);
		}
	}
	std::sort(Owners.begin(), Owners.end());
	return Owners;
}

std::vector<Handle> PersistentWorld::LookBeforeLosing(bool bDestroyed) const
{
	std::vector<Handle> Owners;
	const auto AddUnseen = [&](Handle Owner)
	{
		const Live* L = FindLive(Owner);
		if (L->bDirty || L->Info.Track == Tracking::Automatic)
		{
			Owners.push_back(Owner);
		}
	};
	if (bDestroyed)
	{
		for (const ObjectId& Target : Absent)
		{
			for (const auto& [Owner, Count] : Referrers.at(Target))
			{
				AddUnseen(Owner);
			}
		}
	}
	else
	{
		for (const auto& [Where, Index] : LiveIndex)
		{
			AddUnseen(MakeHandle(Index, Slots[Index].Generation));
		}
	}
	std::sort(Owners.begin(), Owners.end());
	Owners.erase(std::unique(Owners.begin(), Owners.end()), Owners.end());
	return Owners;
}

TypeId PersistentWorld::LearnName(std::string_view Name)
{
	const TypeId Type = MakeLongId(Name);
	Names.try_emplace(Type, Name);
	return Type;
}

std::string PersistentWorld::NameOf(TypeId Type) const
{
	Type = Schema.ResolveType(Type);
	if (const auto Found = Names.find(Type); Found != Names.end())
	{
		return Found->second;
	}
	if (!Schema.NameOf(Type).empty())
	{
		return std::string(Schema.NameOf(Type));
	}
	for (const Scope Where : {Scope::World, Scope::Profile})
	{
		if (const Entry* E = FindEntry({SharedSpace(Where), {Type, SharedName}}))
		{
			return std::string(E->What->begin(), E->What->end());
		}
	}
	return {};
}

void PersistentWorld::ShareNames(Scope Where, const ObjectRecord& Record)
{
	const auto ShareName = [&](TypeId Type)
	{
		const Key K{SharedSpace(Where), {Type, SharedName}};
		if (Type == 0 || FindEntry(K))
		{
			return;
		}
		if (const auto Found = Names.find(Type); Found != Names.end())
		{
			SetEntry(K, nullptr, Bytes(Found->second.begin(), Found->second.end()));
		}
	};
	ShareName(Record.Class);
	for (const Part& P : Record.Parts)
	{
		ShareName(P.Type);
	}
}

std::uint64_t PersistentWorld::Share(Scope Where, const Bytes& Content)
{
	const std::uint64_t Id = Hash64(Content.data(), Content.size());
	const Key K{SharedSpace(Where), {Id, SharedBytes}};
	if (!FindEntry(K))
	{
		SetEntry(K, nullptr, Bytes(Content));
	}
	return Id;
}

const Bytes* PersistentWorld::FindShared(Scope Where, std::uint64_t Id) const
{
	const Entry* E = FindEntry({SharedSpace(Where), {Id, SharedBytes}});
	return E ? E->What.get() : nullptr;
}

void PersistentWorld::Enqueue(std::size_t Index)
{
	Live& L = Slots[Index];
	if (!L.bQueued)
	{
		L.bQueued = true;
		Queue.push_back(MakeHandle(Index, L.Generation));
	}
}

bool PersistentWorld::MarkDirty(Handle Object)
{
	Live* L = FindLive(Object);
	if (!L)
	{
		return false;
	}
	L->bDirty = true;
	const std::size_t Index = static_cast<std::uint32_t>(Object);
	if (Phase == PhaseType::Copying)
	{
		// Once it was visited, only the cut looks at it again.
		if (!L->bVisited && !L->bReadOnly)
		{
			Enqueue(Index);
		}
	}
	else if (Phase == PhaseType::Cutting && !L->bReadOnly && !L->bQueued)
	{
		if (L->LooksInCut < MaxLooksInCut)
		{
			Enqueue(Index);
		}
		else
		{
			++UnstableCount;
		}
	}
	return true;
}

bool PersistentWorld::NeedsCapture(Handle Object, std::uint64_t Fingerprint)
{
	Live* L = FindLive(Object);
	if (!L || L->bReadOnly)
	{
		return false;
	}
	if (L->bHasFingerprint && L->Fingerprint == Fingerprint)
	{
		L->bDirty = false;
		return false;
	}
	L->bHasFingerprint = true;
	L->Fingerprint = Fingerprint;
	return true;
}

bool PersistentWorld::Submit(Handle Object, const PartList& Current)
{
	Live* L = FindLive(Object);
	if (!L || L->bReadOnly)
	{
		return false;
	}
	const PartList Defaults = DefaultsOf(Object);
	ObjectRecord Record;
	Record.Kind = L->Info.Kind;
	Record.Level = L->Info.Level;
	Record.Class = L->Info.Kind == ObjectKind::Spawned ? L->Info.Class : 0;
	for (const Part& P : Current)
	{
		const Part* Base = P.bOpen ? nullptr : FindPart(Defaults, P.Slot, P.Type);
		Value Delta = Base ? MakeDelta(P.Fields, Base->Fields) : P.Fields;
		if (const Part* Extra = FindPart(L->Unknown, P.Slot, P.Type))
		{
			KeepFields(Delta, Extra->Fields);
		}
		if (!Delta.Fields().empty())
		{
			Record.Parts.push_back({P.Slot, P.Type, Schema.CurrentVersion(P.Type), false, std::move(Delta)});
		}
	}
	for (const Part& P : L->Unknown)
	{
		if (!FindPart(Current, P.Slot, P.Type))
		{
			Record.Parts.push_back(P);
		}
	}

	const Key Where = ObjectKey(L->Info);
	Bytes Content;
	if (!EncodeRecord(Record, Content))
	{
		L->bHasFingerprint = false;
		return false;
	}
	L->bDirty = false;
	if (L->Info.Track == Tracking::Explicit)
	{
		L->bHasFingerprint = false;
	}
	if (Record.Kind == ObjectKind::Placed && Record.Parts.empty())
	{
		RemoveEntry(Where);
		return true;
	}
	SetEntry(Where, &Record, std::move(Content));
	ShareNames(L->Info.Where, Record);
	return true;
}

void PersistentWorld::KeepUnfit(Handle Object, const PartList& Unfit)
{
	Live* L = FindLive(Object);
	for (std::size_t I = 0; L && I < Unfit.size(); ++I)
	{
		const Part& P = Unfit[I];
		if (Part* Known = const_cast<Part*>(FindPart(L->Unknown, P.Slot, P.Type)))
		{
			KeepFields(Known->Fields, P.Fields);
		}
		else
		{
			L->Unknown.push_back({P.Slot, P.Type, Schema.CurrentVersion(P.Type), false, P.Fields});
		}
	}
}

bool PersistentWorld::Audit(Handle Object, std::uint64_t Fingerprint)
{
	Live* L = FindLive(Object);
	if (!L || L->bDirty || L->bReadOnly || L->Info.Track != Tracking::Explicit)
	{
		return true;
	}
	const bool bSame = !L->bHasFingerprint || L->Fingerprint == Fingerprint;
	L->bHasFingerprint = true;
	L->Fingerprint = Fingerprint;
	return bSame;
}

bool PersistentWorld::BeginGather()
{
	if (Phase != PhaseType::Idle)
	{
		return false;
	}
	Phase = PhaseType::Copying;
	Queue.clear();
	QueueAt = 0;
	UnstableCount = 0;
	for (std::size_t I = 0; I < Slots.size(); ++I)
	{
		Live& L = Slots[I];
		L.bQueued = L.bVisited = false;
		if (L.bInUse && !L.bReadOnly && (L.bDirty || L.Info.Track == Tracking::Automatic))
		{
			Enqueue(I);
		}
	}
	return true;
}

void PersistentWorld::BeginCut()
{
	if (Phase != PhaseType::Copying)
	{
		return;
	}
	Phase = PhaseType::Cutting;
	Queue.clear();
	QueueAt = 0;
	for (std::size_t I = 0; I < Slots.size(); ++I)
	{
		Live& L = Slots[I];
		L.bQueued = false;
		L.LooksInCut = 0;
		if (L.bInUse && !L.bReadOnly && (L.bDirty || L.Info.Track == Tracking::Automatic))
		{
			Enqueue(I);
		}
	}
}

bool PersistentWorld::Next(Handle& Object)
{
	while (QueueAt < Queue.size())
	{
		const Handle H = Queue[QueueAt++];
		Live* L = FindLive(H);
		if (!L)
		{
			continue;
		}
		L->bQueued = false;
		if (!L->bDirty && L->Info.Track == Tracking::Explicit)
		{
			continue;
		}
		L->bVisited = true;
		++L->LooksInCut;
		Object = H;
		return true;
	}
	return false;
}

bool PersistentWorld::EndCut(ChangeSet& Result)
{
	if (Phase != PhaseType::Cutting || QueueAt < Queue.size())
	{
		return false;
	}
	Phase = PhaseType::Idle;
	Result.clear();
	Result.reserve(Staged.size());
	for (const Key& Where : Staged)
	{
		const auto Found = Entries.find(Where);
		Result.push_back({Where, Found->second.What});
		if (Found->second.What)
		{
			Found->second.bStaged = false;
		}
		else
		{
			Entries.erase(Found);
		}
	}
	Staged.clear();
	return true;
}
}
