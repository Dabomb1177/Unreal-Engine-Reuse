#pragma once

#include "Core/BlackBoxFiles.h"
#include "Core/BlackBoxTypes.h"

namespace reuse::blackbox
{
struct RecorderConfig
{
	std::uint64_t Recording = 1;       // tells recordings apart; choose it at random
	EventId FirstEvent = 0;            // ids start above this. Leave room between recordings that one process makes, or
	                                   // a cause that was remembered from an earlier one points at an unrelated event
	std::string Role = "standalone";   // server, client, standalone
	std::int64_t StartedUtcMs = 0;     // wall clock when time 0 was
	std::string App;                   // which game and version
	std::size_t ThreadBufferBytes = 256 * 1024; // for each thread that records
	std::size_t DetailMemory = 4 << 20;  // recent detail kept in memory
	std::size_t MainMemory = 2 << 20;    // recent important events kept in memory
	std::size_t MaxStringBytes = 2 << 20;
	std::size_t MaxEntities = 16384;     // names kept for later files
	std::uint32_t ChunkEvents = 8192;
	TimeUs ChunkAge = 1'000'000;         // a crash loses at most this much, plus the time between drains
};

struct RecorderStats
{
	std::uint64_t Offered = 0;   // events the game reported
	std::uint64_t Recorded = 0;  // reached a chunk
	std::uint64_t Sampled = 0;   // left out on purpose; the kept ones weigh more
	std::uint64_t Lost = 0;      // a buffer was full or storage failed; written to the recording as bb_lost
	std::uint64_t Rejected = 0;  // unknown type or wrong number of values
	std::uint64_t Written = 0;   // bytes handed to storage
	std::uint32_t Threads = 0;
	bool bStorageStopped = false; // storage kept failing and is only tried now and then; memory still records
};

/**
 * Records events from any number of threads. Recording copies the event into a buffer that belongs to the
 * calling thread, without locks. Drain, called regularly from any one thread, turns the buffers into
 * compressed, checksummed chunks, keeps the latest ones in memory and hands them to storage.
 */
class Recorder
{
public:
	explicit Recorder(RecorderConfig Config, Storage* Files = nullptr, StorageConfig FileConfig = {});
	/** No other thread may still be recording. */
	~Recorder();
	Recorder(const Recorder&) = delete;
	Recorder& operator=(const Recorder&) = delete;

	/**
	 * Announces an event type and returns its number; the same name and fields give the same number. One name
	 * may have several sets of fields. Returns 0 when there are too many types or fields.
	 */
	TypeId Register(const Schema& Type);

	/**
	 * Records an event with one value for each field of its type. Numbers are converted to the field's kind;
	 * anything else that does not fit is recorded as empty. The result identifies the event as a later Cause,
	 * also when sampling left it out. Returns 0 only when the call itself was wrong.
	 */
	EventId Record(TypeId Type, TimeUs Time, EntityId Entity, std::span<const Value> Values, EventId Cause = 0);
	/**
	 * The same for a decision type. Chosen is the position in Options, or -1 when nothing was chosen. Of more
	 * than MaxOptions options, the chosen one and those with the best scores are kept.
	 */
	EventId Decide(TypeId Type, TimeUs Time, EntityId Entity, std::span<const Value> Inputs,
		std::span<const Option> Options, int Chosen, EventId Cause = 0);

	/** Names an entity. Define it again to rename it. Ids are never reused within a recording. */
	void DefineEntity(EntityId Entity, std::string_view TypeName, std::string_view Name);
	/** Lets the recorder forget the entity's name once its events are written. */
	void EndEntity(EntityId Entity);

	/** Replaces these names in every text recorded since the last drain and from now on. */
	void HidePlayers(std::span<const std::string> Names);

	/**
	 * Notes that this recording's clock showed Time when the clock of the session's server was known to show
	 * ServerTime, RoundTripMs being the current network delay. Servers note their own clock. Queries use this
	 * to put several recordings of one session on one time line.
	 */
	void Sync(TimeUs Time, std::string_view Session, TimeUs ServerTime, double RoundTripMs);
	/** Notes that Mine is what the recording of that session's server calls Theirs. For clients. */
	void SameAs(TimeUs Time, EntityId Mine, std::string_view Session, EntityId Theirs);

	/** Moves what the threads recorded into chunks. Now decides when a chunk is old enough to be written. */
	void Drain(TimeUs Now);
	/** Takes the memory and the lock that the first event of a thread needs, so that no later one does. */
	void PrepareThread();
	/**
	 * Drains and writes everything at once, but gives up when another thread holds a lock: after a crash it may
	 * never let go. This still allocates, so a crash handler has to leave it to another thread; see CrashNote.
	 */
	bool TryFlush(TimeUs Now);
	/** Drains, writes everything and completes the files. Recording after this only reaches memory. */
	void Close(TimeUs Now);

	/** A complete recording of what is still in memory, in the file format. */
	Bytes Snapshot(TimeUs Now);
	RecorderStats Stats() const;

private:
	struct Implementation;
	std::unique_ptr<Implementation> Impl;
};
}
