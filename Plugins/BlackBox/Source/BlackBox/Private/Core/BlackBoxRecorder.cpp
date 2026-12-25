#include "Core/BlackBoxRecorder.h"

#include "Core/BlackBoxFormat.h"
#include "Core/BlackBoxThreads.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <numeric>

namespace reuse::blackbox
{
namespace
{
constexpr int ChunksBetweenRepeats = 64; // how often a file repeats its definitions
constexpr int MaxStorageFailures = 5; // before it is left alone for a while
constexpr TimeUs StorageRest = 30'000'000;
constexpr std::size_t MaxChunkBytes = 256 * 1024;
constexpr std::uint64_t IdBlock = 1024;
constexpr TypeId LostType = 1, SyncType = 2, SameType = 3; // about the recording itself; the game's come after

/** Names that mean something else in queries. The second group only does so for decisions. */
constexpr std::string_view ReservedNames[] = {"time", "type", "entity", "kind", "name", "id", "cause", "weight",
	"source", "and", "or", "not", "in", "true", "false"};
constexpr std::string_view DecisionNames[] = {"choice", "score", "margin", "runner_up"};

bool Contains(std::span<const std::string_view> Names, std::string_view Name)
{
	return std::any_of(Names.begin(), Names.end(), [&](std::string_view N) { return SameText(N, Name); });
}

Value Fit(const Value& V, Kind Wanted)
{
	if (V.Type == Wanted && Wanted != Kind::Entity && Wanted != Kind::Event)
	{
		return V;
	}
	const bool bWhole = V.Type == Kind::Int || V.Type == Kind::Bool;
	switch (Wanted)
	{
	case Kind::Int:
		if (V.Type == Kind::Float && std::fabs(V.Float) < 0x1p62)
		{
			return Value::OfInt(std::llround(V.Float));
		}
		return bWhole ? Value::OfInt(V.Int) : Value();
	case Kind::Float:
		return bWhole ? Value::OfFloat(double(V.Int)) : Value();
	case Kind::Bool:
		return bWhole ? Value::OfBool(V.Int != 0) : Value();
	case Kind::Entity:
	case Kind::Event:
		return V.Type == Wanted && V.Int > 0 && EntityId(V.Int) <= MaxEntityId ? V : Value();
	default:
		return {};
	}
}

/** Reads back what RecordWriter wrote. */
struct RecordReader
{
	const std::uint8_t* At;

	template <class T>
	T Plain()
	{
		T V;
		std::memcpy(&V, At, sizeof(V));
		At += sizeof(V);
		return V;
	}
	std::string_view Text()
	{
		const std::uint16_t Size = Plain<std::uint16_t>();
		const std::string_view V(reinterpret_cast<const char*>(At), Size);
		At += Size;
		return V;
	}
	Value OneValue()
	{
		Value V;
		V.Type = Plain<Kind>();
		switch (V.Type)
		{
		case Kind::None: break;
		case Kind::Text: V.Text = Text(); break;
		case Kind::Position: V.Tenths = Plain<std::array<std::int32_t, 3>>(); break;
		case Kind::Float: V.Float = Plain<double>(); break;
		default: V.Int = Plain<std::int64_t>(); break;
		}
		return V;
	}
};

struct PendingOption
{
	std::int64_t Name;
	double Score;
	std::uint32_t FirstWeight;
	std::uint32_t Weights;
};

struct PendingEvent
{
	RecordHead Head;
	const Schema* Type;
	std::uint32_t FirstValue;
	std::uint32_t FirstOption;
};

/** Events that did not reach the recording. */
struct Loss
{
	TimeUs Time;
	TypeId Type;
	std::int64_t Count;
};

/** Events on their way into one chunk. Texts are string numbers, or -1 - position in Literals. */
struct Batch
{
	std::vector<PendingEvent> Events;
	std::vector<Value> Values;
	std::vector<PendingOption> Options;
	std::vector<double> Weights;
	std::vector<std::string> Literals;
	std::vector<Loss> Losses; // that the events tell of, in case they get lost themselves
	std::size_t Size = 0; // about how many bytes the chunk will have at most
	TimeUs OpenedAt = 0;

	void Clear()
	{
		Events.clear();
		Values.clear();
		Options.clear();
		Weights.clear();
		Literals.clear();
		Losses.clear();
		Size = 0;
	}
};

struct KeptChunk
{
	ChunkHeader Header;
	Bytes Data;
};

struct OpenFile
{
	std::string Name;
	std::uint32_t Segment = 0;
	bool bOpen = false;
	std::uint64_t Size = 0;
	int EventChunks = 0;
	Definitions::Mark Known;
	std::vector<IndexEntry> Index;
};

/** Writes the events of a batch as the payload of a chunk. */
class ChunkEncoder
{
public:
	ChunkHeader Encode(const Batch& Source, Bytes& Payload);

private:
	void WriteEvent(const Batch& Source, std::uint32_t Number, Bytes& Payload);
	static void WriteTextRef(const Batch& Source, ByteWriter& Out, std::int64_t Text)
	{
		Out.Varint(Text >= 0 ? std::uint64_t(Text) + 1 : 0);
		if (Text < 0)
		{
			Out.Text(Source.Literals[std::size_t(-1 - Text)]);
		}
	}

