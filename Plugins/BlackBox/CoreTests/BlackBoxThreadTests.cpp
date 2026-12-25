#include "BlackBoxTestTools.h"
#include "Core/BlackBoxCrash.h"
#include "Core/BlackBoxRecording.h"

#include <atomic>
#include <chrono>
#include <set>
#include <thread>

using namespace blackboxtest;

// Every event carries a value computed from the others, so a torn or mixed one shows. Tools/check_races.py
// builds this file with a race detector as well.

TEST(ThreadsLoseAndMixNothing)
{
	constexpr int Threads = 4;
	const int PerThread = bSlowBuild ? 8000 : 60000;
	MemoryStorage Folder;
	RecorderConfig Config;
	Config.ThreadBufferBytes = 1 << 16;
	Recorder Mine(Config, &Folder);
	std::atomic<int> Running{Threads};
	std::atomic<int> Refused{0};
	std::vector<std::thread> Workers;
	for (int T = 0; T < Threads; ++T)
	{
		Workers.emplace_back([&, T]
		{
			// Every thread announces the type itself, at the same time as the others.
			const TypeId Type = Mine.Register({"work", {{"thread", Kind::Int}, {"number", Kind::Int}, {"proof", Kind::Int}, {"note", Kind::Text}}, Lane::Main});
			const TypeId Own = Mine.Register({"own" + std::to_string(T), {{"number", Kind::Int}}, Lane::Main});
			EventId Before = 0;
			for (int I = 0; I < PerThread; ++I)
			{
				const std::string Note = "note " + std::to_string((T * 31 + I) % 97);
				const Value Values[] = {Value::OfInt(T), Value::OfInt(I), Value::OfInt((T * 1000003LL) ^ (I * 7919LL)), Value::OfText(Note)};
				const EventId Id = Mine.Record(Type, I, EntityId(T + 1), Values, Before);
				Refused += Id == 0;
				Before = Id;
				if (I % 1000 == 0)
				{
					Mine.Record(Own, I, 0, std::span(Values).subspan(1, 1));
				}
				if (I % 128 == 0)
				{
					std::this_thread::yield(); // let the draining thread keep up on a busy machine
				}
			}
			--Running;
		});
	}
	TimeUs Now = 0;
	while (Running > 0)
	{
		Mine.Drain(Now += 1000);
	}
	for (std::thread& W : Workers)
	{
		W.join();
	}
	Mine.Close(Now);
	const RecorderStats Stats = Mine.Stats();
	EXPECT_EQ(Refused.load(), 0);
	EXPECT_EQ(Stats.Threads, std::uint32_t(Threads));

	const std::shared_ptr<Recording> Read = Open(Folder);
	REQUIRE(Read);
	std::vector<std::vector<char>> Seen(Threads, std::vector<char>(std::size_t(PerThread)));
	std::vector<std::map<std::int64_t, EventId>> Last(Threads);
	std::set<EventId> Ids;
	std::uint64_t Wrong = 0, Found = 0, Lost = 0;
	std::vector<std::pair<EventId, EventId>> Previous(std::size_t(Threads * PerThread));
	for (ChunkRead& C : Read->Chunks)
	{
		DecodedChunk Chunk;
		Read->Decode(C, Chunk);
		for (const EventRead& E : Chunk.Events)
		{
			const Value* V = Chunk.Values.data() + E.FirstValue;
			const std::string& Name = Read->Types[E.Type].Name;
			Lost += Name == "bb_lost" && V[0].Text == "work" ? std::uint64_t(V[1].Int) : 0;
			if (Name != "work")
			{
				continue;
			}
			const std::int64_t T = V[0].Int, I = V[1].Int;
			const bool bIntact = T >= 0 && T < Threads && I >= 0 && I < PerThread && V[2].Int == ((T * 1000003LL) ^ (I * 7919LL)) && E.Time == I
				&& E.Entity == EntityId(T + 1) && V[3].Text == "note " + std::to_string((T * 31 + I) % 97);
			if (!bIntact || Seen[std::size_t(T)][std::size_t(I)]++)
			{
				++Wrong;
				continue;
			}
			++Found;
			Previous[std::size_t(T * PerThread + I)] = {E.Id, E.Cause};
			Wrong += !Ids.insert(E.Id).second;
		}
	}
	for (std::size_t I = 1; I < Previous.size(); ++I)
	{
		const bool bBoth = Previous[I].first && Previous[I - 1].first && I % std::size_t(PerThread);
		Wrong += bBoth && Previous[I].second != Previous[I - 1].first;
	}
	EXPECT_EQ(Wrong, 0u);
	EXPECT_EQ(Found + Lost, std::uint64_t(Threads * PerThread)); // the overflow is large, but the scheduler may still win
	std::printf("%llu events from %d threads, %llu lost and reported\n", (unsigned long long)(Found), Threads, (unsigned long long)(Lost));
}

