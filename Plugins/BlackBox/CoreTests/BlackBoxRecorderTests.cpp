#include "BlackBoxTestTools.h"
#include "Core/BlackBoxRecording.h"

#include <cmath>
#include <limits>
#include <set>

using namespace blackboxtest;

namespace
{
/** What a test recorded, in its own words, to hold against what is read back. */
struct Expected
{
	TimeUs Time;
	EventId Cause;
	EntityId Entity;
	std::string Type;
	std::string Contents;
};

std::string Show(const Value& V)
{
	char Digits[64];
	switch (V.Type)
	{
	case Kind::Text: return "t:" + std::string(V.Text);
	case Kind::Float: std::snprintf(Digits, sizeof(Digits), "f:%a", V.Float); return Digits;
	case Kind::Position:
		return "p:" + std::to_string(V.Tenths[0]) + "," + std::to_string(V.Tenths[1]) + "," + std::to_string(V.Tenths[2]);
	case Kind::None: return "-";
	default: return std::to_string(int(V.Type)) + ":" + std::to_string(V.Int);
	}
}

Expected Describe(const Recording& From, const DecodedChunk& Chunk, const EventRead& E)
{
	Expected Result{E.Time, E.Cause, E.Entity, From.Types[E.Type].Name, ""};
	for (std::size_t F = 0; F < From.Types[E.Type].Fields.size(); ++F)
	{
		Result.Contents += Show(Chunk.Values[E.FirstValue + F]) + ";";
	}
	if (From.Types[E.Type].bDecision)
	{
		Result.Contents += "chose " + std::to_string(E.Chosen);
		for (std::uint32_t O = 0; O < E.Options; ++O)
		{
			const OptionRead& Choice = Chunk.Options[E.FirstOption + O];
			Result.Contents += "|" + std::string(Choice.Name) + "=" + Show(Choice.Score);
			for (std::uint32_t W = 0; W < Choice.Weights; ++W)
			{
				Result.Contents += "*" + Show(Chunk.Weights[Choice.FirstWeight + W]);
			}
		}
	}
	return Result;
}

/** Every event of a recording by id. Chunks that cannot be read are left out. */
std::map<EventId, Expected> ReadAll(Recording& From, int* Repeated = nullptr)
{
	std::map<EventId, Expected> Result;
	for (ChunkRead& C : From.Chunks)
	{
		DecodedChunk Chunk;
		From.Decode(C, Chunk);
		for (const EventRead& E : Chunk.Events)
		{
			if (!From.Types[E.Type].Name.starts_with("bb_") && !Result.emplace(E.Id, Describe(From, Chunk, E)).second && Repeated)
			{
				++*Repeated;
			}
		}
	}
	return Result;
}

bool Same(const Expected& A, const Expected& B)
{
	return A.Time == B.Time && A.Cause == B.Cause && A.Entity == B.Entity && A.Type == B.Type && A.Contents == B.Contents;
}

/** Records random events of random types with every kind of value, and remembers them. */
struct RandomGame
{
	RandomGame(Recorder& InInto, std::uint64_t Seed) : Into(InInto), R{Seed}
	{
		for (int T = 0; T < 20; ++T)
		{
			Schema Type;
			Type.Name = "type" + std::to_string(T);
			Type.Keep = T % 5 == 0 ? Lane::Main : Lane::Detail;
			Type.bDecision = T % 4 == 3;
			for (std::int64_t F = R.Below(7); F > 0; --F)
			{
				Type.Fields.push_back({"field" + std::to_string(F), Kind(1 + R.Below(7))});
			}
			Types.push_back(Type);
			Numbers.push_back(Into.Register(Type));
		}
	}

	Value AnyValue(Kind K)
	{
		switch (K)
		{
		case Kind::Int: return Value::OfInt(R.Chance(0.1) ? std::int64_t(R.Next()) : R.Below(200) - 100);
		case Kind::Float: return Value::OfFloat(R.Chance(0.5) ? double(R.Below(10000)) / 10 : R.Unit());
		case Kind::Bool: return Value::OfBool(R.Chance(0.5));
		case Kind::Entity: return Value::OfEntity(EntityId(1 + R.Below(50)));
		case Kind::Event: return Value::OfEvent(EventId(1 + R.Below(100000)));
		case Kind::Position:
		{
			Value V;
			V.Type = Kind::Position;
			V.Tenths = {std::int32_t(R.Below(2000000) - 1000000), std::int32_t(R.Below(2000000) - 1000000), std::int32_t(R.Next())};
			return V;
		}
		default:
			Texts.push_back("text " + std::to_string(R.Below(300)) + (R.Chance(0.1) ? " 僵尸" : ""));
			return Value::OfText(Texts.back());
		}
	}