	std::vector<std::uint32_t> Order;
	std::array<std::uint16_t, MaxTypes> Place{}; // of a type in the directory
	std::unordered_map<std::uint64_t, std::uint32_t> Latest; // event of a type and entity
	std::vector<EntityId> LastEntity; // for each type in the directory
	Directory Contents;
	TimeUs Time = 0;
	EventId Id = 0;
	EntityId Entity = 0;
};

ChunkHeader ChunkEncoder::Encode(const Batch& Source, Bytes& Payload)
{
	const std::vector<PendingEvent>& Events = Source.Events;
	Order.resize(Events.size());
	std::iota(Order.begin(), Order.end(), 0u);
	std::sort(Order.begin(), Order.end(), [&](std::uint32_t A, std::uint32_t B)
	{
		const RecordHead &X = Events[A].Head, &Y = Events[B].Head;
		return X.Time != Y.Time ? X.Time < Y.Time : X.Id < Y.Id;
	});

	Contents = {};
	Contents.FirstId = Events[0].Head.Id;
	Place.fill(0xFFFF);
	for (const PendingEvent& E : Events)
	{
		std::uint16_t& Where = Place[E.Head.Type];
		if (Where == 0xFFFF)
		{
			Where = std::uint16_t(Contents.Types.size());
			TypeEntry& Entry = Contents.Types.emplace_back();
			Entry.Id = E.Head.Type;
			Entry.Flags = std::uint8_t((E.Type->bDecision ? TypeIsDecision : 0) | (E.Type->Keep == Lane::Main ? TypeIsMain : 0));
			for (const Field& F : E.Type->Fields)
			{
				Entry.Fields.push_back(F.Type);
			}
		}
		++Contents.Types[Where].Events;
		Contents.Types[Where].Weighted += std::uint64_t(1) << E.Head.Shift;
		Contents.FirstId = std::min(Contents.FirstId, E.Head.Id);
		Contents.LastId = std::max(Contents.LastId, E.Head.Id);
		if (E.Head.Entity)
		{
			Contents.Entities.push_back(E.Head.Entity);
		}
	}
	for (const Value& V : Source.Values)
	{
		if (V.Type == Kind::Entity)
		{
			Contents.Entities.push_back(EntityId(V.Int));
		}
	}
	std::sort(Contents.Entities.begin(), Contents.Entities.end());
	Contents.Entities.erase(std::unique(Contents.Entities.begin(), Contents.Entities.end()), Contents.Entities.end());
	WriteDirectory(Payload, Contents);

	ChunkHeader Header;
	Header.Type = ChunkKind::Events;
	Header.DirectoryBytes = std::uint32_t(Payload.size());
	Header.Events = std::uint32_t(Events.size());
	Header.First = Events[Order.front()].Head.Time;
	Header.Last = Events[Order.back()].Head.Time;

	Latest.clear();
	LastEntity.assign(Contents.Types.size(), 0);
	Time = Header.First;
	Id = Contents.FirstId;
	Entity = 0;
	for (const std::uint32_t Number : Order)
	{
		WriteEvent(Source, Number, Payload);
	}
	return Header;
}

void ChunkEncoder::WriteEvent(const Batch& Source, std::uint32_t Number, Bytes& Payload)
{
	const PendingEvent& E = Source.Events[Number];
	const std::size_t Fields = E.Type->Fields.size();
	const Value* Values = Source.Values.data() + E.FirstValue;
	std::uint32_t Empty = 0;
	for (std::size_t F = 0; F < Fields; ++F)
	{
		Empty |= Values[F].Type == Kind::None ? 1u << F : 0u;
	}
	const std::uint16_t Where = Place[E.Head.Type];
	const bool bSameEntity = E.Head.Entity == Entity;
	ByteWriter Out(Payload);
	Out.U8(std::uint8_t((E.Head.Cause ? HasCause : 0) | (E.Head.Shift ? HasWeight : 0) | (Empty ? HasEmpty : 0)
		| (bSameEntity ? SameEntity : 0) | std::min<int>(Where, 15) << 4));
	if (Where >= 15)
	{
		Out.Varint(Where);
	}
	Out.Varint(std::uint64_t(E.Head.Time - Time));
	Out.Signed(Minus(std::int64_t(E.Head.Id), std::int64_t(Id)));
	if (!bSameEntity)
	{
		Out.Signed(std::int64_t(E.Head.Entity) - std::int64_t(LastEntity[Where]));
	}
	if (E.Head.Shift)
	{
		Out.U8(E.Head.Shift);
	}
	if (E.Head.Cause)
	{
		Out.Signed(Minus(std::int64_t(E.Head.Id), std::int64_t(E.Head.Cause)));
	}
	if (Empty)
	{
		Out.Varint(Empty);
	}
	Time = E.Head.Time;
	Id = E.Head.Id;
	Entity = LastEntity[Where] = E.Head.Entity;

	const auto [Found, bFirst] = Latest.try_emplace(Entity << 16 | E.Head.Type, Number);
	const Value* Before = bFirst ? nullptr : Source.Values.data() + Source.Events[Found->second].FirstValue;
	Found->second = Number;
	for (std::size_t F = 0; F < Fields; ++F)
	{
		const Value& V = Values[F];
		const bool bDelta = Before && Before[F].Type != Kind::None;
		switch (V.Type)
		{
		case Kind::None: break;
		case Kind::Int:
		case Kind::Entity: Out.Signed(Minus(V.Int, bDelta ? Before[F].Int : 0)); break;
		case Kind::Bool: Out.U8(V.Int != 0); break;
		case Kind::Event: Out.Signed(Minus(std::int64_t(Id), V.Int)); break;
		case Kind::Float: Out.Float(V.Float); break;
		case Kind::Text: WriteTextRef(Source, Out, V.Int); break;
		case Kind::Position:
			for (std::size_t Axis = 0; Axis < 3; ++Axis)
			{
				Out.Signed(std::int64_t(V.Tenths[Axis]) - (bDelta ? Before[F].Tenths[Axis] : 0));
			}
			break;
		}
	}
	if (E.Type->bDecision)
	{
		Out.Varint(std::uint64_t(E.Head.Chosen + 1));
		Out.Varint(E.Head.Options);
		for (std::uint32_t O = 0; O < E.Head.Options; ++O)
		{
			const PendingOption& Choice = Source.Options[E.FirstOption + O];
			WriteTextRef(Source, Out, Choice.Name);
			Out.Float(Choice.Score);
			Out.Varint(Choice.Weights);
			for (std::uint32_t W = 0; W < Choice.Weights; ++W)
			{
				Out.Float(Source.Weights[Choice.FirstWeight + W]);
			}
		}
	}
}

std::uint64_t NextSerial()
{
	static std::atomic<std::uint64_t> Last{0};
	return ++Last;
}
}

struct Recorder::Implementation
{
	Implementation(RecorderConfig InConfig, Storage* InFiles, StorageConfig InFileConfig)
		: Config(std::move(InConfig)), Files(InFiles), FileConfig(std::move(InFileConfig))
		, Defs(Config.MaxStringBytes, std::max<std::size_t>(1, Config.MaxEntities))
	{
		Pool->Capacity = Config.ThreadBufferBytes;
		Pool->Seed = Config.Recording;
		Config.ChunkEvents = std::clamp<std::uint32_t>(Config.ChunkEvents, 1, 1 << 16);
	}

