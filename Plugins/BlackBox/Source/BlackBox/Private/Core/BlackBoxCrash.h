#pragma once

#include "Core/BlackBoxTypes.h"

#include <atomic>
#include <chrono>
#include <thread>

namespace reuse::blackbox
{
/**
 * How a crash handler asks another thread to save what was recorded. The handler itself can do next to nothing:
 * the thread that crashed may hold the lock of the heap or one of the recorder's, or have damaged what they guard.
 */
class CrashNote
{
public:
	/**
	 * For the handler: neither allocates nor locks. Returns whether the other thread is done, after at most this
	 * long. When nobody watches, returns at once.
	 */
	bool Tell(int MaxMilliseconds)
	{
		if (!bWatched.load(std::memory_order_acquire))
		{
			return false;
		}
		bCrashed.store(true, std::memory_order_release);
		for (int Waited = 0; !bSaved.load(std::memory_order_acquire) && Waited < MaxMilliseconds; Waited += 5)
		{
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
		return bSaved.load(std::memory_order_acquire);
	}
	/** Whether the handler was called. The process ends soon, and until then nothing is worth a risk. */
	bool Crashed() const { return bCrashed.load(std::memory_order_acquire); }

	/** For the other thread: that it looks at Crashed regularly, and that it has saved everything. */
	void Watch(bool bWatches) { bWatched.store(bWatches, std::memory_order_release); }
	void Saved() { bSaved.store(true, std::memory_order_release); }

private:
	std::atomic<bool> bWatched{false};
	std::atomic<bool> bCrashed{false};
	std::atomic<bool> bSaved{false};
	static_assert(std::atomic<bool>::is_always_lock_free);
};
}
