#include "BlackBoxTestTools.h"
#include "Core/BlackBoxJson.h"

#include <cmath>
#include <filesystem>
#include <fstream>

using namespace blackboxtest;

// Writes recordings, questions and the answers of the C++ core to a folder, and has Tools/check_reader.py
// ask blackbox.py the same.

namespace
{
/** A session with everything a recording can contain, some of it odd. */
void Play(Recorder& Mine, std::uint64_t Seed, int Events, TimeUs Start, const std::string& Session, double ClockRate)
{
	Random R{Seed};
	const TypeId Damage = Mine.Register({"damage", {{"amount", Kind::Float}, {"weapon", Kind::Text}, {"by", Kind::Entity}, {"crit", Kind::Bool}}});
	const TypeId OtherDamage = Mine.Register({"damage", {{"amount", Kind::Int}, {"zone", Kind::Text}}});
	const TypeId Position = Mine.Register({"position", {{"pos", Kind::Position}, {"speed", Kind::Float}}});
	const TypeId Round = Mine.Register({"Round", {{"number", Kind::Int}}, Lane::Main});
	const TypeId Downed = Mine.Register({"downed", {{"hit", Kind::Event}, {"note", Kind::Text}, {"goal", Kind::Position}}, Lane::Main});
	const TypeId Frame = Mine.Register({"frame", {{"ms", Kind::Float}}, Lane::Detail, false, 40});
	const TypeId Act = Mine.Register({"act", {{"distance", Kind::Float}, {"health", Kind::Int}, {"seen", Kind::Bool}, {"target", Kind::Entity}}, Lane::Detail, true});
	const TypeId Pick = Mine.Register({"pick", {{"a", Kind::Float}, {"b", Kind::Float}, {"c", Kind::Bool}}, Lane::Main, true});
	const TypeId Odd = Mine.Register({"odd", {{"whole", Kind::Int}, {"any", Kind::Float}, {"text", Kind::Text}}});
	const char* const Names[] = {"Zombie", "Zombie", "Zombie", "Player", "Bär \"Bruno\"", "Tür\\\n"};
	for (EntityId E = 1; E <= 40; ++E)
	{
		if (E != 13)
		{
			Mine.DefineEntity(E, Names[E % 6], std::string(Names[E % 6]) + "_" + std::to_string(E));
		}
	}
	const char* const Weapons[] = {"Knife", "ray gun", "僵尸", "", "knife", "\xFF broken", "Ärger"};
	EventId Last = 0, LastHit = 0;
	std::vector<double> X(41);
	double Real = double(Start);
	std::int64_t Number = 0;
	for (int I = 0; I < Events; ++I)
	{
		Real += double(R.Below(30000));
		const TimeUs Time = TimeUs((Real - double(Start)) * ClockRate);
		const EntityId Who = EntityId(1 + R.Below(40));
		const EventId Cause = R.Chance(0.2) ? Last : 0;
		if (I % 200 == 0 && !Session.empty())
		{
			Mine.Sync(Time, Session, TimeUs(Real - 20000 - R.Unit() * 30000), 40 + R.Unit() * 20);
			Mine.SameAs(Time, Who, Session, 1 + (Who + Seed) % 30);
		}
		switch (I % 700 == 0 ? 90 : R.Below(20))
		{
		case 90:
		{
			const Value V[] = {Value::OfInt(++Number)};
			Mine.Record(Round, Time, 0, V);
			break;
		}
		case 0: case 1: case 2: case 3:
		{
			const Value V[] = {Value::OfFloat(I > Events / 2 ? R.Unit() * 80 : double(R.Below(300)) / 10), Value::OfText(Weapons[R.Below(7)]),
				R.Chance(0.2) ? Value() : Value::OfEntity(EntityId(1 + R.Below(40))), Value::OfBool(R.Chance(0.3))};
			Last = LastHit = Mine.Record(Damage, Time, Who, V, Cause);
			break;
		}
		case 4:
		{
			const Value V[] = {Value::OfInt(R.Below(50)), Value::OfText("legs")};
			Last = Mine.Record(OtherDamage, Time, Who, V, Cause);
			break;
		}
		case 5: case 6: case 7: case 8: case 9:
		{
			X[Who] += Who == 7 ? 0 : R.Unit() * 40;
			const Value V[] = {Value::OfPosition(X[Who], double(Who) * -100, 3.14159), Value::OfFloat(Who == 7 ? 0 : 100 + R.Unit())};
			Mine.Record(Position, Time, Who, V);
			break;
		}
		case 10:
		{
			const Value V[] = {Value::OfEvent(LastHit), Value::OfText(R.Chance(0.5) ? "bleeding\tout" : ""),
				Value::OfPosition(R.Unit() * 1000, 0, 0)};
			Last = Mine.Record(Downed, Time, Who, V, LastHit);
			break;
		}
		case 11: case 12: case 13:
		{
			const Value V[] = {Value::OfFloat(16 + R.Noise() * (I > Events / 3 ? 4 : 1))};
			Mine.Record(Frame, Time, 0, V);
			break;
		}
		case 14: case 15: case 16: case 17:
		{
			const double Distance = R.Unit() * 1000, Health = double(R.Below(100));
			const bool bSeen = R.Chance(0.5);
			const Value V[] = {Value::OfFloat(Distance), Value::OfInt(std::int64_t(Health)), Value::OfBool(bSeen), R.Chance(0.3) ? Value() : Value::OfEntity(4)};
			const double S[] = {1 / (1 + std::exp((Distance - 500) / 200)) + (bSeen ? 0.3 : 0), 0.4 + 0.0001 * Distance, 0.7 - 0.006 * Health};
			const Option Options[] = {{"cover", S[0], {}}, {"cover", S[1], {}}, {"flee", S[2], {}}, {"dance", std::nan(""), {}}};
			const int Best = S[0] >= S[1] && S[0] >= S[2] ? 0 : S[1] >= S[2] ? 1 : 2;
			Last = Mine.Decide(Act, Time, Who, V, Options, R.Chance(0.02) ? -1 : R.Chance(0.02) ? 3 : Best, Cause);
			break;
		}
		case 18:
		{
			const double A = R.Unit() * 10, B = R.Unit() * 10;
			const bool bC = R.Chance(0.5);
			const Value V[] = {Value::OfFloat(A), Value::OfFloat(B), Value::OfBool(bC)};
			const double W[] = {1, -0.5, 2}, U[] = {0.25, 0.75, 0};
			const Option Options[] = {{"left", A - B / 2 + 2 * bC, W}, {"right", A / 4 + 0.75 * B, U}};
			Last = Mine.Decide(Pick, Time, Who, V, Options, Options[0].Score > Options[1].Score ? 0 : 1);
			break;
		}
		default:
		{
			const Value V[] = {Value::OfInt(std::int64_t(R.Next())), Value::OfFloat(std::ldexp(R.Unit() - 0.5, int(R.Below(600)) - 300)),
				Value::OfText(std::string_view("xx").substr(std::size_t(R.Below(3))))};
			Mine.Record(Odd, Time, R.Chance(0.5) ? 0 : Who, V, R.Chance(0.1) ? 999999999 : 0);
			break;
		}
		}
		if (I % 40 == 0)
		{
			Mine.Drain(Time);
		}
	}
}

/** A file with these chunks after its description, all of them with good checksums. */
Bytes MakeFile(const Notes& Info, const std::vector<std::pair<ChunkHeader, Bytes>>& Chunks)
{
	Bytes File(FileMagic.begin(), FileMagic.end());
	WriteInfo(File, Info);
	for (const auto& [Header, Payload] : Chunks)
	{
		WriteChunk(File, Header, Payload);
	}
	return File;
}

/** Files that no recorder writes, but that someone may still be given. */
std::vector<std::pair<std::string, Bytes>> HostileFiles()
{
	std::vector<std::pair<std::string, Bytes>> Result;
	const std::string Long(5000, '9');
	for (const std::string& Started : {Long, std::string("-5"), std::string("12x"), std::string("soon"), std::string("99999999999999999")})
	{
		Result.emplace_back("odd start", MakeFile({{"recording", Long}, {"role", "server\n"}, {"started_utc_ms", Started}}, {}));
	}
	for (const std::size_t Types : {MaxTypes - 1, MaxTypes + 1, std::size_t(20'000)})
	{
		Directory Contents;
		Bytes Events;
		ByteWriter Out(Events);
		for (std::size_t T = 0; T < Types; ++T)
		{
			Contents.Types.push_back({TypeId(T + 1), 1, 1, 0, {Kind::Int, Kind::Text}});
			Out.U8(std::uint8_t(SameEntity | std::min<std::size_t>(T, 15) << 4));
			if (T >= 15)
			{
				Out.Varint(T);
			}
			Out.Varint(1000);
			Out.Signed(T > 0);
			Out.Signed(std::int64_t(T) * 3);
			Out.Varint(0);
			Out.Text("note");
		}
		Contents.FirstId = 1;
		Contents.LastId = Types;
		Bytes Payload;
		WriteDirectory(Payload, Contents);
		ChunkHeader Header;
		Header.Type = ChunkKind::Events;
		Header.DirectoryBytes = std::uint32_t(Payload.size());
		Header.Events = std::uint32_t(Types);
		Header.Last = TimeUs(Types) * 1000;
		Payload.insert(Payload.end(), Events.begin(), Events.end());
		Result.emplace_back(std::to_string(Types) + " types", MakeFile({{"recording", "1"}}, {{Header, Payload}}));
		Header.Events = 0xFFFFFFFF;
		Result.emplace_back("four billion events", MakeFile({{"recording", "1"}}, {{Header, Payload}}));
	}
	Bytes Counts;
	for (int I = 0; I < 9; ++I)
	{
		Counts.push_back(0xFF);
	}
	Counts.push_back(1); // the largest number there is, as the count of whatever is read first
	for (const ChunkKind Is : {ChunkKind::Definitions, ChunkKind::Events, ChunkKind::Index, ChunkKind::Info})
	{
		ChunkHeader Header;
		Header.Type = Is;
		Header.DirectoryBytes = Is == ChunkKind::Events ? std::uint32_t(Counts.size()) : 0;
		Header.Events = 7;
		Bytes Zero = Counts;
		Zero.insert(Zero.begin(), 0);
		Result.emplace_back("huge counts", MakeFile({{"recording", "1"}}, {{Header, Counts}, {Header, Zero}}));
	}
	return Result;
}

std::string Repeat(std::string_view Text, std::int64_t Times)
{
	std::string Result;
	for (; Times > 0; --Times)
	{
		Result += Text;
	}
	return Result;
}

/** Questions of every kind, many of them wrong. */
std::string AnyQuestion(Random& R)
{
	const auto Pick = [&](std::initializer_list<std::string> From) { return From.begin()[R.Below(std::int64_t(From.size()))]; };
	const auto Number = [&](std::int64_t Limit) { return std::to_string(R.Below(Limit)); };
	const auto Types = [&] { return Pick({"*", "damage", "damage, position", "DAMAGE", "act", "pick", "* except frame", "* except damage, odd", "important", "round", "downed", "frame", "odd", "damge"}); };
	const auto Term = [&]
	{
		return Pick({"amount > 20", "amount <= 12.5", "weapon = 'knife'", "weapon != 'Knife'", "weapon ~ 'n'", "weapon in ('ärger', 'RAY GUN', '')", "crit", "not crit",
			"by = 7", "by = 'Zombie_7'", "by.kind = 'player'", "by.name ~ '1'", "has(by)", "entity = 5", "entity.name ~ '_1'", "entity != 'Player_3'", "kind = 'zombie'",
			"pos.x > 100", "pos.y < -1000", "speed = 0", "distance < 300", "seen and health > 50", "choice = 'flee'", "score > 0.5", "margin < 0.1",
			"runner_up = 'cover'", "cause = 0", "has(cause)", "weight > 1", "type ~ 'a'", "last(round.number) = 2", "last(Round.number) >= 1", "own(damage.amount) > 10",
			"last(damage.by.kind) = 'zombie'", "whole > 0", "any < 0", "text = 'x'", "time > 30", "id = #55", "source = 'server'", "hit = #60", "amuont > 3", "weapon > 5", "amount"});
	};
	const auto Clauses = [&]
	{
		std::string Result;
		if (R.Chance(0.5))
		{
			Result += " where " + Term();
			while (R.Chance(0.4))
			{
				Result += Pick({" and ", " or ", " and not "}) + (R.Chance(0.3) ? "(" + Term() + " or " + Term() + ")" : Term());
			}
		}
		Result += R.Chance(0.25) ? " for " + Pick({"zombie", "7", "zombie 7", "\"Player_9\"", "player", "13", "#2/7", "same 7", "same 1/9", "same 2/5", "zom 7", "ayer", "'Bär \"Bruno\"'", "zombi", "99"}) : "";
		Result += R.Chance(0.2) ? " from " + Number(60) + "s" : "";
		Result += R.Chance(0.2) ? " to 1:" + std::to_string(10 + R.Below(50)) : "";
		Result += R.Chance(0.15) ? " last " + Number(40) + ".5s" : "";
		Result += R.Chance(0.2) ? " within " + Number(3000) + "ms " + Pick({"before", "after", "around"}) + " "
			+ Pick({"(downed)", "(damage where amount > 60)", "last round", "first downed", "#200", "(round)"}) + Pick({"", "", " same entity"}) : "";
		return Result;
	};
	switch (R.Below(16))
	{
	case 0: case 1: case 2:
		return "events " + Types() + Clauses() + Pick({"", " order by amount", " order by time desc", " order by entity", " order by weapon desc", " order by margin"}) + Pick({"", " limit 3", " limit 200"});
	case 3: case 4: case 5: case 6: case 7:
	{
		std::string Question = "stats count";
		for (std::int64_t N = R.Below(4); N > 0; --N)
		{
			Question += ", " + Pick({"sum", "avg", "min", "max", "median", "p95", "p5", "distinct"}) + "(" + Pick({"amount", "speed", "time", "weapon", "entity", "margin", "health", "pos.x", "ms", "own(damage.amount)", "crit"}) + ")";
		}
		Question += " of " + Types() + Clauses();
		if (R.Chance(0.6))
		{
			Question += " by " + Pick({"weapon", "entity", "kind", "type", "last(round.number)", "bucket(10s)", "crit", "by.kind", "choice", "own(downed.note)", "source", "amount"});
			Question += R.Chance(0.3) ? ", " + Pick({"type", "bucket(1m)", "entity.kind"}) : "";
			Question += Pick({"", " order by count desc", " order by count", " order by type", " limit 5"});
		}
		return Question;
	}
	case 8: return "why " + Pick({"7", "2/9", "#2/9", "same 2/9", "2/9b", "2/", "zombie 7", "12", "player 3", "13", "zombie", "99", "\"Player_9\""}) + (R.Chance(0.6) ? " at " + Number(90) : "");
	case 9: case 10:
		return "explain " + Pick({"last act", "first act", "last pick", "first pick where margin > 2", "last act where seen", "last act for 7", "last damage", "last act to 40s", "act", "#77"});
	case 11: return "trace " + Pick({"last downed", "first damage", "last act", "first odd where has(cause)", "#" + Number(4000), "last damage where has(cause)"});
	case 12: return "outliers" + Pick({"", " position", " act", " for zombie", " *"}) + Pick({"", " from 10s", " limit 2"});
	case 13: return "changes" + Pick({"", " frame", " damage", " damage, frame", " where amount > 10"}) + Pick({"", " to 1:00", " limit 1"});
	case 14: return "compare" + Pick({"", " damage", " frame last 60s", " * for zombie", " for 7", " damge"});
	default: return Pick({"info", "types", "entities", "entities for zombie limit 4", "entities limit 200", "entities for same 2/8", "count *", "count damage by weapon", "events", "évents *", "events damage wher x", "count ü",
		"stats sum(any), avg(any), max(any) of odd", "events *", "events * limit 1000",
		"events * where " + Repeat("(", 3000), "count act where " + Repeat("not ", R.Below(80)) + "seen", "count act where " + Repeat("not ", 4000) + "seen",
		"events damage within 1s before " + Repeat("(damage within 1s before ", 1 + R.Below(40)) + "last round" + Repeat(")", 40), "count " + Repeat("damage, ", 900) + "round"});
	}
}
}

TEST(CommandLineReaderGivesTheSameAnswers)
{
	std::error_code Error;
	const std::filesystem::path Folder = std::filesystem::temp_directory_path(Error)
		/ ("blackbox-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	REQUIRE(std::filesystem::create_directories(Folder, Error));
	int FileNumber = 0;
	const auto Names = [&](const std::vector<Bytes>& Files)
	{
		Json List;
		List.Open('[');
		for (const Bytes& File : Files)
		{
			const std::string Name = std::to_string(++FileNumber) + ".bbox";
			std::ofstream(Folder / Name, std::ios::binary).write(reinterpret_cast<const char*>(File.data()), std::streamsize(File.size()));
			List.String(Name);
		}
		List.Close(']');
		return List.Text;
	};
	std::ofstream Cases(Folder / "cases.jsonl", std::ios::binary);
	Random R{2024};
	int Asked = 0;
	const auto Add = [&](const std::string& Name, const std::vector<Bytes>& Files, const std::vector<Bytes>& Others, int Questions)
	{
		const std::shared_ptr<Recording> Read = Open(Files), Other = Others.empty() ? nullptr : Open(Others);
		Json Case;
		Case.Open('{').Key("name").String(Name).Key("files").Raw(Names(Files)).Key("with").Raw(Names(Others)).Key("asked").Open('[');
		for (int Q = 0; Q < Questions; ++Q)
		{
			const std::string Question = Q == 0 ? "info" : Q == 1 ? "types" : AnyQuestion(R);
			Case.Open('[').String(Question).Raw(Ask(*Read, Question, Other.get())).Close(']');
			++Asked;
		}
		Cases << Case.Close(']').Close('}').Text << '\n';
	};

	const int Events = bSlowBuild ? 1000 : 2000, Questions = bSlowBuild ? 40 : 150;
	const auto Record = [&](std::uint64_t Seed, const char* Role, TimeUs Start, const std::string& Session, double Rate, bool bClose)
	{
		RecorderConfig Config;
		Config.Recording = Seed;
		Config.Role = Role;
		Config.App = "Test \"game\" 1.0";
		Config.StartedUtcMs = 1'700'000'000'000 + Start / 1000 + std::int64_t(Seed) * 777;
		Config.ChunkEvents = std::uint32_t(100 + Seed * 60);
		Config.MaxStringBytes = Seed % 2 ? 1 << 20 : 1500;
		StorageConfig Files;
		Files.MaxFileBytes = 40000;
		MemoryStorage Written;
		Recorder Mine(Config, &Written, Files);
		Play(Mine, Seed, Events, Start, Session, Rate);
		if (bClose)
		{
			Mine.Close(std::int64_t(1) << 40);
		}
		std::vector<Bytes> Result;
		for (const auto& [Name, Data] : Written.Files)
		{
			Result.push_back(Data);
		}
		return Result;
	};
	const std::vector<Bytes> Plain = Record(1, "standalone", 0, "", 1, true), Unfinished = Record(2, "server", 0, "match", 1, false);
	const std::vector<Bytes> Client = Record(3, "client", 9'000'000, "match", 1.0001, true), Stranger = Record(4, "client", 5'000'000, "", 1, true);
	Add("plain", Plain, Unfinished, Questions);
	Add("unfinished", Unfinished, {}, Questions);
	std::vector<Bytes> Together = Unfinished;
	Together.insert(Together.end(), Client.begin(), Client.end());
	Add("server and client", Together, Plain, Questions);
	Together.insert(Together.end(), Stranger.begin(), Stranger.end());
	Together.push_back(Plain[0]);
	Together.push_back(Plain[0]);
	Together.push_back({1, 2, 3});
	Add("everything", Together, {}, Questions / 4);
	for (int Try = 0; Try < (bSlowBuild ? 4 : 12); ++Try)
	{
		std::vector<Bytes> Damaged = Try % 2 ? Unfinished : Client;
		for (Bytes& File : Damaged)
		{
			for (std::int64_t Hits = R.Below(4); Hits > 0; --Hits)
			{
				File[std::size_t(R.Below(std::int64_t(File.size())))] ^= std::uint8_t(1 + R.Below(255));
			}
			if (R.Chance(0.3))
			{
				File.resize(std::size_t(R.Below(std::int64_t(File.size()))));
			}
		}
		if (Open(Damaged))
		{
			Add("damaged " + std::to_string(Try), Damaged, Client, 20);
		}
	}
	for (int Try = 0; Try < (bSlowBuild ? 5 : 40); ++Try)
	{
		std::vector<Bytes> Forged = Try % 2 ? Unfinished : Client;
		for (Bytes& File : Forged)
		{
			ForgeContents(File, R);
		}
		Add("forged " + std::to_string(Try), Forged, {}, 8);
	}
	for (const auto& [Name, File] : HostileFiles())
	{
		Add(Name, {File}, Plain, 5);
	}
	Cases.close();
	const std::filesystem::path Script = std::filesystem::path(__FILE__).parent_path().parent_path() / "Tools" / "check_reader.py";
#if defined(_WIN32)
	const std::string Python = "python";
#else
	const std::string Python = "python3";
#endif
	std::fflush(stdout);
	const int Result = std::system((Python + " -B \"" + Script.string() + "\" \"" + Folder.string() + "\"").c_str());
	EXPECT_EQ(Result, 0);
	EXPECT(Asked > 150);
	if (Result == 0)
	{
		std::filesystem::remove_all(Folder, Error);
	}
	else
	{
		std::printf("left the files in %s\n", Folder.string().c_str());
	}
}
