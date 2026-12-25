#pragma once

#include "Core/BlackBoxBytes.h"

#include <atomic>
#include <cstddef>
#include <cstring>
#include <memory>
#include <mutex>

/** The part of the recorder that runs on the threads of the game. */
namespace reuse::blackbox
{
inline constexpr std::size_t MaxTypes = 512;
inline constexpr std::size_t MaxWriters = 256;
inline constexpr std::size_t MaxOverflow = 1 << 20;

/** What starts each record in a thread's buffer. */
struct RecordHead
{
	enum Purpose : std::uint8_t { WrapAround, Event, Define, End };

	std::uint32_t Size;
	Purpose What;
	std::uint8_t Shift;
	TypeId Type;
	TimeUs Time;
	EventId Id;
	EventId Cause;
	EntityId Entity;
	std::int16_t Chosen;
	std::uint16_t Options;
};

/** Copies plain values into memory that needs no alignment. */
class RecordWriter
{
public:
	explicit RecordWriter(std::uint8_t* Target) : Start(Target), At(Target + sizeof(RecordHead)) {}

	template <class T>
	void Plain(const T& V)
	{
		std::memcpy(At, &V, sizeof(V));
		At += sizeof(V);
	}
	void Text(std::string_view V)
	{
		V = ShortText(V, MaxText);
		Plain(std::uint16_t(V.size()));
		if (!V.empty())
		{
			std::memcpy(At, V.data(), V.size());
			At += V.size();
		}
	}
	void OneValue(const Value& V)
	{
		Plain(V.Type);
		switch (V.Type)
		{
		case Kind::None: break;
		case Kind::Text: Text(V.Text); break;
		case Kind::Position: Plain(V.Tenths); break;
		case Kind::Float: Plain(V.Float); break;
		default: Plain(V.Int); break;
		}
	}
	std::uint32_t Finish(RecordHead Head)
	{
		Head.Size = std::uint32_t((At - Start + 7) & ~std::ptrdiff_t(7));
		std::memcpy(Start, &Head, sizeof(Head));
		return Head.Size;
	}
	static std::size_t Room(std::string_view V) { return 2 + (V.size() < MaxText ? V.size() : MaxText); }
	static std::size_t Room(const Value& V) { return 1 + (V.Type == Kind::Text ? Room(V.Text) : 12); }

private:
	std::uint8_t* Start;
	std::uint8_t* At;
};

/**
 * One thread's way into the recorder: a ring buffer with a single producer, the thread, and a single
 * consumer, whoever drains. The producer publishes a record by moving Head with release order, which is
 * what makes the bytes before it visible to the consumer; Tail works the same way in the other direction.
 */
class Writer
{
public:
	Writer(std::size_t Capacity, std::uint64_t Seed);

	// For the thread that owns this writer.
	/** Room for Size bytes in one piece, or null when the buffer is full. */
	std::uint8_t* Reserve(std::size_t Size);
	/** Makes the first Size bytes of the reserved piece, a multiple of 8, visible to the consumer. */
	void Publish(std::uint32_t Size) { Head.store(ReservedAt + Size, std::memory_order_release); }
	/** Whether to keep this event, and as how many (two to the power of Shift) it counts. */
	bool Keep(TypeId Type, TimeUs Time, std::uint32_t MaxPerSecond, std::uint8_t& Shift);
	/** For important events when the buffer is full. False when this is full as well. */
	bool AddOverflow(std::span<const std::uint8_t> Record);
	void NoteLost(TypeId Type, std::uint32_t Count);

	EventId NextId = 0;
	EventId IdEnd = 0;
	Bytes Scratch;
	/** Written by the owner only, so it needs no atomic addition. */
	std::atomic<std::uint64_t> Offered{0};
	std::atomic<std::uint64_t> Sampled{0};
	static void AddOne(std::atomic<std::uint64_t>& Count)
	{
		Count.store(Count.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
	}

	// For the thread that drains.
	std::uint64_t Published() const { return Head.load(std::memory_order_acquire); }
	/** Calls Use(RecordHead, body) for every record before End, then frees their space. */
	template <class Function>
	void Consume(std::uint64_t End, Function Use);
	bool TakeOverflow(Bytes& Into, bool bWait);
	/** Calls Use(type, count) for every type that lost events since the last call. */
	template <class Function>
	void TakeLost(Function Use);

private:
	struct Rate
	{
		TimeUs WindowStart = 0;
		std::uint32_t Kept = 0;
		std::uint8_t Shift = 0;
	};

	const std::size_t Mask;
	const std::unique_ptr<std::uint8_t[]> Ring;
	std::uint64_t ReservedAt = 0;
	std::uint64_t KnownTail = 0;
	std::uint64_t Random;
	std::vector<Rate> Rates;

	// Apart from each other, so that the two threads do not fight over one cache line.
	[[maybe_unused]] char Apart1[64] = {};
	std::atomic<std::uint64_t> Head{0};
	[[maybe_unused]] char Apart2[64] = {};
	std::atomic<std::uint64_t> Tail{0};
	[[maybe_unused]] char Apart3[64] = {};

	std::atomic<bool> bAnyLost{false};
	std::array<std::atomic<std::uint32_t>, MaxTypes> LostByType{};
	std::mutex OverflowMutex;
	Bytes Overflow;
};

/** The writers of one recorder. Threads hand theirs back when they end. */
struct WriterPool
{
	std::size_t Capacity = 0;
	std::uint64_t Seed = 0;
	std::mutex Mutex;
	std::vector<std::unique_ptr<Writer>> All;
	std::vector<Writer*> Free;
};

/** The calling thread's writer for the recorder with this serial number, or null when there are too many threads. */
Writer* FindWriter(std::uint64_t Serial, const std::shared_ptr<WriterPool>& Pool);

template <class Function>
void ForEachRecord(const std::uint8_t* Data, std::size_t Size, Function Use)
{
	for (std::size_t At = 0; At < Size;)
	{
		RecordHead Record;
		std::memcpy(&Record, Data + At, sizeof(Record));
		Use(Record, Data + At + sizeof(Record));
		At += Record.Size;
	}
}

template <class Function>
void Writer::Consume(std::uint64_t End, Function Use)
{
	std::uint64_t At = Tail.load(std::memory_order_relaxed);
	while (At < End)
	{
		const std::uint8_t* Data = Ring.get() + (At & Mask);
		// A wrap marker can be shorter than a full head: only its first eight bytes are there.
		std::uint32_t Size;
		std::memcpy(&Size, Data, sizeof(Size));
		if (Data[offsetof(RecordHead, What)] != RecordHead::WrapAround)
		{
			RecordHead Record;
			std::memcpy(&Record, Data, sizeof(Record));
			Use(Record, Data + sizeof(Record));
		}
		At += Size;
	}
	Tail.store(At, std::memory_order_release);
}

template <class Function>
void Writer::TakeLost(Function Use)
{
	if (!bAnyLost.exchange(false, std::memory_order_acquire))
	{
		return;
	}
	for (std::size_t Type = 0; Type < MaxTypes; ++Type)
	{
		if (const std::uint32_t Count = LostByType[Type].exchange(0, std::memory_order_relaxed))
		{
			Use(TypeId(Type), Count);
		}
	}
}
}
