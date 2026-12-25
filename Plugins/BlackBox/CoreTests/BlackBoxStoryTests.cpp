#include "BlackBoxTestTools.h"

#include "Core/BlackBoxMotion.h"

#include <algorithm>
#include <cmath>
#include <functional>

using namespace blackboxtest;

// The questions the recorder exists for, asked about small made-up games.

TEST(WhyDidZombie41Stop)
{
	Recorder Mine({});
	const TypeId Position = Mine.Register({"position", {{"pos", Kind::Position}, {"speed", Kind::Float}}});
	const TypeId Barrier = Mine.Register({"barrier_closed", {{"by", Kind::Entity}}, Lane::Main});
	const TypeId Path = Mine.Register({"path_failed", {{"reason", Kind::Text}}, Lane::Main});
	const TypeId Move = Mine.Register({"zombie_move", {{"distance", Kind::Float}, {"path_ok", Kind::Bool}}, Lane::Detail, true});
	Mine.DefineEntity(1, "Player", "Hero");
	for (EntityId Z = 40; Z < 50; ++Z)
	{
		Mine.DefineEntity(Z, "Zombie", "Zombie_" + std::to_string(Z));
	}
	const TimeUs Stop = 745'000'000; // 12:25
	const Value By[] = {Value::OfEntity(1)};
	EventId Closed = 0, Failed = 0;
	for (TimeUs T = 700'000'000; T < 760'000'000; T += 500'000)
	{
		if (T == Stop)
		{
			Closed = Mine.Record(Barrier, T - 100'000, 70, By);
			const Value Reason[] = {Value::OfText("no way around the barrier")};
			Failed = Mine.Record(Path, T - 50'000, 41, Reason, Closed);
		}
		for (EntityId Z = 40; Z < 50; ++Z)
		{
			const bool bStuck = Z == 41 && T >= Stop;
			const double Along = double((bStuck ? Stop : T) - 700'000'000) / 1e6 * 150;
			const Value At[] = {Value::OfPosition(Along, double(Z) * 100, 0), Value::OfFloat(bStuck ? 0 : 150)};
			Mine.Record(Position, T, Z, At);
			const double Distance = 9000 - Along;
			const Value Inputs[] = {Value::OfFloat(Distance), Value::OfBool(!bStuck)};
			const double ChaseWeights[] = {-0.0001, 1}, WaitWeights[] = {0, 0};
			const Option Options[] = {{"chase", (bStuck ? 0 : 1) - Distance * 0.0001, ChaseWeights}, {"wait", -0.2, WaitWeights}};
			Mine.Decide(Move, T + 10, Z, Inputs, Options, Options[0].Score > Options[1].Score ? 0 : 1, bStuck ? Failed : 0);
		}
		Mine.Drain(T);
	}
	const std::shared_ptr<Recording> Read = Open({Mine.Snapshot(760'000'000)});
	const Node Why = Query(*Read, "why zombie 41 at 12:30");
	REQUIRE(Why["ok"].True());
	EXPECT_EQ(Why["entity"]["name"].Text(), std::string("Zombie_41"));
	EXPECT_EQ(Why["motion"]["still_since"].Text(), std::string("12:25.000"));
	EXPECT_NEAR(Why["motion"]["speed_before"].Number(), 150, 1);
	const Node Decision = Why["last_decision"];
	EXPECT_EQ(Decision["decision"]["choice"].Text(), std::string("wait"));
	EXPECT_EQ(Decision["would_flip"][0]["becomes"].Text(), std::string("chase"));
	bool bPathNamed = false;
	for (int I = 0; I < 2; ++I)
	{
		bPathNamed |= Decision["would_flip"][I]["input"].Text() == "path_ok" && Decision["would_flip"][I]["flips_at"].True();
	}
	EXPECT(bPathNamed);
	const Node Causes = Why["last_cause"]["causes"];
	REQUIRE(Causes.Size() == 3);
	EXPECT_EQ(Causes[0]["type"].Text(), std::string("barrier_closed"));
	EXPECT_EQ(Causes[0]["values"]["by"]["name"].Text(), std::string("Hero"));
	EXPECT_EQ(Causes[1]["values"]["reason"].Text(), std::string("no way around the barrier"));

	const Node Trace = Query(*Read, "trace first barrier_closed");
	EXPECT_EQ(Trace["effects_total"].Number(), 31); // the failed path and 30 decisions to wait
	EXPECT_EQ(Trace["effects"][0]["steps"].Number(), 1);
	EXPECT_EQ(Trace["effects"][1]["steps"].Number(), 2);
	EXPECT(Closed != 0);

	// Nobody told the recorder that 41 is special: its peers do.
	const Node Outliers = Query(*Read, "outliers for zombie");
	EXPECT_EQ(Outliers["compared"]["Zombie"].Number(), 10);
	REQUIRE(Outliers["outliers"].Size() > 0);
	for (std::size_t I = 0; I < Outliers["outliers"].Size(); ++I)
	{
		EXPECT_EQ(Outliers["outliers"][int(I)]["entity"]["id"].Number(), 41);
	}
}

TEST(StandingStillIsSeenAlthoughItIsHardlyWritten)
{
	// Exactly what the game records without any help: positions twice a second, filtered.
	Recorder Mine({});
	const TypeId Position = Mine.Register({"position", {{"position", Kind::Position}, {"speed", Kind::Float}}});
	const TypeId Plan = Mine.Register({"plan", {{"goal", Kind::Position}}, Lane::Main});
	std::map<EntityId, MotionFilter> Filters;
	std::map<EntityId, int> Written;
	for (TimeUs T = 0; T <= 60'000'000; T += 500'000)
	{
		for (EntityId Z = 40; Z < 50; ++Z)
		{
			Mine.DefineEntity(Z, "Zombie", "Zombie_" + std::to_string(Z));
			const bool bStuck = Z == 41 && T >= 30'000'000;
			const double Along = double(bStuck ? 30'000'000 : T) / 1e6 * 150;
			if (Filters[Z].Keep(T, Along, double(Z) * 100, 0))
			{
				const Value At[] = {Value::OfPosition(Along, double(Z) * 100, 0), Value::OfFloat(bStuck ? 0 : 150)};
				Mine.Record(Position, T, Z, At);
				++Written[Z];
			}
			const Value Goal[] = {Value::OfPosition(double(T) / 1000, 0, 0)}; // where it wants to be is not where it is
			Mine.Record(Plan, T, Z, Goal);
		}
		Mine.Drain(T);
	}
	EXPECT(Written[41] < 61 + 10);
	EXPECT_EQ(Written[42], 121);
	const std::shared_ptr<Recording> Read = Open({Mine.Snapshot(60'000'000)});
	const Node Motion = Query(*Read, "why zombie 41")["motion"];
	EXPECT_EQ(Motion["still_since"].Text(), std::string("0:30.000"));
	EXPECT(Motion["still_for_s"].Number() >= 25);
	EXPECT_NEAR(Motion["speed_before"].Number(), 150, 1);
	EXPECT_EQ(Query(*Read, "why zombie 42")["motion"]["still_for_s"].Number(), 0);
	const Node Outlier = Query(*Read, "outliers position for zombie")["outliers"][0];
	EXPECT_EQ(Outlier["entity"]["id"].Number(), 41);
	bool bStop = false;
	const Node All = Query(*Read, "outliers position for zombie")["outliers"];
	for (std::size_t I = 0; I < All.Size(); ++I)
	{
		bStop |= All[int(I)]["metric"].Text() == "longest stop of position.position" && All[int(I)]["value"].Number() >= 25;
	}
	EXPECT(bStop);
}

TEST(SlowThingsAreFollowed)
{
	// 0.6 cm between samples, which is less than counts as moving; it still arrives.
	MotionFilter Filter;
	double Last = 0, Worst = 0;
	int Written = 0;
	for (int I = 0; I <= 1000; ++I)
	{
		const double X = 1000 + I * 0.6;
		if (Filter.Keep(I * 500'000, X, 0, 0))
		{
			Last = X;
			++Written;
		}
		Worst = std::max(Worst, std::fabs(X - Last));
	}
	EXPECT(Worst < 1);
	EXPECT(Written > 400);
	// The first sample at rest is written at once, so that short stops show as well.
	MotionFilter Stops;
	const double Path[] = {0, 75, 75, 75, 150};
	std::string Which;
	for (int I = 0; I < 5; ++I)
	{
		Which += Stops.Keep(I * 500'000, Path[I], 0, 0) ? 'w' : '-';
	}
	EXPECT_EQ(Which, std::string("www-w"));
	// The first position is written even at the world's origin, and one that rests is written every few seconds.
	MotionFilter Rests;
	int Kept = 0;
	for (int I = 0; I < 600; ++I)
	{
		Kept += Rests.Keep(I * 500'000, 0, 0, 0);
		EXPECT(I > 0 || Kept == 1);
	}
	EXPECT(Kept >= 55 && Kept <= 65);
}

TEST(WhichRoundHadTheMostDowns)
{
	Recorder Mine({});
	const TypeId Round = Mine.Register({"round_start", {{"number", Kind::Int}}, Lane::Main});
	const TypeId Downed = Mine.Register({"downed", {}, Lane::Main});
	const TypeId Damage = Mine.Register({"damage", {{"amount", Kind::Float}}});
	const int Downs[] = {0, 1, 0, 4, 2};
	for (int N = 1; N <= 5; ++N)
	{
		const Value Number[] = {Value::OfInt(N)};
		Mine.Record(Round, N * 60'000'000, 0, Number);
		for (int D = 0; D < Downs[N - 1]; ++D)
		{
			const TimeUs At = N * 60'000'000 + (D + 1) * 9'000'000;
			for (EntityId Player = 1; Player <= 2; ++Player)
			{
				const Value Amount[] = {Value::OfFloat(double(Player) * 10)};
				Mine.Record(Damage, At - 1'000'000, Player, Amount);
			}
			Mine.Record(Downed, At, 1, {});
		}
		Mine.Drain(N * 60'000'000);
	}
	const std::shared_ptr<Recording> Read = Open({Mine.Snapshot(400'000'000)});
	const Node Best = Query(*Read, "count downed by last(round_start.number) order by count desc limit 1")["groups"][0];
	EXPECT_EQ(Best["last(round_start.number)"].Number(), 4);
	EXPECT_EQ(Best["count"].Number(), 4);
	// What hurt the player who went down, and nobody else, in the seconds before.
	const Node Hurt = Query(*Read, "stats count, sum(amount) of damage within 2s before (downed) same entity")["result"];
	EXPECT_EQ(Hurt["count"].Number(), 7);
	EXPECT_EQ(Hurt["sum(amount)"].Number(), 70);
}

TEST(TheLastTenSecondsBeforeTheCrash)
{
	MemoryStorage Folder;
	Recorder Mine({}, &Folder);
	const TypeId Frame = Mine.Register({"frame", {{"ms", Kind::Float}}});
	const TypeId Error = Mine.Register({"log_error", {{"text", Kind::Text}}, Lane::Main});
	for (int I = 0; I < 6000; ++I)
	{
		const Value Ms[] = {Value::OfFloat(I < 5700 ? 16.7 : 90)};
		Mine.Record(Frame, I * 16'700, 0, Ms);
		if (I == 5800)
		{
			const Value Text[] = {Value::OfText("Out of memory loading C:\\Users\\Someone\\big.uasset")};
			Mine.Record(Error, I * 16'700, 0, Text);
		}
		if (I % 15 == 0)
		{
			Mine.Drain(I * 16'700);
		}
	}
	// No Close: the process is gone.
	const std::shared_ptr<Recording> Read = Open(Folder);
	EXPECT_EQ(Query(*Read, "info")["recordings"][0]["ended"].Text(), std::string("cut short"));
	const Node Events = Query(*Read, "events * except frame last 10s");
	EXPECT_EQ(Events["events"][0]["values"]["text"].Text(), std::string("Out of memory loading C:\\Users\\<user>\\big.uasset"));
	EXPECT(Query(*Read, "count frame")["result"]["count"].Number() > 5900); // less than two seconds are lost
	const Node Changes = Query(*Read, "changes frame")["changes"];
	REQUIRE(Changes.Size() > 0);
	EXPECT_EQ(Changes[0]["what"].Text(), std::string("avg frame.ms"));
	EXPECT(Changes[0]["at"].Text() >= "1:33" && Changes[0]["at"].Text() < "1:37"); // it began at 1:35.2
}

TEST(CauseChainsSurviveLoopsAndGaps)
{
	Recorder Mine({});
	const TypeId Type = Mine.Register({"step", {}});
	const EventId A = Mine.Record(Type, 1, 0, {}, 2); // caused by the next one, which it cannot be
	const EventId B = Mine.Record(Type, 2, 0, {}, A);
	const EventId C = Mine.Record(Type, 3, 0, {}, 777777);
	EventId Last = Mine.Record(Type, 4, 0, {}, Mine.Record(Type, 4, 0, {}));
	for (int I = 0; I < 300; ++I)
	{
		Last = Mine.Record(Type, 5 + I, 0, {}, Last);
	}
	const std::shared_ptr<Recording> Read = Open({Mine.Snapshot(0)});
	const auto Trace = [&](EventId Id) { return Query(*Read, "trace #" + std::to_string(Id)); };
	EXPECT_EQ(Trace(B)["causes"].Size(), 2u);
	EXPECT_EQ(Trace(B)["effects_total"].Number(), 0);
	EXPECT_EQ(Trace(A)["effects_total"].Number(), 1);
	EXPECT_EQ(Trace(C)["earlier_cause"]["id"].Number(), 777777);
	EXPECT_EQ(Trace(Last)["causes"].Size(), 100u);
	EXPECT_EQ(Trace(Last)["causes"][99]["id"].Number(), double(Last));
	EXPECT_EQ(Query(*Read, "trace #4")["effects_total"].Number(), 301);
}

namespace
{
/** A typical utility AI. The recorder is never told how it works. */
struct ZombieBrain
{
	double Distance, Health, Allies;
	bool bSeen;

	std::vector<double> Scores() const
	{
		const double Close = 1 / (1 + std::exp((Distance - 600) / 150)); // nothing linear about it
		return {0.9 * Close + (bSeen ? 0.2 : 0), 0.35 + 0.0002 * Distance, 0.8 - 0.008 * Health - 0.05 * Allies};
	}
	int Best() const
	{
		const std::vector<double> S = Scores();
		return int(std::max_element(S.begin(), S.end()) - S.begin());
	}
};
}

TEST(LearnedFlipPointsAreTrue)
{
	Random R{21};
	Recorder Mine({});
	const TypeId Type = Mine.Register({"zombie_act", {{"distance", Kind::Float}, {"health", Kind::Float}, {"allies", Kind::Int}, {"seen", Kind::Bool}, {"target", Kind::Entity}},
		Lane::Detail, true});
	std::vector<std::pair<EventId, ZombieBrain>> Asked;
	for (int I = 0; I < 2000; ++I)
	{
		const ZombieBrain Brain{R.Unit() * 1500, R.Unit() * 100, double(R.Below(6)), R.Chance(0.5)};
		const Value Inputs[] = {Value::OfFloat(Brain.Distance), Value::OfFloat(Brain.Health), Value::OfInt(std::int64_t(Brain.Allies)), Value::OfBool(Brain.bSeen),
			Value::OfEntity(EntityId(1 + R.Below(4)))};
		const std::vector<double> S = Brain.Scores();
		const Option Options[] = {{"attack", S[0], {}}, {"wander", S[1], {}}, {"flee", S[2], {}}, {"dance", std::nan(""), {}}};
		Asked.emplace_back(Mine.Decide(Type, I * 10'000, 1, Inputs, Options, Brain.Best()), Brain);
		Mine.Drain(I * 10'000);
	}
	const std::shared_ptr<Recording> Read = Open({Mine.Snapshot(0)});
	const char* const Names[] = {"attack", "wander", "flee"};
	int Claims = 0, True = 0, Possible = 0, Found = 0;
	for (int I = 0; I < (bSlowBuild ? 4 : 40); ++I)
	{
		const auto& [Id, Brain] = Asked[std::size_t(R.Below(std::int64_t(Asked.size())))];
		const Node Answer = Query(*Read, "explain #" + std::to_string(Id));
		REQUIRE(Answer["ok"].True());
		EXPECT_EQ(Answer["decision"]["choice"].Text(), std::string(Names[Brain.Best()]));
		bool bDistanceClaimed = false;
		for (std::size_t F = 0; F < Answer["would_flip"].Size(); ++F)
		{
			const Node Flip = Answer["would_flip"][int(F)];
			const std::string Input = Flip["input"].Text();
			const double Now = Input == "distance" ? Brain.Distance : Input == "health" ? Brain.Health : Brain.Allies;
			const double Then = Flip["flips_at"].Number();
			bDistanceClaimed |= Input == "distance";
			// Ask the real brain just before and just after the claimed point. Five percent of the usual range is allowed.
			const double Slack = 0.05 * (Input == "distance" ? 1500 : Input == "health" ? 100 : 6) * (Then > Now ? 1 : -1);
			const auto With = [&](double V)
			{
				ZombieBrain Other = Brain;
				(Input == "distance" ? Other.Distance : Input == "health" ? Other.Health : Other.Allies) = V;
				Other.bSeen = Input == "seen" ? V != 0 : Brain.bSeen;
				return Other.Best();
			};
			const bool bBool = Input == "seen";
			const bool bTrue = bBool ? With(Then) != Brain.Best()
				: With(Then + Slack) != Brain.Best() && ((Then - Slack - Now) * (Then - Now) <= 0 || With(Then - Slack) == Brain.Best());
			++Claims;
			True += bTrue;
		}
		// How often is there a flip by distance alone, and is it found?
		for (double D = 0; D <= 1500; D += 5)
		{
			ZombieBrain Other = Brain;
			Other.Distance = D;
			if (Other.Best() != Brain.Best())
			{
				++Possible;
				Found += bDistanceClaimed;
				break;
			}
		}
	}
	std::printf("%d of %d learned flip points are true; %d of %d possible ones by distance were found\n", True, Claims, Found, Possible);
	EXPECT(Claims > (bSlowBuild ? 4 : 60));
	EXPECT(True >= Claims * 9 / 10);
	EXPECT(Found >= Possible * 6 / 10);
}

TEST(RecordedWeightsGiveExactFlips)
{
	Recorder Mine({});
	const TypeId Type = Mine.Register({"pick", {{"a", Kind::Float}, {"b", Kind::Float}, {"c", Kind::Bool}}, Lane::Main, true});
	const Value Inputs[] = {Value::OfFloat(2), Value::OfFloat(10), Value::OfBool(false)};
	const double X[] = {1, 0.5, 0}, Y[] = {2, 0.25, 3}; // X = a + b/2 = 7, Y = 2a + b/4 + 3c - 1 = 5.5
	const Option Options[] = {{"x", 7, X}, {"y", 5.5, Y}};
	const EventId Id = Mine.Decide(Type, 0, 0, Inputs, Options, 0);
	const EventId Odd = Mine.Decide(Type, 1, 0, Inputs, Options, 1);
	const EventId None = Mine.Decide(Type, 2, 0, Inputs, Options, -1);
	const std::shared_ptr<Recording> Read = Open({Mine.Snapshot(0)});
	const Node Answer = Query(*Read, "explain #" + std::to_string(Id));
	EXPECT_EQ(Answer["margin"].Number(), 1.5);
	std::map<std::string, double> Flips;
	for (std::size_t F = 0; F < Answer["would_flip"].Size(); ++F)
	{
		const Node Flip = Answer["would_flip"][int(F)];
		EXPECT_EQ(Flip["basis"].Text(), std::string("recorded weights"));
		Flips[Flip["input"].Text()] = Flip["flips_at"].Is == Node::What::Bool ? double(Flip["flips_at"].True()) : Flip["flips_at"].Number();
	}
	EXPECT(Flips == (std::map<std::string, double>{{"a", 3.5}, {"b", 4}, {"c", 1}}));
	EXPECT_EQ(Query(*Read, "explain #" + std::to_string(Odd))["note"].Text(), std::string("the choice did not have the best score"));
	EXPECT_EQ(Query(*Read, "explain #" + std::to_string(None))["note"].Text(), std::string("nothing was chosen"));
}

TEST(ServerAndClientShareOneTimeLine)
{
	// The client started 100 s later, its clock runs 80 millionths fast, and packets take 20 to 200 ms.
	Random R{31};
	RecorderConfig ServerConfig, ClientConfig;
	ServerConfig.Role = "server";
	ServerConfig.StartedUtcMs = 1'000'000'000;
	ClientConfig.Role = "client";
	ClientConfig.Recording = 2;
	ClientConfig.StartedUtcMs = 1'000'000'000 + 100'000 - 7000; // and its wall clock is 7 s off
	Recorder Server(ServerConfig), Client(ClientConfig);
	const TypeId Fired = Server.Register({"fired", {{"shot", Kind::Int}}, Lane::Main});
	const TypeId Seen = Client.Register({"seen", {{"shot", Kind::Int}}, Lane::Main});
	const auto ClientClock = [](double ServerUs) { return TimeUs((ServerUs - 100e6) * 1.00008); };
	const std::string Session = "0002a7c1b2d3e4f5061728394a5b6c7d";
	std::map<int, double> SeenAt;
	for (int S = 100; S < 1900; S += 5)
	{
		const double Now = S * 1e6;
		Server.Sync(TimeUs(Now), Session, TimeUs(Now), 0);
		const double Delay = 20e3 + (R.Chance(0.2) ? 0 : R.Unit() * 180e3);
		Client.Sync(ClientClock(Now + Delay), Session, TimeUs(Now), 40 + R.Unit() * 30);
		const Value Shot[] = {Value::OfInt(S)};
		Server.Record(Fired, TimeUs(Now), 0, Shot);
		SeenAt[S] = Now + 50e3;
		Client.Record(Seen, ClientClock(SeenAt[S]), 0, Shot);
	}
	const std::vector<Bytes> Files = {Server.Snapshot(0), Client.Snapshot(0)};
	const std::shared_ptr<Recording> Read = Open(Files);
	const Node Events = Query(*Read, "events seen limit 1000")["events"];
	double Worst = 0;
	for (std::size_t I = 0; I < Events.Size(); ++I)
	{
		const Node& E = Events[int(I)];
		EXPECT_EQ(E["source"].Text(), std::string("client"));
		Worst = std::max(Worst, std::fabs(E["t"].Number() * 1e6 - SeenAt[int(E["values"]["shot"].Number())]));
	}
	std::printf("clocks agree within %.2f ms over 30 minutes\n", Worst / 1000);
	EXPECT_EQ(Events.Size(), 360u);
	EXPECT(Worst < 3000);
	// Ids of the two files do not collide.
	EXPECT_EQ(Query(*Read, "stats distinct(id) of *")["result"]["distinct(id)"].Number(), 720);
	const std::string Id = Events[0]["id"].Text();
	EXPECT(Id.starts_with("2/"));
	EXPECT_EQ(Query(*Read, "trace #" + Id)["causes"][0]["type"].Text(), std::string("seen"));
	const Node Info = Query(*Read, "info")["recordings"];
	EXPECT_EQ(Info[1]["aligned_by"].Text(), std::string("session"));

	// Without a common session only the wall clocks are left.
	Recorder Lonely(ClientConfig);
	const TypeId Late = Lonely.Register({"late", {}});
	Lonely.Record(Late, 0, 0, {});
	Lonely.Sync(0, "1112a7c1b2d3e4f5061728394a5b6c7d", 0, 0); // of another match
	const std::shared_ptr<Recording> Apart = Open({Files[0], Lonely.Snapshot(0)});
	EXPECT_EQ(Query(*Apart, "events late")["events"][0]["t"].Number(), 93);
	EXPECT_EQ(Query(*Apart, "info")["recordings"][1]["aligned_by"].Text(), std::string("wall clock"));
	// The same file twice does not count twice.
	const std::shared_ptr<Recording> Twice = Open({Files[0], Files[0]});
	EXPECT_EQ(Query(*Twice, "count fired")["result"]["count"].Number(), 360);
	EXPECT_EQ(Query(*Twice, "count fired")["warnings"][0].Text(), std::string("file 2 repeats another file and was ignored"));
}

TEST(ServerAndClientsCanBeCompared)
{
	// Every process counts for itself, and a client meets things in its own order.
	const std::string Session = "0002a7c1b2d3e4f5";
	std::vector<Bytes> Files;
	for (int Process = 0; Process < 3; ++Process)
	{
		RecorderConfig Config;
		Config.Recording = std::uint64_t(Process) + 1;
		Config.Role = Process ? "client" : "server";
		Recorder Mine(Config);
		const TypeId Health = Mine.Register({"health", {{"value", Kind::Int}}, Lane::Main});
		for (EntityId Z = 1; Z <= 50; ++Z)
		{
			const EntityId Own = Process == 0 ? Z : Process == 1 ? 51 - Z : Z + 100;
			Mine.DefineEntity(Own, "Zombie", "Zombie_" + std::to_string(Own));
			const Value V[] = {Value::OfInt(std::int64_t(Z) * 10 - Process)};
			Mine.Sync(TimeUs(Z), Session, TimeUs(Z), 0);
			if (Process && Z != 9) // the clients never saw this one
			{
				Mine.SameAs(TimeUs(Z), Own, Session, Z);
			}
			Mine.Record(Health, TimeUs(Z), Own, V);
		}
		if (Process == 1)
		{
			// Number 3 left its sight and came back as something new.
			Mine.DefineEntity(99, "Zombie", "Zombie_99");
			Mine.SameAs(60, 99, Session, 3);
			const Value V[] = {Value::OfInt(5)};
			Mine.Record(Health, 60, 99, V);
		}
		Files.push_back(Mine.Snapshot(100));
	}
	const std::shared_ptr<Recording> Read = Open(Files);
	const Node Both = Query(*Read, "events health for same 41")["events"];
	REQUIRE(Both.Size() == 3);
	EXPECT_EQ(Both[0]["values"]["value"].Number(), 410);
	EXPECT_EQ(Both[1]["values"]["value"].Number(), 409);
	EXPECT_EQ(Both[1]["entity"]["id"].Text(), std::string("2/10"));
	EXPECT_EQ(Both[2]["entity"]["id"].Text(), std::string("3/141"));
	EXPECT_EQ(Query(*Read, "count health for same 3/141")["result"]["count"].Number(), 3); // from any side
	EXPECT_EQ(Query(*Read, "entities for same 3")["total"].Number(), 4);
	const Node Copies = Query(*Read, "why 2/48")["entity"]["same_as"];
	REQUIRE(Copies.Size() == 3);
	EXPECT_EQ(Copies[0].Number(), 3);
	EXPECT_EQ(Copies[1].Text(), std::string("2/99"));
	EXPECT_EQ(Copies[2].Text(), std::string("3/103"));
	const Node Alone = Query(*Read, "count health for same 1/9");
	EXPECT(Alone["error"].Text().find("nothing else is known to be the same as entity 9") != std::string::npos);
	EXPECT(!Alone["hint"].Text().empty());
	// Two clients can be compared without the server, and with a server of another match nothing is mixed up.
	EXPECT_EQ(Query(*Open({Files[1], Files[2]}), "count health for same 1/10")["result"]["count"].Number(), 2);
	RecorderConfig Config;
	Config.Recording = 9;
	Config.Role = "server";
	Recorder Other(Config);
	Other.DefineEntity(41, "Zombie", "Stranger");
	Other.Sync(0, "another", 0, 0);
	EXPECT_EQ(Query(*Open({Other.Snapshot(0), Files[1], Files[2]}), "entities for same 2/10")["total"].Number(), 2);
}

TEST(CausesOfAnEarlierRecordingStayUnknown)
{
	// Hosting after a game alone starts a new recording, while a pawn may still remember what happened to it before.
	EventId Remembered = 0;
	{
		Recorder Before({});
		Remembered = Before.Record(Before.Register({"hit", {}}), 0, 0, {});
	}
	RecorderConfig Config;
	Config.FirstEvent = 1'000'000'000;
	Recorder Mine(Config);
	const TypeId Step = Mine.Register({"step", {}});
	const EventId First = Mine.Record(Step, 1, 0, {});
	const EventId Second = Mine.Record(Step, 2, 0, {}, Remembered);
	EXPECT(First > Config.FirstEvent && Second > First);
	const std::shared_ptr<Recording> Read = Open({Mine.Snapshot(0)});
	const Node Trace = Query(*Read, "trace #" + std::to_string(Second));
	EXPECT_EQ(Trace["causes"].Size(), 1u);
	EXPECT_EQ(Trace["earlier_cause"]["id"].Number(), double(Remembered));
}

namespace
{
/** A session of 30 zombies in which nothing is unusual, unless asked for. */
Bytes PlainSession(std::uint64_t Seed, double DamageScale, double ChangeAt, bool bOneLazy)
{
	Random R{Seed};
	RecorderConfig Config;
	Config.Recording = Seed;
	Recorder Mine(Config);
	const TypeId Damage = Mine.Register({"damage", {{"amount", Kind::Float}}});
	const TypeId Attack = Mine.Register({"attack", {}});
	for (EntityId Z = 1; Z <= 30; ++Z)
	{
		Mine.DefineEntity(Z, "Zombie", "Z" + std::to_string(Z));
	}
	for (int T = 0; T < 6000; ++T)
	{
		const TimeUs Time = T * 100'000;
		const bool bChanged = ChangeAt > 0 && T * 0.1 >= ChangeAt;
		for (EntityId Z = 1; Z <= 30; ++Z)
		{
			if (R.Chance(0.01 * (bChanged ? 3 : 1)))
			{
				const Value Amount[] = {Value::OfFloat((20 + 3 * R.Noise()) * DamageScale)};
				Mine.Record(Damage, Time, Z, Amount);
			}
			if (R.Chance(bOneLazy && Z == 17 ? 0.005 : 0.05))
			{
				Mine.Record(Attack, Time, Z, {});
			}
		}
		Mine.Drain(Time);
	}
	return Mine.Snapshot(600'000'000);
}
}

TEST(HintsFindWhatIsPlantedAndLittleElse)
{
	int FalseOutliers = 0, FalseChanges = 0, FalseDifferences = 0, FoundLazy = 0, FoundChange = 0, FoundDamage = 0;
	const int Runs = bSlowBuild ? 3 : 12;
	for (int Run = 0; Run < Runs; ++Run)
	{
		const std::uint64_t Seed = std::uint64_t(Run) * 10 + 1;
		const std::shared_ptr<Recording> Plain = Open({PlainSession(Seed, 1, 0, false)}), Again = Open({PlainSession(Seed + 1, 1, 0, false)});
		const std::shared_ptr<Recording> Odd = Open({PlainSession(Seed + 2, 1.05, 400, true)});
		FalseOutliers += int(Query(*Plain, "outliers")["outliers"].Size());
		FalseChanges += int(Query(*Plain, "changes")["changes"].Size());
		const auto Differences = [&](Recording& Other)
		{
			std::map<std::string, double> Result;
			const Node List = Query(*Plain, "compare", &Other)["differences"];
			for (std::size_t I = 0; I < List.Size(); ++I)
			{
				if (std::fabs(List[int(I)]["score"].Number()) > 4)
				{
					Result[List[int(I)]["what"].Text()] = List[int(I)]["score"].Number();
				}
			}
			return Result;
		};
		FalseDifferences += int(Differences(*Again).size());
		const std::map<std::string, double> Real = Differences(*Odd);
		FoundDamage += Real.contains("avg damage.amount") && Real.contains("damage per minute") && Real.at("avg damage.amount") > 0;
		const Node Lazy = Query(*Odd, "outliers attack")["outliers"][0];
		FoundLazy += Lazy["entity"]["id"].Number() == 17 && Lazy["metric"].Text() == "attack per minute" && Lazy["score"].Number() < 0;
		const Node Change = Query(*Odd, "changes damage")["changes"][0];
		FoundChange += Change["what"].Text() == "damage per minute" && Change["at"].Text() >= "6:20" && Change["at"].Text() <= "7:00";
	}
	std::printf("%d runs: false hints %d outliers, %d changes, %d differences; found %d, %d, %d\n", Runs, FalseOutliers, FalseChanges, FalseDifferences,
		FoundLazy, FoundChange, FoundDamage);
	EXPECT_EQ(FoundLazy, Runs);
	EXPECT_EQ(FoundChange, Runs);
	EXPECT_EQ(FoundDamage, Runs);
	EXPECT(FalseOutliers <= Runs);
	EXPECT(FalseChanges <= Runs / 3);
	EXPECT(FalseDifferences <= Runs / 3);
}

TEST(DeletedDetailsAreNotAChange)
{
	RecorderConfig Config;
	Config.DetailMemory = 64 * 1024;
	Recorder Mine(Config);
	const TypeId Position = Mine.Register({"position", {{"pos", Kind::Position}}});
	const TypeId Round = Mine.Register({"round", {}, Lane::Main});
	Random R{8};
	for (int T = 0; T < 60000; ++T)
	{
		if (T % 100 == 0)
		{
			Mine.Record(Round, T * 10'000, 0, {});
			Mine.Drain(T * 10'000);
		}
		const Value At[] = {Value::OfPosition(R.Unit() * 1000, R.Unit() * 1000, 0)};
		Mine.Record(Position, T * 10'000, EntityId(1 + T % 10), At);
	}
	const std::shared_ptr<Recording> Read = Open({Mine.Snapshot(600'000'000)});
	EXPECT(Query(*Read, "stats min(time) of position")["result"]["min(time)"].Number() > 300);
	EXPECT_EQ(Query(*Read, "changes")["changes"].Size(), 0u);
	const Node Rates = Query(*Read, "compare position", &*Read)["differences"];
	EXPECT_NEAR(Rates[0]["values"][0].Number(), 6000, 150);
}

TEST(ASingleEventIsNotAChange)
{
	Recorder Mine({});
	const TypeId Map = Mine.Register({"map", {}, Lane::Main}), Crash = Mine.Register({"crash", {}, Lane::Main});
	const TypeId Step = Mine.Register({"step", {}});
	Mine.Record(Map, 10, 0, {});
	for (int I = 0; I < 6000; ++I)
	{
		Mine.Record(Step, I * 100'000, 0, {});
		if (I % 1000 == 0)
		{
			Mine.Drain(I * 100'000);
		}
	}
	Mine.Record(Crash, 599'999'000, 0, {});
	const std::shared_ptr<Recording> Read = Open({Mine.Snapshot(600'000'000)});
	EXPECT_EQ(Query(*Read, "changes")["changes"].Size(), 0u);
}