TEST(ThreadsThatEndAreReplaced)
{
	Recorder Mine({});
	Recorder Second({}); // the same threads use two recorders, as with a server and a client in one editor
	const TypeId Type = Mine.Register({"tick", {{"wave", Kind::Int}}});
	const TypeId SecondType = Second.Register({"tock", {{"wave", Kind::Int}}});
	for (int Wave = 0; Wave < 40; ++Wave)
	{
		std::vector<std::thread> Workers;
		for (int T = 0; T < 3; ++T)
		{
			Workers.emplace_back([&]
			{
				const Value V[] = {Value::OfInt(Wave)};
				for (int I = 0; I < 50; ++I)
				{
					Mine.Record(Type, Wave, 0, V);
					Second.Record(SecondType, Wave, 0, V);
				}
			});
		}
		for (std::thread& W : Workers)
		{
			W.join();
		}
		Mine.Drain(Wave);
		Second.Drain(Wave);
	}
	EXPECT(Mine.Stats().Threads <= 3);
	const std::shared_ptr<Recording> Read = Open({Mine.Snapshot(0)}), Other = Open({Second.Snapshot(0)});
	EXPECT_EQ(Query(*Read, "stats count, distinct(wave), distinct(id) of tick")["result"]["distinct(id)"].Number(), 6000);
	EXPECT_EQ(Query(*Other, "count tock")["result"]["count"].Number(), 6000);
}

namespace
{
/** Records when its thread is already taking itself apart. */
struct LastWords
{
	Recorder* Target = nullptr;
	TypeId Type = 0;

	~LastWords()
	{
		if (Target)
		{
			Target->Record(Type, 1, 0, {});
		}
	}
};
}

TEST(RecordingIsHarmlessWhileAThreadEnds)
{
	Recorder Mine({});
	const TypeId Type = Mine.Register({"word", {}, Lane::Main});
	for (int I = 0; I < 5; ++I)
	{
		std::thread([&]
		{
			thread_local LastWords Words; // made before the recorder's own, so it goes after them
			Words.Target = &Mine;
			Words.Type = Type;
			Mine.Record(Type, 0, 0, {});
		}).join();
	}
	Mine.Drain(1);
	const RecorderStats Stats = Mine.Stats();
	EXPECT_EQ(Stats.Threads, 1u); // no thread kept its buffer
	EXPECT_EQ(Stats.Recorded + Stats.Rejected, 10u);
}

