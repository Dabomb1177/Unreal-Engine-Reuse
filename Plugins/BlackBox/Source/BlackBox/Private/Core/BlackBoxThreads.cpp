#include "Core/BlackBoxThreads.h"

#include <algorithm>
#include <bit>

namespace reuse::blackbox
{
Writer::Writer(std::size_t Capacity, std::uint64_t Seed)
	: Mask(std::bit_ceil(std::clamp<std::size_t>(Capacity, 1 << 12, 1 << 28)) - 1)
	, Ring(std::make_unique<std::uint8_t[]>(Mask + 1))
	, Random(Seed | 1)
{
}

std::uint8_t* Writer::Reserve(std::size_t Size)
{
	Size = (Size + 7) & ~std::size_t(7);
	const std::uint64_t At = Head.load(std::memory_order_relaxed);
	const std::size_t Capacity = Mask + 1, Start = At & Mask;
	const std::size_t Skipped = Size > Capacity - Start ? Capacity - Start : 0;
	if (At + Skipped + Size - KnownTail > Capacity)
	{
		KnownTail = Tail.load(std::memory_order_acquire);
		if (At + Skipped + Size - KnownTail > Capacity)
		{
			return nullptr;
		}
	}
	if (Skipped)
	{
		const std::uint32_t MarkerSize = std::uint32_t(Skipped);
		std::memcpy(Ring.get() + Start, &MarkerSize, sizeof(MarkerSize));
		Ring[Start + offsetof(RecordHead, What)] = RecordHead::WrapAround;
	}
	ReservedAt = At + Skipped;
	return Ring.get() + (ReservedAt & Mask);
}

bool Writer::Keep(TypeId Type, TimeUs Time, std::uint32_t MaxPerSecond, std::uint8_t& Shift)
{
	constexpr TimeUs Window = 1'000'000;
	constexpr std::uint8_t MaxShift = 20;
	if (Rates.size() <= Type)
	{
		Rates.resize(std::size_t(Type) + 1);
	}
	Rate& R = Rates[Type];
	if (const TimeUs Passed = Time - R.WindowStart; Passed >= Window || Passed < 0)
	{
		// Every quiet window doubles the share that is kept, until everything is kept again.
		const TimeUs Quiet = R.Kept <= MaxPerSecond / 2 ? 1 : 0;
		const TimeUs Empty = Passed / Window - 1;
		R.Shift = std::uint8_t(std::max<TimeUs>(0, R.Shift - Quiet - std::max<TimeUs>(0, Empty)));
		R.WindowStart = Time;
		R.Kept = 0;
	}
	// The share depends only on what happened before this event, and the draw on nothing the game does.
	// That is what makes weighted counts and sums right on average, whatever pattern the events have.
	Shift = R.Shift;
	if (Shift > 0)
	{
		Random ^= Random >> 12;
		Random ^= Random << 25;
		Random ^= Random >> 27;
		if ((Random * 0x2545F4914F6CDD1Dull) >> (64 - Shift))
		{
			return false;
		}
	}
	if (++R.Kept >= MaxPerSecond && R.Shift < MaxShift)
	{
		++R.Shift;
		R.Kept = MaxPerSecond / 2;
	}
	return true;
}

bool Writer::AddOverflow(std::span<const std::uint8_t> Record)
{
	const std::scoped_lock Lock(OverflowMutex);
	if (Overflow.size() + Record.size() > MaxOverflow)
	{
		return false;
	}
	Overflow.insert(Overflow.end(), Record.begin(), Record.end());
	return true;
}

bool Writer::TakeOverflow(Bytes& Into, bool bWait)
{
	std::unique_lock Lock(OverflowMutex, std::defer_lock);
	if (bWait)
	{
		Lock.lock();
	}
	else if (!Lock.try_lock())
	{
		return false;
	}
	Into.swap(Overflow);
	Overflow.clear();
	return true;
}

void Writer::NoteLost(TypeId Type, std::uint32_t Count)
{
	LostByType[Type].fetch_add(Count, std::memory_order_relaxed);
	bAnyLost.store(true, std::memory_order_release);
}

namespace
{
struct ThreadSlot
{
	std::uint64_t Serial;
	std::weak_ptr<WriterPool> Pool;
	Writer* Mine;
};

/** Outlives MySlots: what other parts of the program do when a thread ends may still record something. */
thread_local bool bThreadEnds = false;

/** A thread's writers, usually one. A thread that ends returns them, with its last writes made visible by the lock. */
struct ThreadSlots
{
	std::vector<ThreadSlot> All;

	~ThreadSlots()
	{
		bThreadEnds = true;
		for (const ThreadSlot& Slot : All)
		{
			if (const std::shared_ptr<WriterPool> Pool = Slot.Pool.lock())
			{
				const std::scoped_lock Lock(Pool->Mutex);
				Pool->Free.push_back(Slot.Mine);
			}
		}
	}
};
thread_local ThreadSlots MySlots;
}

Writer* FindWriter(std::uint64_t Serial, const std::shared_ptr<WriterPool>& Pool)
{
	if (bThreadEnds)
	{
		return nullptr;
	}
	std::vector<ThreadSlot>& Slots = MySlots.All;
	for (const ThreadSlot& Slot : Slots)
	{
		if (Slot.Serial == Serial)
		{
			return Slot.Mine;
		}
	}
	std::erase_if(Slots, [](const ThreadSlot& Slot) { return Slot.Pool.expired(); });
	Writer* Mine = nullptr;
	{
		const std::scoped_lock Lock(Pool->Mutex);
		if (!Pool->Free.empty())
		{
			Mine = Pool->Free.back();
			Pool->Free.pop_back();
		}
		else if (Pool->All.size() < MaxWriters)
		{
			const std::uint64_t Seed = (Pool->Seed * 1000003 + Pool->All.size() + 1) * 0x9E3779B97F4A7C15ull;
			Mine = Pool->All.emplace_back(std::make_unique<Writer>(Pool->Capacity, Seed)).get();
		}
	}
	if (Mine)
	{
		Slots.push_back({Serial, Pool, Mine});
	}
	return Mine;
}
}
