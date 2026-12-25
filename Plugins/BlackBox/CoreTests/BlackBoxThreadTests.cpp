#include "BlackBoxTestTools.h"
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