	void Step(TimeUs Time)
	{
		const std::size_t T = std::size_t(R.Below(std::int64_t(Types.size())));
		const Schema& Type = Types[T];
		std::vector<Value> Values;
		Expected E{Time, R.Chance(0.3) && LastId ? LastId : 0, R.Chance(0.9) ? EntityId(1 + R.Below(50)) : 0, Type.Name, ""};
		for (const Field& F : Type.Fields)
		{
			Values.push_back(R.Chance(0.1) ? Value() : AnyValue(F.Type));
			E.Contents += Show(Values.back()) + ";";
		}
		if (!Type.bDecision)
		{
			LastId = Into.Record(Numbers[T], Time, E.Entity, Values, E.Cause);
		}
		else
		{
			std::vector<Option> Options(std::size_t(R.Below(5)));
			std::vector<std::vector<double>> Weights(Options.size());
			const int Chosen = int(R.Below(std::int64_t(Options.size()) + 1)) - 1;
			E.Contents += "chose " + std::to_string(Chosen);
			for (std::size_t O = 0; O < Options.size(); ++O)
			{
				Texts.push_back("option " + std::to_string(O));
				Options[O].Name = Texts.back();
				Options[O].Score = R.Chance(0.1) ? std::nan("") : R.Unit();
				E.Contents += "|" + Texts.back() + "=" + (Options[O].Score == Options[O].Score ? Show(Value::OfFloat(Options[O].Score)) : "-");
				for (std::size_t W = 0; R.Chance(0.5) && W < Values.size(); ++W)
				{
					Weights[O].push_back(double(R.Below(100)) / 7);
				}
				if (Weights[O].size() != Values.size())
				{
					Weights[O].clear(); // incomplete weights are ignored
				}
				Options[O].Weights = Weights[O];
				for (const double W : Weights[O])
				{
					E.Contents += "*" + Show(Value::OfFloat(W));
				}
			}
			LastId = Into.Decide(Numbers[T], Time, E.Entity, Values, Options, Chosen, E.Cause);
		}
		Recorded[LastId] = E;
	}

	Recorder& Into;
	Random R;
	std::vector<Schema> Types;
	std::vector<TypeId> Numbers;
	std::deque<std::string> Texts;
	std::map<EventId, Expected> Recorded;
	EventId LastId = 0;
};

int CountDifferences(const std::map<EventId, Expected>& Wanted, const std::map<EventId, Expected>& Read)
{
	int Wrong = int(Wanted.size() > Read.size() ? Wanted.size() - Read.size() : Read.size() - Wanted.size());
	for (const auto& [Id, E] : Wanted)
	{
		const auto Found = Read.find(Id);
		if (Found != Read.end() && !Same(E, Found->second))
		{
			if (Wrong++ == 0)
			{
				std::printf("wanted %s %s\nread   %s %s\n", E.Type.c_str(), E.Contents.c_str(), Found->second.Type.c_str(), Found->second.Contents.c_str());
			}
		}
	}
	return Wrong;
}
}

TEST(EverythingRecordedIsReadBack)
{
	for (std::uint64_t Seed = 1; Seed <= 8; ++Seed)
	{
		MemoryStorage Folder;
		RecorderConfig Config;
		Config.ChunkEvents = std::uint32_t(1) << (Seed + 2);
		Config.MaxStringBytes = Seed % 2 ? 1 << 20 : 2000; // even seeds run out of table and write texts in place
		StorageConfig Files;
		Files.MaxFileBytes = (1 + Seed % 3) * 10000;
		Recorder Mine(Config, &Folder, Files);
		RandomGame Game(Mine, Seed);
		TimeUs Time = 0;
		for (int I = 0; I < 6000; ++I)
		{
			Time += Game.R.Below(3) ? 0 : Game.R.Below(40000);
			Game.Step(Time);
			if (I % 97 == 0)
			{
				Mine.Drain(Time);
			}
		}
		Mine.Close(Time);
		const std::shared_ptr<Recording> Read = Open(Folder);
		REQUIRE(Read);
		int Repeated = 0;
		EXPECT_EQ(CountDifferences(Game.Recorded, ReadAll(*Read, &Repeated)), 0);
		EXPECT_EQ(Repeated, 0);
		EXPECT_EQ(Read->DamagedChunks, 0u);
		EXPECT(Read->Parts[0].bEndedCleanly);
		EXPECT(Folder.Files.size() > 4);
	}
}

TEST(EqualInputGivesEqualFiles)
{
	MemoryStorage Folders[2];
	for (MemoryStorage& Folder : Folders)
	{
		Recorder Mine({}, &Folder);
		RandomGame Game(Mine, 5);
		for (int I = 0; I < 3000; ++I)
		{
			Game.Step(I * 1000);
		}
		Mine.Close(3'000'000);
	}
	EXPECT(Folders[0].Files == Folders[1].Files);
}