	// ---- any thread ----
	const Schema* TypeOf(TypeId Type) const
	{
		return Type < MaxTypes ? Types[Type].load(std::memory_order_acquire) : nullptr;
	}
	/** The first of IdBlock new ids. Threads take them in blocks, so that they rarely meet. */
	EventId NewIds() { return Config.FirstEvent + NextBlock.fetch_add(1, std::memory_order_relaxed) * IdBlock + 1; }
	TypeId Register(Schema Type);
	EventId PutEvent(TypeId Type, TimeUs Time, EntityId Entity, std::span<const Value> Values,
		std::span<const Option> Options, int Chosen, EventId Cause, bool bDecision);
	void PutEntity(RecordHead::Purpose What, EntityId Entity, std::string_view TypeName, std::string_view Name);
	/** Calls Fill(RecordWriter&) with room for Size bytes and publishes the record. False when there is no room. */
	template <class Function>
	bool Write(Writer& Mine, bool bImportant, std::size_t Size, const RecordHead& Head, Function Fill);

	// ---- whoever holds DrainMutex ----
	bool Collect(TimeUs Now, bool bWait);
	void Take(const RecordHead& Head, const std::uint8_t* Body, TimeUs Now);
	void AddOwn(TypeId Type, TimeUs Time, std::span<const Value> Values, TimeUs Now);
	std::int64_t TextNumber(Batch& Into, std::string_view Text);
	void Seal(Lane Which);
	void SealOld(TimeUs Now);
	void Keep(Lane Which, const ChunkHeader& Header, Bytes Data);
	bool Save(Lane Which, const ChunkHeader& Header, const Bytes& Data);
	void Lose(const Loss& What);
	bool AppendChunk(Lane Which, const ChunkHeader& Header, const Bytes& Data);
	void FinishFile(Lane Which);
	void Rotate();
	Notes Info(std::string_view LaneName, std::uint32_t Segment) const;

	RecorderConfig Config;
	const std::uint64_t Serial = NextSerial();
	const std::shared_ptr<WriterPool> Pool = std::make_shared<WriterPool>();
	std::array<std::atomic<const Schema*>, MaxTypes> Types{};
	std::mutex RegisterMutex;
	std::vector<std::unique_ptr<const Schema>> OwnedTypes; // OwnedTypes[I] has number I + 1
	std::vector<std::string> NewPlayers; // waiting for the next drain
	std::atomic<std::uint64_t> NextBlock{0};
	std::atomic<std::uint64_t> Rejected{0};