namespace
{
/** A disk that does not answer until it is told to, or until a broken test has waited long enough. */
class StuckStorage final : public Storage
{
public:
	virtual bool Append(const std::string&, std::span<const std::uint8_t>) override
	{
		bInside = true;
		for (int Waited = 0; bStuck && Waited < 10'000; ++Waited)
		{
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		return true;
	}
	virtual void Close(const std::string&) override {}
	virtual bool Remove(const std::string&) override { return true; }
	virtual std::vector<StoredFile> List() override { return {}; }

	std::atomic<bool> bStuck{true}, bInside{false};
};
}

TEST(NothingWaitsForASlowDisk)
{
	StuckStorage Disk;
	Recorder Mine({}, &Disk);
	const TypeId Type = Mine.Register({"tick", {{"n", Kind::Int}}, Lane::Main});
	const Value V[] = {Value::OfInt(1)};
	Mine.Record(Type, 0, 0, V);
	Mine.Drain(0);
	std::thread Writer([&] { Mine.Drain(10'000'000); });
	while (!Disk.bInside)
	{
		std::this_thread::yield();
	}
	const auto Start = std::chrono::steady_clock::now();
	EXPECT(!Mine.TryFlush(10'000'000));
	int Kept = 0;
	std::thread([&] // a thread that is new to the recorder, with an event that is new too
	{
		Kept += Mine.Record(Mine.Register({"new", {}}), 0, 0, {}) != 0;
		const std::string Names[] = {"Ann"};
		Mine.HidePlayers(Names);
	}).join();
	for (int I = 0; I < 20'000; ++I)
	{
		Kept += Mine.Record(Type, I, 0, V) != 0;
	}
	EXPECT_EQ(Kept, 20'001);
	EXPECT(SecondsSince(Start) < 5);
	Disk.bStuck = false;
	Writer.join();
	Mine.Close(20'000'000);
	EXPECT_EQ(Mine.Stats().Recorded + Mine.Stats().Lost, 20'002u);
}

TEST(AnotherThreadSavesACrash)
{
	MemoryStorage Folder;
	Recorder Mine({}, &Folder);
	const TypeId Tick = Mine.Register({"tick", {{"n", Kind::Int}}});
	const TypeId Crash = Mine.Register({"crash", {{"text", Kind::Text}}, Lane::Main});
	CrashNote Note;
	const auto Start = std::chrono::steady_clock::now();
	EXPECT(!Note.Tell(60'000)); // a game without threads
	EXPECT(SecondsSince(Start) < 5);
	EXPECT(!Note.Crashed());

	std::atomic<bool> bStop{false}, bReady{false};
	std::thread Saver([&]
	{
		Mine.PrepareThread();
		Note.Watch(true);
		bReady = true;
		while (!bStop)
		{
			std::this_thread::sleep_for(std::chrono::milliseconds(2));
			if (Note.Crashed())
			{
				const Value V[] = {Value::OfText("Assertion failed")};
				Mine.Record(Crash, 7000, 0, V);
				if (Mine.TryFlush(7000))
				{
					Note.Saved();
					return;
				}
			}
		}
	});
	while (!bReady)
	{
		std::this_thread::yield();
	}
	for (int I = 0; I < 7; ++I)
	{
		const Value V[] = {Value::OfInt(I)};
		Mine.Record(Tick, I * 1000, 0, V);
	}
	EXPECT(Note.Tell(60'000));
	// The process is gone now, so nothing else gets written.
	const std::map<std::string, Bytes> Files = Folder.Files;
	bStop = true;
	Saver.join();
	std::vector<Bytes> Data;
	for (const auto& [Name, File] : Files)
	{
		Data.push_back(File);
	}
	const std::shared_ptr<Recording> Read = Open(Data);
	REQUIRE(Read);
	EXPECT_EQ(Query(*Read, "count tick")["result"]["count"].Number(), 7);
	EXPECT_EQ(Query(*Read, "events crash")["events"][0]["values"]["text"].Text(), std::string("Assertion failed"));

	// A thread that cannot save keeps the handler for the time it was given, and no longer.
	CrashNote Hopeless;
	Hopeless.Watch(true);
	EXPECT(!Hopeless.Tell(30));
	EXPECT(Hopeless.Crashed());
}

TEST(EverythingAtOnce)
{
	MemoryStorage Folder;
	RecorderConfig Config;
	Config.ThreadBufferBytes = 1 << 13; // so small that the overflow and the loss counters are busy too
	Config.ChunkEvents = 100;
	Config.MaxEntities = 200;
	Config.DetailMemory = Config.MainMemory = 100'000; // what every question below has to read
	Recorder Mine(Config, &Folder);
	std::atomic<bool> bStop{false};
	std::vector<std::thread> Workers;
	for (int T = 0; T < 3; ++T)
	{
		Workers.emplace_back([&, T]
		{
			for (int I = 0; !bStop; ++I)
			{
				const TypeId Main = Mine.Register({"main" + std::to_string(I % 50), {{"n", Kind::Int}, {"twice", Kind::Int}}, Lane::Main});
				const TypeId Detail = Mine.Register({"detail", {{"n", Kind::Int}, {"twice", Kind::Int}}, Lane::Detail, false, 5000});
				const Value V[] = {Value::OfInt(I), Value::OfInt(I * 2)};
				Mine.DefineEntity(EntityId(I % 100 + 1), "Thing", "Thing_" + std::to_string(I % 7));
				for (int N = 0; N < 20; ++N)
				{
					Mine.Record(N % 5 ? Detail : Main, I * 10 + T, EntityId(I % 100 + 1), V);
				}
				Mine.EndEntity(EntityId(I % 100 + 1));
				if (I % 1000 == 0)
				{
					const std::string Name[] = {"player " + std::to_string(I)};
					Mine.HidePlayers(Name);
				}
				if (I % 8 == 0) // or a slow machine records faster than it drains, for as long as the test takes
				{
					std::this_thread::sleep_for(std::chrono::microseconds(200));
				}
			}
		});
	}
	// The game drains on one thread while an agent asks on another.
	Workers.emplace_back([&]
	{
		while (!bStop)
		{
			Mine.Drain(1'000'000);
			std::this_thread::sleep_for(std::chrono::microseconds(200)); // a mutex promises no turns
		}
	});
	std::uint64_t Asked = 0;
	for (int I = 0; I < (bSlowBuild ? 20 : 150) || Asked < 1000; ++I) // the workers may need a while to start
	{
		const std::shared_ptr<Recording> Read = Open({Mine.Snapshot(1'000'000)});
		const Node Answer = Query(*Read, "stats count, sum(n), sum(twice) of *")["result"];
		EXPECT_EQ(Answer["sum(n)"].Number() * 2, Answer["sum(twice)"].Number());
		Asked += std::uint64_t(Answer["count"].Number());
		EXPECT(Mine.Stats().Offered >= Mine.Stats().Recorded / 100);
		Mine.TryFlush(1'000'000);
	}
	bStop = true;
	for (std::thread& W : Workers)
	{
		W.join();
	}
	Mine.Close(1'000'000);
	const std::shared_ptr<Recording> Read = Open(Folder);
	REQUIRE(Read);
	EXPECT_EQ(Read->DamagedChunks, 0u);
}