TEST(FileCutAnywhereKeepsCompleteChunks)
{
	MemoryStorage Folder;
	RecorderConfig Config;
	Config.ChunkEvents = 12;
	Recorder Mine(Config, &Folder);
	RandomGame Game(Mine, 3);
	for (int I = 0; I < 70; ++I)
	{
		Game.Step(I * 1000);
	}
	Mine.Close(70000);
	for (const auto& [Name, Whole] : Folder.Files)
	{
		const std::shared_ptr<Recording> Complete = Open({Whole});
		std::size_t Before = 0;
		for (std::size_t Cut = 0; Cut <= Whole.size(); ++Cut)
		{
			const std::shared_ptr<Recording> Read = Open({Bytes(Whole.begin(), Whole.begin() + std::ptrdiff_t(Cut))});
			if (!Read)
			{
				EXPECT(Cut < FileMagic.size());
				continue;
			}
			std::size_t Wanted = 0;
			for (const ChunkRead& C : Complete->Chunks)
			{
				Wanted += C.Offset + HeaderBytes + C.Header.PayloadBytes <= Cut ? C.Header.Events : 0;
			}
			const std::map<EventId, Expected> Events = ReadAll(*Read);
			int Wrong = 0;
			for (const auto& [Id, E] : Events)
			{
				Wrong += !Same(E, Game.Recorded[Id]);
			}
			if (Events.size() != Wanted || Wrong || Read->Parts[0].bEndedCleanly != (Cut == Whole.size()))
			{
				coretest::Fail(__FILE__, __LINE__, "cut at " + std::to_string(Cut) + ": " + std::to_string(Events.size()) + " of "
					+ std::to_string(Wanted) + " events, " + std::to_string(Wrong) + " wrong");
				return;
			}
			EXPECT(Events.size() >= Before);
			Before = Events.size();
		}
	}
}

TEST(DamageStaysInOneChunk)
{
	MemoryStorage Folder;
	RecorderConfig Config;
	Config.ChunkEvents = 20;
	Recorder Mine(Config, &Folder);
	RandomGame Game(Mine, 4);
	for (int I = 0; I < 2000; ++I)
	{
		Game.Step(I * 1000);
	}
	Mine.Close(2'000'000);
	const std::string Name = "recording.detail.0001.bbox";
	const Bytes Whole = Folder.Files[Name];
	std::map<EventId, Expected> All = ReadAll(*Open({Whole}));
	Random R{9};
	int LostNames = 0;
	for (int Try = 0; Try < (bSlowBuild ? 40 : 200); ++Try)
	{
		Bytes Damaged = Whole;
		const int What = int(R.Below(3));
		const std::size_t At = FileMagic.size() + std::size_t(R.Below(std::int64_t(Whole.size() - FileMagic.size())));
		if (What == 0)
		{
			Damaged[At] ^= std::uint8_t(1 + R.Below(255)); // a changed byte
		}
		else if (What == 1)
		{
			Damaged.erase(Damaged.begin() + std::ptrdiff_t(At)); // a missing byte moves everything after it
		}
		else
		{
			Damaged.insert(Damaged.begin() + std::ptrdiff_t(At), std::uint8_t(R.Next()));
		}
		const std::shared_ptr<Recording> Read = Open({Damaged});
		REQUIRE(Read);
		const std::map<EventId, Expected> Events = ReadAll(*Read);
		int Wrong = 0;
		for (const auto& [Id, E] : Events)
		{
			const Expected& Wanted = All[Id];
			// A damaged definition can take names with it, but never the numbers.
			const bool bNamesLost = E.Type != Wanted.Type || E.Contents.find("t:?") != E.Contents.npos || E.Contents.find("|?") != E.Contents.npos;
			LostNames += bNamesLost;
			Wrong += E.Time != Wanted.Time || E.Entity != Wanted.Entity || (!bNamesLost && E.Contents != Wanted.Contents);
		}
		if (All.size() - Events.size() > Config.ChunkEvents || Wrong)
		{
			coretest::Fail(__FILE__, __LINE__, "damage at " + std::to_string(At) + " lost " + std::to_string(All.size() - Events.size())
				+ " events and changed " + std::to_string(Wrong));
			return;
		}
	}
	EXPECT_EQ(LostNames, 0); // because definitions are repeated
}