	mutable std::mutex DrainMutex;
	Storage* Files;
	StorageConfig FileConfig;
	Definitions Defs;
	std::size_t KnownTypes = 0; // how many of OwnedTypes are in Defs
	Batch Open[2];
	ChunkEncoder Encoder;
	std::deque<KeptChunk> Memory[2];
	std::size_t MemoryBytes[2] = {};
	OpenFile Current[2];
	int StorageFailures = 0; // in a row
	TimeUs NextTry = 0;
	TimeUs LastDrain = 0;
	RecorderStats Totals;
	/** Losses by time and type, until an event can tell of them. That has to wait while the disk fails. */
	std::map<std::pair<TimeUs, TypeId>, std::int64_t> Losses;
};

TypeId Recorder::Implementation::Register(Schema Type)
{
	Type.Name = CleanName(Type.Name);
	if (Type.Fields.size() > MaxFields)
	{
		return 0;
	}
	std::vector<std::string_view> Used;
	for (Field& F : Type.Fields)
	{
		F.Name = CleanName(F.Name);
		if (F.Type == Kind::None || F.Type > Kind::Position)
		{
			return 0;
		}
		while (Contains(ReservedNames, F.Name) || (Type.bDecision && Contains(DecisionNames, F.Name)) || Contains(Used, F.Name))
		{
			F.Name += '_';
		}
		Used.push_back(F.Name);
	}
	const std::scoped_lock Lock(RegisterMutex);
	for (std::size_t I = 0; I < OwnedTypes.size(); ++I)
	{
		const Schema& Known = *OwnedTypes[I];
		if (SameText(Known.Name, Type.Name) && Known.Fields == Type.Fields && Known.bDecision == Type.bDecision)
		{
			return TypeId(I + 1);
		}
	}
	const std::size_t Number = OwnedTypes.size() + 1;
	if (Number >= MaxTypes)
	{
		return 0;
	}
	OwnedTypes.push_back(std::make_unique<const Schema>(std::move(Type)));
	Types[Number].store(OwnedTypes.back().get(), std::memory_order_release);
	return TypeId(Number);
}

template <class Function>
bool Recorder::Implementation::Write(Writer& Mine, bool bImportant, std::size_t Size, const RecordHead& Head, Function Fill)
{
	Size += sizeof(RecordHead);
	if (std::uint8_t* Target = Mine.Reserve(Size))
	{
		RecordWriter Out(Target);
		Fill(Out);
		Mine.Publish(Out.Finish(Head));
		return true;
	}
	if (bImportant)
	{
		Mine.Scratch.resize(Size + 8);
		RecordWriter Out(Mine.Scratch.data());
		Fill(Out);
		return Mine.AddOverflow(std::span<const std::uint8_t>(Mine.Scratch).first(Out.Finish(Head)));
	}
	return false;
}

EventId Recorder::Implementation::PutEvent(TypeId Type, TimeUs Time, EntityId Entity, std::span<const Value> Values,
	std::span<const Option> Options, int Chosen, EventId Cause, bool bDecision)
{
	const Schema* Shape = TypeOf(Type);
	Writer* Mine = nullptr;
	if (Shape && Values.size() == Shape->Fields.size() && Shape->bDecision == bDecision && Entity <= MaxEntityId
		&& Options.size() <= MaxOptions && Chosen >= -1 && Chosen < int(Options.size()))
	{
		Mine = FindWriter(Serial, Pool);
	}
	if (!Mine)
	{
		Rejected.fetch_add(1, std::memory_order_relaxed);
		return 0;
	}
	if (Mine->NextId == Mine->IdEnd)
	{
		Mine->NextId = NewIds();
		Mine->IdEnd = Mine->NextId + IdBlock;
	}
	RecordHead Head{};
	Head.What = RecordHead::Event;
	Head.Type = Type;
	Head.Time = std::clamp<TimeUs>(Time, 0, MaxTime);
	Head.Id = Mine->NextId++;
	Head.Cause = Cause <= MaxEntityId ? Cause : 0;
	Head.Entity = Entity;
	Head.Chosen = std::int16_t(Chosen);
	Head.Options = std::uint16_t(Options.size());
	Writer::AddOne(Mine->Offered);
	const bool bImportant = Shape->Keep == Lane::Main;
	if (Shape->MaxPerSecond > 0 && !bImportant && !Mine->Keep(Type, Head.Time, Shape->MaxPerSecond, Head.Shift))
	{
		Writer::AddOne(Mine->Sampled);
		return Head.Id;
	}

	std::size_t Size = 0;
	for (const Value& V : Values)
	{
		Size += RecordWriter::Room(V);
	}
	for (const Option& O : Options)
	{
		Size += RecordWriter::Room(O.Name) + 9 + (O.Weights.size() == Values.size() ? O.Weights.size() * 8 : 0);
	}
	const bool bWritten = Write(*Mine, bImportant, Size, Head, [&](RecordWriter& Out)
	{
		for (std::size_t I = 0; I < Values.size(); ++I)
		{
			const Kind Wanted = Shape->Fields[I].Type;
			Out.OneValue(Fit(Values[I], Wanted));
		}
		for (const Option& O : Options)
		{
			const bool bWeights = O.Weights.size() == Values.size();
			Out.Text(O.Name);
			Out.Plain(O.Score);
			Out.Plain(std::uint8_t(bWeights));
			for (std::size_t W = 0; bWeights && W < Values.size(); ++W)
			{
				Out.Plain(O.Weights[W]);
			}
		}
	});
	if (!bWritten)
	{
		Mine->NoteLost(Type, 1u << Head.Shift);
	}
	return Head.Id;
}

void Recorder::Implementation::PutEntity(RecordHead::Purpose What, EntityId Entity, std::string_view TypeName, std::string_view Name)
{
	Writer* Mine = Entity > 0 && Entity <= MaxEntityId ? FindWriter(Serial, Pool) : nullptr;
	if (!Mine)
	{
		Rejected.fetch_add(1, std::memory_order_relaxed);
		return;
	}
	RecordHead Head{};
	Head.What = What;
	Head.Entity = Entity;
	Write(*Mine, true, RecordWriter::Room(TypeName) + RecordWriter::Room(Name), Head, [&](RecordWriter& Out)
	{
		Out.Text(TypeName);
		Out.Text(Name);
	});
}

bool Recorder::Implementation::Collect(TimeUs Now, bool bWait)
{
	struct Source
	{
		Writer* From;
		std::uint64_t End;
		Bytes Overflow;
	};
	std::vector<Source> Sources;
	std::vector<std::string> Players;
	{
		std::unique_lock PoolLock(Pool->Mutex, std::defer_lock), RegisterLock(RegisterMutex, std::defer_lock);
		if (bWait)
		{
			std::lock(PoolLock, RegisterLock);
		}
		else if (std::try_lock(PoolLock, RegisterLock) != -1)
		{
			return false;
		}
		for (const std::unique_ptr<Writer>& W : Pool->All)
		{
			Source& S = Sources.emplace_back(Source{W.get(), W->Published(), {}});
			W->TakeOverflow(S.Overflow, bWait);
		}
		// After looking at the buffers: every type used in what we are about to read is registered by now.
		for (; KnownTypes < OwnedTypes.size(); ++KnownTypes)
		{
			Defs.AddType(TypeId(KnownTypes + 1), *OwnedTypes[KnownTypes]);
		}
		Players = std::exchange(NewPlayers, {});
	}
	Defs.HidePlayers(Players); // can take a while, and threads of the game may want these locks
	LastDrain = std::max(LastDrain, Now);
	for (Source& S : Sources)
	{
		const auto Use = [&](const RecordHead& Head, const std::uint8_t* Body) { Take(Head, Body, Now); };
		S.From->Consume(S.End, Use);
		ForEachRecord(S.Overflow.data(), S.Overflow.size(), Use);
		S.From->TakeLost([&](TypeId Type, std::uint32_t Count)
		{
			Totals.Lost += Type > SameType ? Count : 0;
			Lose({Now, Type, Count});
		});
	}
	if (StorageFailures == 0)
	{
		for (const auto& [What, Count] : std::exchange(Losses, {})) // writing about it can add to it
		{
			const auto [Time, Type] = What;
			const Value Values[] = {Value::OfText(TypeOf(Type)->Name), Value::OfInt(Count)};
			AddOwn(LostType, Time, Values, Now);
			Open[std::size_t(Lane::Main)].Losses.push_back({Time, Type, Count});
		}
	}
	return true;
}

void Recorder::Implementation::Lose(const Loss& What)
{
	if (What.Type > SameType)
	{
		// While the disk fails they pile up, so then one for each rest is enough.
		const TimeUs Time = StorageFailures ? What.Time / StorageRest * StorageRest : What.Time;
		Losses[{Time, What.Type}] += What.Count;
	}
}

std::int64_t Recorder::Implementation::TextNumber(Batch& Into, std::string_view Text)
{
	std::int64_t Number = Defs.Intern(Text);
	if (Number < 0)
	{
		Into.Literals.push_back(Defs.Clean(Text));
		Into.Size += Into.Literals.back().size();
		Number = -std::int64_t(Into.Literals.size());
	}
	return Number;
}

void Recorder::Implementation::Take(const RecordHead& Head, const std::uint8_t* Body, TimeUs Now)
{
	RecordReader In{Body};
	if (Head.What == RecordHead::Define)
	{
		const std::string_view TypeName = In.Text();
		Defs.AddEntity(Head.Entity, TypeName, In.Text());
		return;
	}
	if (Head.What == RecordHead::End)
	{
		Defs.EndEntity(Head.Entity);
		return;
	}
	const Schema* Shape = TypeOf(Head.Type);
	Batch& Into = Open[std::size_t(Shape->Keep)];
	if (Into.Events.empty())
	{
		Into.OpenedAt = Now;
	}
	Into.Events.push_back({Head, Shape, std::uint32_t(Into.Values.size()), std::uint32_t(Into.Options.size())});
	Into.Size += 24 + Shape->Fields.size() * 10;
	for (std::size_t F = 0; F < Shape->Fields.size(); ++F)
	{
		Value V = In.OneValue();
		if (V.Type == Kind::Text)
		{
			V.Int = TextNumber(Into, V.Text);
		}
		else if (V.Type == Kind::Float && V.Float != V.Float)
		{
			V = Value();
		}
		Into.Values.push_back(V);
	}
	for (int O = 0; O < Head.Options; ++O)
	{
		PendingOption& Choice = Into.Options.emplace_back();
		Choice.Name = TextNumber(Into, In.Text());
		Choice.Score = In.Plain<double>();
		Choice.FirstWeight = std::uint32_t(Into.Weights.size());
		Choice.Weights = In.Plain<std::uint8_t>() ? std::uint32_t(Shape->Fields.size()) : 0;
		for (std::uint32_t W = 0; W < Choice.Weights; ++W)
		{
			Into.Weights.push_back(In.Plain<double>());
		}
		Into.Size += 12 + Choice.Weights * 9;
	}
	++Totals.Recorded;
	if (Into.Events.size() >= Config.ChunkEvents || Into.Size >= MaxChunkBytes)
	{
		Seal(Shape->Keep);
	}
}

void Recorder::Implementation::AddOwn(TypeId Type, TimeUs Time, std::span<const Value> Values, TimeUs Now)
{
	std::uint8_t Record[256];
	RecordWriter Out(Record);
	for (const Value& V : Values)
	{
		Out.OneValue(V);
	}
	RecordHead Head{};
	Head.What = RecordHead::Event;
	Head.Type = Type;
	Head.Time = std::clamp<TimeUs>(Time, 0, MaxTime);
	Head.Id = NewIds();
	Take(Head, Record + sizeof(RecordHead), Now);
}

void Recorder::Implementation::Seal(Lane Which)
{
	Batch& Source = Open[std::size_t(Which)];
	if (Source.Events.empty())
	{
		return;
	}
	Bytes Payload, Data;
	const ChunkHeader Header = Encoder.Encode(Source, Payload);
	const std::vector<Loss> Told = std::exchange(Source.Losses, {});
	Source.Clear();
	WriteChunk(Data, Header, Payload);
	ChunkHeader Complete; // with sizes and checksum
	ReadHeader(Data, Complete);
	if (!Save(Which, Complete, Data))
	{
		for (const Loss& Untold : Told)
		{
			Lose(Untold);
		}
	}
	Keep(Which, Complete, std::move(Data));
}

void Recorder::Implementation::SealOld(TimeUs Now)
{
	for (const Lane Which : {Lane::Detail, Lane::Main})
	{
		if (Now - Open[std::size_t(Which)].OpenedAt >= Config.ChunkAge)
		{
			Seal(Which);
		}
	}
}

void Recorder::Implementation::Keep(Lane Which, const ChunkHeader& Header, Bytes Data)
{
	std::deque<KeptChunk>& Chunks = Memory[std::size_t(Which)];
	std::size_t& Size = MemoryBytes[std::size_t(Which)];
	Size += Data.size();
	Chunks.push_back({Header, std::move(Data)});
	for (const std::size_t Budget = Which == Lane::Main ? Config.MainMemory : Config.DetailMemory; Size > Budget;)
	{
		Size -= Chunks.front().Data.size();
		Chunks.pop_front();
	}
}

Notes Recorder::Implementation::Info(std::string_view LaneName, std::uint32_t Segment) const
{
	return {{"recording", std::to_string(Config.Recording)}, {"role", CleanName(Config.Role)}, {"app", Scrub(ValidText(Config.App))},
		{"started_utc_ms", std::to_string(Config.StartedUtcMs)}, {"lane", std::string(LaneName)},
		{"segment", std::to_string(Segment)}};
}

/** False when the disk does not take it. After several failures it is only tried now and then. */
bool Recorder::Implementation::Save(Lane Which, const ChunkHeader& Header, const Bytes& Data)
{
	if (!Files)
	{
		return true;
	}
	if (!Totals.bStorageStopped || LastDrain >= NextTry)
	{
		OpenFile& File = Current[std::size_t(Which)];
		if (File.bOpen && File.Size + Data.size() > FileConfig.MaxFileBytes)
		{
			FinishFile(Which);
		}
		// A failed write may have left half a chunk behind. Readers skip it, but only a new file is sure to be whole.
		if (AppendChunk(Which, Header, Data) || AppendChunk(Which, Header, Data))
		{
			StorageFailures = 0;
			Totals.bStorageStopped = false;
			return true;
		}
		Totals.bStorageStopped |= ++StorageFailures >= MaxStorageFailures;
		NextTry = LastDrain + StorageRest;
	}
	Directory Contents;
	ReadDirectory(std::span(Data).subspan(HeaderBytes, Header.DirectoryBytes), Contents);
	for (const TypeEntry& Type : Contents.Types)
	{
		Totals.Lost += Type.Id > SameType ? Type.Weighted : 0;
		Lose({Header.Last, Type.Id, std::int64_t(Type.Weighted)});
	}
	return false;
}

bool Recorder::Implementation::AppendChunk(Lane Which, const ChunkHeader& Header, const Bytes& Data)
{
	OpenFile& File = Current[std::size_t(Which)];
	Bytes Target;
	if (!File.bOpen)
	{
		const std::uint32_t Segment = File.Segment + 1;
		File = {};
		File.Segment = Segment;
		File.Name = FileName(FileConfig.Stem, Which, Segment);
		File.bOpen = true;
		Rotate();
		Target.assign(FileMagic.begin(), FileMagic.end());
		WriteInfo(Target, Info(Which == Lane::Main ? "main" : "detail", Segment));
	}
	if (File.EventChunks % ChunksBetweenRepeats == 0)
	{
		File.Known = {};
	}
	const std::size_t DefinitionsAt = Target.size();
	Defs.WriteSince(File.Known, Target);
	if (Target.size() > DefinitionsAt)
	{
		IndexEntry& Entry = File.Index.emplace_back();
		Entry.Offset = File.Size + DefinitionsAt;
		ReadHeader(std::span(Target).subspan(DefinitionsAt), Entry.Header);
	}
	const std::uint8_t* Contents = Data.data() + HeaderBytes;
	File.Index.push_back({File.Size + Target.size(), Header, Bytes(Contents, Contents + Header.DirectoryBytes)});
	Target.insert(Target.end(), Data.begin(), Data.end());
	if (!Files->Append(File.Name, Target))
	{
		Files->Close(File.Name);
		if (File.Size == 0)
		{
			Files->Remove(File.Name); // there is nothing of value in it
		}
		File.bOpen = false;
		return false;
	}
	++File.EventChunks;
	File.Size += Target.size();
	Totals.Written += Target.size();
	return true;
}

void Recorder::Implementation::FinishFile(Lane Which)
{
	OpenFile& File = Current[std::size_t(Which)];
	if (Files && File.bOpen)
	{
		// Everything once more, so that damage to an earlier definition costs nothing.
		Bytes Target;
		File.Known = {};
		File.Index.emplace_back().Offset = File.Size;
		Defs.WriteSince(File.Known, Target);
		ReadHeader(Target, File.Index.back().Header);
		WriteIndex(Target, File.Index, File.Size + Target.size());
		if (Files->Append(File.Name, Target))
		{
			Totals.Written += Target.size();
		}
		Files->Close(File.Name);
	}
	File.bOpen = false;
	File.Index.clear();
}

void Recorder::Implementation::Rotate()
{
	std::vector<std::string> InUse;
	for (const OpenFile& File : Current)
	{
		if (File.bOpen)
		{
			InUse.push_back(File.Name);
		}
	}
	// Leave room for the two files that are about to grow.
	const std::uint64_t Growing = std::min(2 * FileConfig.MaxFileBytes, FileConfig.MaxTotalBytes / 2);
	for (const std::string& Name : PlanRotation(Files->List(), FileConfig.MaxTotalBytes - Growing, InUse))
	{
		Files->Remove(Name);
	}
}

Recorder::Recorder(RecorderConfig Config, Storage* Files, StorageConfig FileConfig)
	: Impl(std::make_unique<Implementation>(std::move(Config), Files, std::move(FileConfig)))
{
	Impl->Register({"bb_lost", {{"what", Kind::Text}, {"count", Kind::Int}}, Lane::Main});
	Impl->Register({"bb_sync", {{"session", Kind::Text}, {"server_us", Kind::Int}, {"round_trip_ms", Kind::Float}}, Lane::Main});
	Impl->Register({"bb_same", {{"session", Kind::Text}, {"number", Kind::Int}}, Lane::Main});
}

Recorder::~Recorder()
{
	Close(Impl->LastDrain);
}

TypeId Recorder::Register(const Schema& Type)
{
	Schema Mine = Type;
	if (LowerCase(Mine.Name).starts_with("bb_"))
	{
		Mine.Name.insert(0, "_"); // these names belong to the recorder
	}
	return Impl->Register(std::move(Mine));
}

EventId Recorder::Record(TypeId Type, TimeUs Time, EntityId Entity, std::span<const Value> Values, EventId Cause)
{
	return Impl->PutEvent(Type, Time, Entity, Values, {}, -1, Cause, false);
}

EventId Recorder::Decide(TypeId Type, TimeUs Time, EntityId Entity, std::span<const Value> Inputs,
	std::span<const Option> Options, int Chosen, EventId Cause)
{
	if (Options.size() <= MaxOptions || Chosen < -1 || Chosen >= int(Options.size()))
	{
		return Impl->PutEvent(Type, Time, Entity, Inputs, Options, Chosen, Cause, true);
	}
	const auto Rank = [&](std::size_t I)
	{
		const double Score = Options[I].Score;
		return int(I) == Chosen ? std::numeric_limits<double>::infinity() : Score == Score ? Score : -std::numeric_limits<double>::infinity();
	};
	std::array<std::size_t, MaxOptions + 1> Best;
	std::size_t Count = 0;
	for (std::size_t I = 0; I < Options.size(); ++I)
	{
		std::size_t At = Count;
		for (; At > 0 && Rank(I) > Rank(Best[At - 1]); --At)
		{
			Best[At] = Best[At - 1];
		}
		Best[At] = I;
		Count = std::min(Count + 1, MaxOptions);
	}
	std::sort(Best.begin(), Best.end() - 1); // in the caller's order
	std::array<Option, MaxOptions> Kept;
	int NewChosen = -1;
	for (std::size_t I = 0; I < MaxOptions; ++I)
	{
		Kept[I] = Options[Best[I]];
		NewChosen = int(Best[I]) == Chosen ? int(I) : NewChosen;
	}
	return Impl->PutEvent(Type, Time, Entity, Inputs, Kept, NewChosen, Cause, true);
}

void Recorder::DefineEntity(EntityId Entity, std::string_view TypeName, std::string_view Name)
{
	Impl->PutEntity(RecordHead::Define, Entity, TypeName, Name);
}

void Recorder::EndEntity(EntityId Entity)
{
	Impl->PutEntity(RecordHead::End, Entity, {}, {});
}

void Recorder::HidePlayers(std::span<const std::string> Names)
{
	const std::scoped_lock Lock(Impl->RegisterMutex);
	Impl->NewPlayers.insert(Impl->NewPlayers.end(), Names.begin(), Names.end());
}

namespace
{
/** Only equality matters, and the usual long identifiers would be taken for account numbers and removed. */
std::string SessionName(std::string_view Session)
{
	std::uint64_t Hash = 0xcbf29ce484222325;
	for (const char C : Session)
	{
		Hash = (Hash ^ std::uint8_t(C)) * 0x100000001b3;
	}
	std::string Name = "s";
	for (; Hash > 0; Hash >>= 4)
	{
		Name += "0123456789abcdef"[Hash & 15];
	}
	return Name;
}
}

void Recorder::Sync(TimeUs Time, std::string_view Session, TimeUs ServerTime, double RoundTripMs)
{
	const std::string Name = SessionName(Session);
	const Value Values[] = {Value::OfText(Name), Value::OfInt(ServerTime), Value::OfFloat(RoundTripMs)};
	Impl->PutEvent(SyncType, Time, 0, Values, {}, -1, 0, false);
}

void Recorder::SameAs(TimeUs Time, EntityId Mine, std::string_view Session, EntityId Theirs)
{
	const std::string Name = SessionName(Session);
	const Value Values[] = {Value::OfText(Name), Value::OfInt(std::int64_t(Theirs))};
	Impl->PutEvent(SameType, Time, Mine, Values, {}, -1, 0, false);
}

void Recorder::Drain(TimeUs Now)
{
	const std::scoped_lock Lock(Impl->DrainMutex);
	Impl->Collect(Now, true);
	Impl->SealOld(Now);
}

void Recorder::PrepareThread()
{
	FindWriter(Impl->Serial, Impl->Pool);
}

bool Recorder::TryFlush(TimeUs Now)
{
	const std::unique_lock Lock(Impl->DrainMutex, std::try_to_lock);
	if (!Lock || !Impl->Collect(Now, false))
	{
		return false;
	}
	Impl->NextTry = 0;
	Impl->Seal(Lane::Main);
	Impl->Seal(Lane::Detail);
	return true;
}

void Recorder::Close(TimeUs Now)
{
	const std::scoped_lock Lock(Impl->DrainMutex);
	Impl->StorageFailures = 0; // one last try
	Impl->NextTry = 0;
	Impl->Collect(Now, true);
	for (const Lane Which : {Lane::Detail, Lane::Main})
	{
		Impl->Seal(Which);
		Impl->FinishFile(Which);
	}
	Impl->Files = nullptr;
}

Bytes Recorder::Snapshot(TimeUs Now)
{
	const std::scoped_lock Lock(Impl->DrainMutex);
	Impl->Collect(Now, true);
	Bytes Result(FileMagic.begin(), FileMagic.end());
	WriteInfo(Result, Impl->Info("memory", 1));
	for (const Lane Which : {Lane::Detail, Lane::Main})
	{
		Impl->Seal(Which);
	}
	std::vector<IndexEntry> Index(1);
	Index[0].Offset = Result.size();
	Definitions::Mark Nothing;
	Impl->Defs.WriteSince(Nothing, Result);
	ReadHeader(std::span(Result).subspan(std::size_t(Index[0].Offset)), Index[0].Header);
	for (const std::deque<KeptChunk>& Chunks : Impl->Memory)
	{
		for (const KeptChunk& Chunk : Chunks)
		{
			const std::uint8_t* Contents = Chunk.Data.data() + HeaderBytes;
			Index.push_back({Result.size(), Chunk.Header, Bytes(Contents, Contents + Chunk.Header.DirectoryBytes)});
			Result.insert(Result.end(), Chunk.Data.begin(), Chunk.Data.end());
		}
	}
	WriteIndex(Result, Index, Result.size());
	return Result;
}

RecorderStats Recorder::Stats() const
{
	const std::scoped_lock Lock(Impl->DrainMutex, Impl->Pool->Mutex);
	RecorderStats Result = Impl->Totals;
	Result.Rejected = Impl->Rejected.load(std::memory_order_relaxed);
	Result.Threads = std::uint32_t(Impl->Pool->All.size());
	for (const std::unique_ptr<Writer>& W : Impl->Pool->All)
	{
		Result.Offered += W->Offered.load(std::memory_order_relaxed);
		Result.Sampled += W->Sampled.load(std::memory_order_relaxed);
	}
	return Result;
}
}