TEST(HostileFilesAreHarmless)
{
	MemoryStorage Folder;
	RecorderConfig Config;
	Config.ChunkEvents = 30;
	Recorder Mine(Config, &Folder);
	RandomGame Game(Mine, 6);
	for (int I = 0; I < 300; ++I)
	{
		Game.Step(I * 1000);
		Mine.DefineEntity(EntityId(1 + I % 50), I % 2 ? "Zombie" : "Player", "Thing_" + std::to_string(I % 50));
		if (I % 40 == 0)
		{
			Mine.Sync(I * 1000, "session", I * 1000, 20);
		}
	}
	Mine.Close(300'000);
	std::vector<Bytes> Files;
	for (const auto& [Name, Data] : Folder.Files)
	{
		Files.push_back(Data);
	}
	Random R{77};
	const std::vector<std::string> Questions = {"info", "types", "events * for 7", "stats count, max(time) of * by type", "why 3", "trace first *",
		"explain last type3", "explain last type7", "outliers", "changes", "entities"};
	for (int Try = 0; Try < (bSlowBuild ? 150 : 1000); ++Try)
	{
		std::vector<Bytes> Bad = Files;
		Bytes& Data = Bad[std::size_t(R.Below(std::int64_t(Bad.size())))];
		// Change contents and then repair every checksum, so that the decoder sees the nonsense.
		std::vector<std::size_t> Chunks;
		ChunkHeader Header;
		for (std::size_t At = FileMagic.size(); ReadHeader(std::span(Data).subspan(std::min(At, Data.size())), Header); At += HeaderBytes + Header.PayloadBytes)
		{
			Chunks.push_back(At);
		}
		for (int Changes = 1 + int(R.Below(4)); Changes > 0; --Changes)
		{
			const std::size_t At = Chunks[std::size_t(R.Below(std::int64_t(Chunks.size())))];
			ReadHeader(std::span(Data).subspan(At), Header);
			if (R.Chance(0.1))
			{
				Header.Events = std::uint32_t(R.Next());
				Header.Last = std::int64_t(R.Next() >> R.Below(60));
			}
			for (std::int64_t Edits = R.Below(6); Edits > 0 && Header.PayloadBytes; --Edits)
			{
				Data[At + HeaderBytes + std::size_t(R.Below(Header.PayloadBytes))] = R.Chance(0.3) ? 0xFF : std::uint8_t(R.Next());
			}
			Header.PayloadCrc = Crc32(std::span(Data).subspan(At + HeaderBytes, Header.PayloadBytes));
			Bytes Repaired;
			WriteHeader(Repaired, Header);
			std::copy(Repaired.begin(), Repaired.end(), Data.begin() + std::ptrdiff_t(At));
		}
		const std::shared_ptr<Recording> Read = Open(Bad);
		REQUIRE(Read);
		const Node Answer = Query(*Read, Questions[std::size_t(R.Below(std::int64_t(Questions.size())))]);
		EXPECT(Answer["ok"].Is == Node::What::Bool);
	}
	for (int Try = 0; Try < 500; ++Try)
	{
		Bytes Noise(std::size_t(R.Below(200)));
		for (std::uint8_t& B : Noise)
		{
			B = std::uint8_t(R.Next());
		}
		Noise.insert(Noise.begin(), FileMagic.begin(), FileMagic.end());
		if (const std::shared_ptr<Recording> Read = Open({Noise}))
		{
			EXPECT(Query(*Read, "events *")["ok"].True());
		}
	}
}

TEST(NonsenseIsRefusedOrRecordedAsEmpty)
{
	Recorder Mine({});
	const double Nan = std::nan(""), Infinity = std::numeric_limits<double>::infinity();
	const TypeId Type = Mine.Register({"thing", {{"n", Kind::Int}, {"x", Kind::Float}, {"who", Kind::Entity}, {"at", Kind::Position}}});
	const TypeId Choice = Mine.Register({"choice", {}, Lane::Main, true});
	const Value Good[] = {Value::OfInt(1), Value::OfFloat(2), Value::OfEntity(3), Value::OfPosition(1, 2, 3)};
	const Value Bad[] = {Value::OfFloat(Nan), Value::OfFloat(Infinity), Value::OfEntity(MaxEntityId + 1), Value::OfPosition(1, Nan, 3)};
	const Value Other[] = {Value::OfText("5"), Value::OfInt(7), Value::OfInt(3), Value::OfPosition(1e300, -1e300, 0.04)};
	EXPECT_EQ(Mine.Record(0, 0, 0, Good), 0u);
	EXPECT_EQ(Mine.Record(999, 0, 0, Good), 0u);
	EXPECT_EQ(Mine.Record(60000, 0, 0, Good), 0u);
	EXPECT_EQ(Mine.Record(Type, 0, 0, std::span(Good).first(3)), 0u);
	EXPECT_EQ(Mine.Record(Type, 0, MaxEntityId + 1, Good), 0u);
	EXPECT_EQ(Mine.Record(Choice, 0, 0, {}), 0u); // a decision without its options
	EXPECT_EQ(Mine.Decide(Choice, 0, 0, {}, {}, 0), 0u);
	EXPECT_EQ(Mine.Decide(Choice, 0, 0, {}, std::vector<Option>(40), 40), 0u);
	EXPECT_EQ(Mine.Stats().Rejected, 8u);

	EXPECT(Mine.Record(Type, INT64_MIN, 1, Bad) != 0);
	EXPECT(Mine.Record(Type, INT64_MAX, 1, Other, ~0ull) != 0);
	const std::shared_ptr<Recording> Read = Open({Mine.Snapshot(0)});
	REQUIRE(Read);
	const Node Events = Query(*Read, "events *")["events"];
	REQUIRE(Events.Size() == 2);
	EXPECT_EQ(Events[0]["t"].Number(), 0);
	EXPECT_EQ(Events[0]["values"].Size(), 1u); // infinity became the largest number
	EXPECT_EQ(Events[0]["values"]["x"].Number(), std::numeric_limits<double>::max());
	EXPECT_EQ(Events[1]["values"]["x"].Number(), 7);
	EXPECT_EQ(Events[1]["values"].Size(), 2u); // text is not a number, and a number is not an entity
	EXPECT_EQ(Events[1]["values"]["at"][0].Number(), 214748364.7);
	EXPECT(Events[1]["cause"].Is == Node::What::Missing);
}

TEST(TypesAreSharedVariedAndLimited)
{
	Recorder Mine({});
	const TypeId A = Mine.Register({"Damage", {{"amount", Kind::Float}}});
	EXPECT_EQ(Mine.Register({"damage", {{"amount", Kind::Float}}}), A);
	const TypeId B = Mine.Register({"damage", {{"amount", Kind::Float}, {"type", Kind::Text}, {"Type", Kind::Text}}});
	EXPECT(B != A && B != 0);
	EXPECT(Mine.Register({"bb_lost", {{"what", Kind::Text}, {"count", Kind::Int}}}) > 2); // cannot pose as the recorder
	EXPECT_EQ(Mine.Register({"wide", std::vector<Field>(MaxFields + 1, {"f", Kind::Int})}), 0u);
	EXPECT_EQ(Mine.Register({"odd", {{"f", Kind(99)}}}), 0u);
	int Made = 0;
	for (int I = 0; I < 1000; ++I)
	{
		Made += Mine.Register({"t" + std::to_string(I), {}}) != 0;
	}
	EXPECT(Made > 400 && Made < 512);
	const Value One[] = {Value::OfFloat(1)};
	const Value Three[] = {Value::OfFloat(2), Value::OfText("fire"), Value::OfText("bite")};
	Mine.Record(A, 0, 0, One);
	Mine.Record(B, 1, 0, Three);
	const std::shared_ptr<Recording> Read = Open({Mine.Snapshot(0)});
	EXPECT_EQ(Query(*Read, "stats count, sum(amount) of damage")["result"]["sum(amount)"].Number(), 3);
	EXPECT_EQ(Query(*Read, "count damage where type_ = 'fire' and type__ = 'BITE'")["result"]["count"].Number(), 1);
}

TEST(FullBuffersAreReportedNotHidden)
{
	RecorderConfig Config;
	Config.ThreadBufferBytes = 1 << 14;
	Recorder Mine(Config);
	const TypeId Detail = Mine.Register({"chatter", {{"n", Kind::Int}}});
	const TypeId Main = Mine.Register({"downed", {{"n", Kind::Int}}, Lane::Main});
	for (int I = 0; I < 5000; ++I)
	{
		const Value V[] = {Value::OfInt(I)};
		Mine.Record(I % 10 ? Detail : Main, I, 0, V); // and nobody drains
	}
	const std::shared_ptr<Recording> Read = Open({Mine.Snapshot(5000)});
	const Node Important = Query(*Read, "count downed");
	EXPECT_EQ(Important["result"]["count"].Number(), 500);
	EXPECT(Important["warnings"].Is == Node::What::Missing);
	const Node Answer = Query(*Read, "count chatter");
	const double Kept = Answer["result"]["count"].Number();
	EXPECT(Kept > 100 && Kept < 4500);
	const std::string Warning = std::to_string(4500 - int(Kept)) + " chatter events of this time are missing: a buffer was full or a file could not be written";
	EXPECT_EQ(Answer["warnings"][0].Text(), Warning);
	EXPECT_EQ(Mine.Stats().Lost, std::uint64_t(4500 - Kept));
}

TEST(SamplingKeepsStatisticsHonest)
{
	const int Runs = bSlowBuild ? 6 : 40;
	int Covered = 0, Entities = 0, EntitiesCovered = 0;
	double Bias = 0, WorstShare = 0;
	for (int Run = 0; Run < Runs; ++Run)
	{
		RecorderConfig Config;
		Config.Recording = std::uint64_t(Run) + 100;
		Recorder Mine(Config);
		const TypeId Type = Mine.Register({"move", {{"speed", Kind::Float}}, Lane::Detail, false, 200});
		// 100 zombies report in the same order every frame. Keeping every n-th event would always see the
		// same zombies; half way the rate rises tenfold.
		std::vector<double> Truth(100);
		double Total = 0, Sum = 0;
		for (int Frame = 0; Frame < 1200; ++Frame)
		{
			const int Zombies = Frame < 600 ? 10 : 100;
			for (int Z = 0; Z < Zombies; ++Z)
			{
				const Value V[] = {Value::OfFloat(Z)};
				Mine.Record(Type, Frame * 16667LL, EntityId(Z + 1), V);
				++Truth[std::size_t(Z)];
				++Total;
				Sum += Z;
			}
			if (Frame % 60 == 0)
			{
				Mine.Drain(Frame * 16667LL);
			}
		}
		const RecorderStats Stats = Mine.Stats();
		const std::shared_ptr<Recording> Read = Open({Mine.Snapshot(1200 * 16667LL)});
		const Node Answer = Query(*Read, "stats count, sum(speed), avg(speed) of move")["result"];
		const double Error = Answer["count_error"].Number();
		Covered += std::fabs(Answer["count"].Number() - Total) <= 2 * Error;
		Bias += (Answer["count"].Number() - Total) / Total / Runs;
		EXPECT_NEAR(Answer["sum(speed)"].Number(), Sum, 0.35 * Sum);
		EXPECT_NEAR(Answer["avg(speed)"].Number(), Sum / Total, 6);
		// The rate stays near its limit: at most the limit plus half of it for each doubling, per second.
		EXPECT(double(Stats.Offered - Stats.Sampled) < 20 * 200 * 2.0);
		const Node ByEntity = Query(*Read, "count move by entity limit 100")["groups"];
		for (std::size_t I = 0; I < ByEntity.Size(); ++I)
		{
			const Node& Group = ByEntity[int(I)];
			const double Wanted = Truth[std::size_t(Group["entity"]["id"].Number()) - 1];
			++Entities;
			EntitiesCovered += std::fabs(Group["count"].Number() - Wanted) <= 2 * Group["count_error"].Number() + 1;
			WorstShare = std::max(WorstShare, Group["count"].Number() / Wanted);
		}
		EXPECT_EQ(ByEntity.Size(), 100u); // nobody is invisible
	}
	std::printf("count within 2 errors in %d of %d runs, for %d of %d entities; bias %.3f%%\n", Covered, Runs, EntitiesCovered, Entities, Bias * 100);
	EXPECT(Covered >= Runs * 85 / 100);
	EXPECT(EntitiesCovered >= Entities * 85 / 100);
	EXPECT_NEAR(Bias, 0, 0.02);
	EXPECT(WorstShare < 3);
}

TEST(QuietTimesAreRecordedCompletely)
{
	Recorder Mine({});
	const TypeId Type = Mine.Register({"shot", {}, Lane::Detail, false, 50});
	for (int I = 0; I < 5000; ++I)
	{
		Mine.Record(Type, I * 200, 0, {}); // one busy second
	}
	for (int I = 0; I < 40; ++I)
	{
		Mine.Record(Type, 30'000'000 + I * 100'000, 0, {});
	}
	const std::shared_ptr<Recording> Read = Open({Mine.Snapshot(40'000'000)});
	const Node Quiet = Query(*Read, "count shot from 30s")["result"];
	EXPECT_EQ(Quiet["count"].Number(), 40);
	EXPECT(Quiet["count_error"].Is == Node::What::Missing);
}

TEST(MemoryIsBoundedAndImportantEventsStayLongest)
{
	RecorderConfig Config;
	Config.DetailMemory = 64 * 1024;
	Config.MainMemory = 64 * 1024;
	Config.ChunkEvents = 500;
	Recorder Mine(Config);
	const TypeId Detail = Mine.Register({"position", {{"at", Kind::Position}}});
	const TypeId Main = Mine.Register({"round", {{"number", Kind::Int}}, Lane::Main});
	Random R{5};
	std::size_t Largest = 0;
	for (int I = 0; I < 200000; ++I)
	{
		const Value At[] = {Value::OfPosition(R.Unit() * 10000, R.Unit() * 10000, 0)};
		Mine.Record(Detail, I * 1000, EntityId(1 + I % 30), At);
		if (I % 2000 == 0)
		{
			const Value Number[] = {Value::OfInt(I / 2000)};
			Mine.Record(Main, I * 1000, 0, Number);
			Mine.Drain(I * 1000);
		}
		if (I % 50000 == 49999)
		{
			Largest = std::max(Largest, Mine.Snapshot(I * 1000).size());
		}
	}
	EXPECT(Largest > 60 * 1024 && Largest < 140 * 1024);
	const std::shared_ptr<Recording> Read = Open({Mine.Snapshot(200'000'000)});
	EXPECT_EQ(Query(*Read, "count round")["result"]["count"].Number(), 100);
	const Node Recent = Query(*Read, "stats count, min(time), max(time) of position")["result"];
	EXPECT_EQ(Recent["max(time)"].Number(), 199.999);
	EXPECT(Recent["min(time)"].Number() > 150);
}

TEST(FolderStaysInItsBudget)
{
	MemoryStorage Folder;
	Folder.Files["holiday.png"] = Bytes(100000);
	Folder.Files["old.detail.0001.bbox"] = Bytes(50000);
	Folder.Files["old.main.0001.bbox"] = Bytes(50000);
	StorageConfig Files;
	Files.Stem = "today";
	Files.MaxTotalBytes = 400'000;
	Files.MaxFileBytes = 40'000;
	RecorderConfig Config;
	Config.ChunkEvents = 500;
	Recorder Mine(Config, &Folder, Files);
	const TypeId Detail = Mine.Register({"position", {{"at", Kind::Position}}});
	const TypeId Main = Mine.Register({"round", {{"number", Kind::Int}}, Lane::Main});
	Random R{5};
	for (int I = 0; I < 200000; ++I)
	{
		const Value At[] = {Value::OfPosition(R.Unit() * 10000, R.Unit() * 10000, 0)};
		Mine.Record(Detail, I * 1000, 1, At);
		if (I % 100 == 0)
		{
			const Value Number[] = {Value::OfInt(I / 100)};
			Mine.Record(Main, I * 1000, 0, Number);
			Mine.Drain(I * 1000);
			EXPECT(Folder.Total() - 100000 <= Files.MaxTotalBytes);
		}
	}
	Mine.Close(200'000'000);
	EXPECT(Folder.Files.contains("holiday.png"));
	EXPECT(!Folder.Files.contains("old.detail.0001.bbox"));
	Folder.Files.erase("holiday.png");
	Folder.Files.erase("old.main.0001.bbox");
	const std::shared_ptr<Recording> Read = Open(Folder);
	EXPECT_EQ(Query(*Read, "count round")["result"]["count"].Number(), 2000); // all of them
	const Node Recent = Query(*Read, "stats min(time), max(time) of position")["result"];
	EXPECT_EQ(Recent["max(time)"].Number(), 199.999);
	EXPECT(Recent["min(time)"].Number() > 100);
}

TEST(RotationDeletesTheRightFiles)
{
	const std::vector<StoredFile> Files = {{"b.detail.0010.bbox", 100, 900}, {"b.detail.0009.bbox", 100, 900}, {"a.main.0001.bbox", 100, 900},
		{"b.main.0001.bbox", 100, 900}, {"c.detail.0001.bbox", 100, 5}, {"c.main.0001.bbox", 100, 900}, {"notes.bbox", 999, 900}, {".main.x.bbox", 9, 900}};
	const std::vector<std::string> Mine = {"c.main.0001.bbox"};
	EXPECT(PlanRotation(Files, 600, Mine).empty());
	EXPECT(PlanRotation(Files, 599, Mine) == std::vector<std::string>({"a.main.0001.bbox"})); // main has more than its half
	EXPECT(PlanRotation(Files, 499, Mine) == std::vector<std::string>({"a.main.0001.bbox", "b.detail.0009.bbox"}));
	EXPECT(PlanRotation(Files, 0, Mine)
		== std::vector<std::string>({"a.main.0001.bbox", "b.main.0001.bbox", "b.detail.0009.bbox", "b.detail.0010.bbox"}));
}

TEST(FailingDiskCostsLittle)
{
	for (const bool bForever : {false, true})
	{
		MemoryStorage Folder;
		RecorderConfig Config;
		Config.ChunkEvents = 50;
		Recorder Mine(Config, &Folder);
		const TypeId Type = Mine.Register({"tick", {{"n", Kind::Int}}, Lane::Main});
		for (int I = 0; I < 2000; ++I)
		{
			const Value V[] = {Value::OfInt(I)};
			Mine.Record(Type, I * 1000, 0, V);
			Mine.Drain(I * 1000);
			if (I == 1000)
			{
				Folder.FailNext = bForever ? 1000000 : 3; // the second failure of a chunk loses it
			}
		}
		const std::shared_ptr<Recording> Memory = Open({Mine.Snapshot(2'000'000)});
		EXPECT_EQ(Query(*Memory, "count tick")["result"]["count"].Number(), 2000);
		Mine.Close(2'000'000);
		EXPECT_EQ(Mine.Stats().bStorageStopped, bForever);
		const std::shared_ptr<Recording> Read = Open(Folder);
		const Node Answer = Query(*Read, "stats count, distinct(n) of tick");
		EXPECT_EQ(Answer["result"]["count"].Number(), bForever ? 1000 : 1950);
		EXPECT_EQ(Answer["result"]["distinct(n)"].Number(), bForever ? 1000 : 1950);
		if (!bForever)
		{
			EXPECT_EQ(Answer["warnings"][0].Text(), std::string("50 tick events of this time are missing: a buffer was full or a file could not be written"));
		}
	}
}

TEST(NamesReachLaterFiles)
{
	MemoryStorage Folder;
	RecorderConfig Config;
	Config.MaxEntities = 100;
	Config.ChunkEvents = 50;
	StorageConfig Files;
	Files.MaxFileBytes = 4000;
	Recorder Mine(Config, &Folder, Files);
	const TypeId Type = Mine.Register({"bite", {{"by", Kind::Entity}}});
	Mine.DefineEntity(1, "Player", "Hero"); // lives through everything
	for (int Z = 2; Z < 3000; ++Z)
	{
		Mine.DefineEntity(EntityId(Z), "Zombie", "Zombie_" + std::to_string(Z));
		const Value V[] = {Value::OfEntity(EntityId(Z))};
		Mine.Record(Type, Z * 1000, 1, V);
		Mine.EndEntity(EntityId(Z));
		Mine.Drain(Z * 1000);
	}
	Mine.Close(3'000'000);
	EXPECT(Folder.Files.size() > 4);
	const std::shared_ptr<Recording> Last = Open({std::prev(Folder.Files.end())->second});
	const Node Event = Query(*Last, "events bite order by time desc limit 1")["events"][0];
	EXPECT_EQ(Event["entity"]["name"].Text(), std::string("Hero"));
	EXPECT_EQ(Event["values"]["by"]["name"].Text(), std::string("Zombie_2999"));
}

TEST(ManyOptionsKeepTheBestAndTheChosen)
{
	Recorder Mine({});
	const TypeId Aim = Mine.Register({"aim", {}, Lane::Detail, true});
	std::vector<std::string> Names;
	std::vector<Option> Options;
	for (int I = 0; I < 200; ++I)
	{
		Names.push_back("target " + std::to_string(I));
	}
	for (int I = 0; I < 200; ++I)
	{
		Options.push_back({Names[std::size_t(I)], I % 10 == 0 ? NAN : double(I * 37 % 200), {}});
	}
	Mine.Decide(Aim, 1000, 1, {}, Options, 5); // scores 185
	Mine.Decide(Aim, 2000, 1, {}, Options, 1); // scores 37, far from the best
	Mine.Decide(Aim, 3000, 1, {}, Options, 10); // has no score
	Mine.Decide(Aim, 4000, 1, {}, Options, -1);
	const std::shared_ptr<Recording> Read = Open({Mine.Snapshot(5000)});
	const Node Events = Query(*Read, "events aim")["events"];
	REQUIRE(Events.Size() == 4u);
	const char* Chosen[] = {"target 5", "target 1", "target 10", nullptr};
	for (std::size_t E = 0; E < 4; ++E)
	{
		EXPECT(!Chosen[E] || Events[E]["choice"].Text() == Chosen[E]);
	}
	const Node Kept = Events[0]["options"];
	REQUIRE(Kept.Size() == MaxOptions);
	std::multiset<double> Scores;
	for (std::size_t I = 0; I < MaxOptions; ++I)
	{
		Scores.insert(Kept[I][1].Number());
	}
	EXPECT_EQ(*Scores.begin(), 165); // of the scores 199, 198, ..., those of every tenth option are missing
	EXPECT_EQ(*Scores.rbegin(), 199);
}

TEST(PlayerNamesNeverReachAFile)
{
	MemoryStorage Folder;
	StorageConfig Files;
	Files.MaxFileBytes = 2000;
	Recorder Mine({}, &Folder, Files);
	const TypeId Say = Mine.Register({"say", {{"text", Kind::Text}}});
	const TypeId Aim = Mine.Register({"aim", {}, Lane::Detail, true});
	const auto Speak = [&](TimeUs Time, std::string_view Text)
	{
		const Value V[] = {Value::OfText(Text)};
		const Option Options[] = {{Text, 1, {}}};
		Mine.Record(Say, Time, 1, V);
		Mine.Decide(Aim, Time, 1, {}, Options, 0);
	};
	const std::string Names[] = {"Zoe", "Zombie"};
	Mine.DefineEntity(1, "Zombie", "Follows Zoe");
	Speak(1, "Zoe joined");
	Mine.HidePlayers(Names); // after the first texts, before the first drain
	for (int I = 2; I < 300; ++I)
	{
		Speak(I * 100'000, I % 2 ? "zoe is down" : "help for ZOE " + std::to_string(I));
		Mine.Drain(I * 100'000);
	}
	const std::string Late[] = {"Maximilian"};
	Speak(30'000'000, "Maximilian joined"); // reaches the open file before anyone says it is a name
	Mine.Drain(30'000'000);
	Mine.Drain(32'000'000);
	const std::string Before = std::prev(Folder.Files.end())->first;
	Mine.HidePlayers(Late);
	for (int I = 330; I < 600; ++I)
	{
		Speak(I * 100'000, "Maximilian joined");
		Speak(I * 100'000, "Maximilian spends " + std::to_string(I));
		Mine.Drain(I * 100'000);
	}
	Mine.Close(60'000'000);
	int After = 0;
	for (const auto& [Name, Data] : Folder.Files)
	{
		const std::string Text = LowerCase(std::string(Data.begin(), Data.end()));
		EXPECT(Text.find("zoe") == Text.npos);
		EXPECT(Name <= Before || Text.find("maximilian") == Text.npos);
		After += Name > Before;
	}
	EXPECT(After > 2);
	const std::shared_ptr<Recording> Read = Open(Folder);
	EXPECT_EQ(Query(*Read, "count say where text = \"<player> is down\"")["result"]["count"].Number(), 149);
	EXPECT_EQ(Query(*Read, "entities for Zombie")["entities"][0]["name"].Text(), std::string("Follows <player>")); // a class is no player
}

TEST(CrashHandlerNeverWaits)
{
	MemoryStorage Folder;
	Recorder Mine({}, &Folder);
	const TypeId Type = Mine.Register({"crash", {}, Lane::Main});
	Mine.Record(Type, 5, 0, {});
	EXPECT(Mine.TryFlush(10));
	const std::shared_ptr<Recording> Read = Open(Folder); // the process ends here, without Close
	REQUIRE(Read);
	EXPECT_EQ(Query(*Read, "count crash")["result"]["count"].Number(), 1);
	EXPECT_EQ(Query(*Read, "info")["recordings"][0]["ended"].Text(), std::string("cut short"));
}
