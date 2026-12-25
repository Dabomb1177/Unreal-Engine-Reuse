#include "coretest.h"

#include "Core/Detectors.h"
#include "Core/History.h"
#include "Core/Names.h"
#include "Core/Statistics.h"

#include <algorithm>
#include <chrono>
#include <numeric>
#include <set>

using namespace reuse::playtestbots;

namespace
{
Finding Found(Problem Kind, const Vec3& Where, std::string Detail = "What happened.")
{
	Finding Result;
	Result.Kind = Kind;
	Result.Location = Where;
	Result.Detail = std::move(Detail);
	Result.Repro.Start = Where;
	return Result;
}

RunRecord RunOf(std::string Build, std::int64_t Started, std::vector<Finding> Findings = {})
{
	RunRecord Run;
	Run.Map = "Bunker";
	Run.Build = std::move(Build);
	Run.StartedAt = Started;
	Run.Seed = std::uint64_t(Started);
	Run.Bots = 4;
	Run.Seconds = 600;
	Run.bFinished = true;
	Run.Findings = std::move(Findings);
	return Run;
}

/** Strict enough to catch a missing comma, quote or bracket. */
struct JsonReader
{
	std::string_view Text;
	std::size_t At = 0;

	void Space() { while (At < Text.size() && std::string_view(" \t\n\r").find(Text[At]) != std::string_view::npos) { ++At; } }
	bool Take(char Letter) { Space(); return At < Text.size() && Text[At] == Letter ? (++At, true) : false; }
	bool String()
	{
		if (!Take('"')) { return false; }
		for (; At < Text.size() && Text[At] != '"'; ++At)
		{
			if (std::uint8_t(Text[At]) < 32) { return false; }
			if (Text[At] == '\\' && std::string_view("\"\\/bfnrtu").find(Text[++At]) == std::string_view::npos) { return false; }
		}
		return Take('"');
	}
	bool Value()
	{
		Space();
		if (At >= Text.size()) { return false; }
		if (Text[At] == '"') { return String(); }
		if (Text[At] == '{' || Text[At] == '[')
		{
			const bool bObject = Text[At] == '{';
			const char End = bObject ? '}' : ']';
			++At;
			if (Take(End)) { return true; }
			do
			{
				if (bObject && (!String() || !Take(':'))) { return false; }
				if (!Value()) { return false; }
			} while (Take(','));
			return Take(End);
		}
		for (const std::string_view Word : {"true", "false", "null"})
		{
			if (Text.substr(At, Word.size()) == Word) { At += Word.size(); return true; }
		}
		const std::size_t Begin = At;
		while (At < Text.size() && std::string_view("+-.0123456789eE").find(Text[At]) != std::string_view::npos) { ++At; }
		return At > Begin && (std::isdigit(Text[At - 1]) != 0);
	}
	bool Whole() { const bool bGood = Value(); Space(); return bGood && At == Text.size(); }
};

double Poisson(Rng& Random, double Mean)
{
	int Count = 0;
	for (double Left = std::exp(-Mean), Product = Random.Unit(); Product > Left; Product *= Random.Unit()) { ++Count; }
	return Count;
}

/** Runs of a level as it really varies: noisy frame times and deaths, and problems that show up only now and then. */
RunRecord Noisy(const std::string& Build, std::int64_t Started, Rng& Random, double DeathRate = 40, double SlowZone = 1, double NewProblem = 0)
{
	RunRecord Run = RunOf(Build, Started);
	const double Machine = std::exp(0.08 * Random.Normal()); // The computer is busier on some days.
	Run.Metrics["frame_ms_median"] = 9 * Machine * std::exp(0.03 * Random.Normal());
	Run.Metrics["frame_ms_p95"] = 14 * Machine * std::exp(0.06 * Random.Normal());
	Run.Metrics["deaths_per_hour_under_pressure"] = Poisson(Random, DeathRate);
	Run.Metrics["area_covered_m2"] = 1500 + 60 * Random.Normal();
	for (int Zone = 0; Zone < 40; ++Zone)
	{
		Run.ZoneMs[Zone] = (7 + Zone % 5) * Machine * std::exp(0.07 * Random.Normal()) * (Zone == 17 ? SlowZone : 1);
	}
	for (int Known = 0; Known < 12; ++Known)
	{
		if (Random.Unit() < 0.08 * (Known + 1))
		{
			Run.Findings.push_back(Found(Problem::Stuck, {Known * 1000.0 + Random.Range(-60, 60), Random.Range(-60, 60), 0}));
		}
	}
	if (Random.Unit() < NewProblem) { Run.Findings.push_back(Found(Problem::FellOutOfWorld, {5000, 9000, 0})); }
	return Run;
}
}

// ---------------------------------------------------------------- statistics

TEST(ExactTestsMatchKnownValues)
{
	EXPECT_NEAR(BinomialTail(8, 10, 0.5), 56.0 / 1024, 1e-12);
	EXPECT_NEAR(BinomialTail(1, 5, 0.1), 1 - std::pow(0.9, 5), 1e-12);
	EXPECT_NEAR(PoissonTail(3, 2), 1 - std::exp(-2.0) * 5, 1e-12);
	EXPECT_NEAR(PoissonTail(5, 200000), 1, 1e-12); // Far more was expected.
	EXPECT_NEAR(PoissonTail(1000, 1000), 0.5042, 1e-3);
	EXPECT_NEAR(VariedPoissonTail(5, 1.5, 1e-9), PoissonTail(5, 1.5), 1e-9);
	EXPECT_NEAR(VariedPoissonTail(2, 1, 1), 0.25, 1e-12); // Geometric with chance one half.
	EXPECT(VariedPoissonTail(10, 2, 0.5) > 20 * PoissonTail(10, 2));
	EXPECT_NEAR(FisherMore(1, 10, 9, 10), 101.0 / 184756, 1e-9);
	EXPECT_NEAR(FisherMore(0, 3, 3, 3), 1.0 / 20, 1e-12);
	EXPECT_NEAR(FisherMore(5, 5, 0, 5), 1, 1e-12);
	const std::vector<double> Low{1, 2, 3}, High{4, 5, 6}, Same{2, 2, 2};
	EXPECT_NEAR(RankedHigher(Low, High), 1.0 / 20, 1e-12);
	EXPECT_NEAR(RankedHigher(High, Low), 1, 1e-12);
	EXPECT(RankedHigher(Same, Same) >= 0.5);
	EXPECT_NEAR(NormalTail(1.959964), 0.025, 1e-6);
	std::vector<double> Chances{0.04, 0.01, 0.5};
	AdjustForMany(Chances);
	EXPECT_NEAR(Chances[1], 0.03, 1e-12);
	EXPECT_NEAR(Chances[0], 0.08, 1e-12);
	EXPECT_NEAR(Chances[2], 0.5, 1e-12);
	EXPECT_EQ(Median({5, 1, 3, 2}), 2.5);
	EXPECT_EQ(Median({}), 0.0);
	EXPECT_EQ(BinomialTail(3, 2, 0.5), 0.0);
	EXPECT_EQ(PoissonTail(3, std::nan("")), 0.0);
}

TEST(RankTestAgreesWithShuffling)
{
	Rng Random(4);
	for (int Case = 0; Case < 6; ++Case)
	{
		std::vector<double> A, B;
		for (int I = 0; I < 4 + Case; ++I) { A.push_back(Random.Normal()); }
		for (int I = 0; I < 9 - Case; ++I) { B.push_back(Random.Normal() + 0.8); }
		const auto Wins = [](const std::vector<double>& Of, std::size_t Split)
		{
			int Count = 0;
			for (std::size_t I = 0; I < Split; ++I) { for (std::size_t J = Split; J < Of.size(); ++J) { Count += Of[J] > Of[I]; } }
			return Count;
		};
		std::vector<double> All = A;
		All.insert(All.end(), B.begin(), B.end());
		const int Observed = Wins(All, A.size());
		int AsHigh = 0;
		constexpr int Shuffles = 20000;
		for (int I = 0; I < Shuffles; ++I)
		{
			for (std::size_t J = All.size(); J > 1; --J) { std::swap(All[J - 1], All[std::size_t(Random.Below(int(J)))]); }
			AsHigh += Wins(All, A.size()) >= Observed;
		}
		EXPECT_NEAR(RankedHigher(A, B), double(AsHigh) / Shuffles, 0.015);
	}
}

// ---------------------------------------------------------------- one problem, one id

TEST(TheSameProblemKeepsItsId)
{
	// 30 planted problems seen by 60 runs of six builds, each time a little elsewhere and in another order.
	Rng Random(11);
	std::vector<RunRecord> Runs;
	constexpr int Planted = 30;
	for (int Run = 0; Run < 60; ++Run)
	{
		std::vector<Finding> Seen;
		for (int I = 0; I < Planted; ++I)
		{
			const Problem Kind = I % 3 == 0 ? Problem::Stuck : I % 3 == 1 ? Problem::FellOutOfWorld : Problem::SafeSpot;
			if (Random.Unit() < 0.5) { Seen.push_back(Found(Kind, {double(I / 3) * 900 + Random.Range(-50, 50), 200 + Random.Range(-50, 50), 300}, std::to_string(I))); }
		}
		for (std::size_t I = Seen.size(); I > 1; --I) { std::swap(Seen[I - 1], Seen[std::size_t(Random.Below(int(I)))]); }
		Runs.push_back(RunOf("b" + std::to_string(Run / 10), 1000 + Run, std::move(Seen)));
	}
	const History Past(Runs);
	EXPECT_EQ(Past.Problems("Bunker").size(), std::size_t(Planted));
	std::map<std::string, std::string> IdOf;
	std::set<std::string> Ids;
	for (const RunRecord& Run : Past.Runs())
	{
		for (const Finding& Each : Run.Findings)
		{
			const auto [Known, bNew] = IdOf.try_emplace(Each.Detail, Each.Id);
			if (!bNew) { EXPECT_EQ(Each.Id, Known->second); }
			Ids.insert(Each.Id);
		}
	}
	EXPECT_EQ(Ids.size(), std::size_t(Planted));

	// Reading the runs in another order changes nothing.
	std::vector<RunRecord> Backwards(Runs.rbegin(), Runs.rend());
	const History Again(Backwards);
	const std::vector<KnownProblem> A = Past.Problems("Bunker"), B = Again.Problems("Bunker");
	REQUIRE(A.size() == B.size());
	for (std::size_t I = 0; I < A.size(); ++I)
	{
		EXPECT_EQ(A[I].Id, B[I].Id);
		EXPECT_EQ(A[I].Rank, B[I].Rank);
	}

	// Adding a run, or deleting the oldest once ids were written, keeps the ids too.
	std::vector<RunRecord> Later(Past.Runs().begin() + 20, Past.Runs().end());
	const History Shorter(Later);
	for (const RunRecord& Run : Shorter.Runs())
	{
		for (const Finding& Each : Run.Findings) { EXPECT_EQ(Each.Id, IdOf[Each.Detail]); }
	}
}

TEST(DifferentProblemsAreKeptApart)
{
	const History Past({RunOf("a", 1, {Found(Problem::Stuck, {0, 0, 0}), Found(Problem::Stuck, {0, 0, 1000}), Found(Problem::FellOutOfWorld, {0, 0, 0}), Found(Problem::MemoryGrowth, {0, 0, 0}), Found(Problem::MemoryGrowth, {90000, 0, 0})})});
	EXPECT_EQ(Past.Problems("Bunker").size(), std::size_t(4)); // Memory has no place: one per map.
	RunRecord Other = RunOf("a", 2, {Found(Problem::Stuck, {0, 0, 0})});
	Other.Map = "Harbour";
	const History Both({Past.Runs()[0], Other});
	EXPECT_EQ(Both.Problems("Harbour").size(), std::size_t(1));
	EXPECT(Both.Problems("Harbour")[0].Id != Both.Runs()[0].Findings[0].Id);
}

TEST(RankingFollowsSeverityFrequencyAndAcceptance)
{
	const Finding Fall = Found(Problem::FellOutOfWorld, {0, 0, 0}), Often = Found(Problem::Stuck, {1000, 0, 0}), Rare = Found(Problem::Stuck, {5000, 0, 0}), Fixed = Found(Problem::Trapped, {8000, 0, 0});
	std::vector<RunRecord> Runs;
	for (int I = 0; I < 5; ++I) { Runs.push_back(RunOf("old", 10 + I, {Fixed, Often})); }
	for (int I = 0; I < 10; ++I)
	{
		Runs.push_back(RunOf("new", 100 + I, {Fall, Often}));
		if (I == 4) { Runs.back().Findings.push_back(Rare); }
	}
	const History Past(Runs);
	const std::vector<KnownProblem> All = Past.Problems("Bunker");
	REQUIRE(All.size() == 4);
	EXPECT(All[0].Latest.Kind == Problem::FellOutOfWorld);
	EXPECT_EQ(All[1].RunsSeen, 10);
	EXPECT_EQ(All[1].FirstBuild, std::string("old"));
	EXPECT_EQ(All[1].LastBuild, std::string("new"));
	EXPECT_EQ(All[2].RunsSeen, 1);
	EXPECT_EQ(All[3].Rank, 0.0); // Not seen in the latest build.
	EXPECT_EQ(CountSerious(Past.Runs().back(), Past, {}), 2);

	const std::vector<std::string> Accepted{All[0].Id};
	const History Known(Runs, Accepted);
	EXPECT_EQ(CountSerious(Known.Runs().back(), Known, {}), 1);
	EXPECT(WriteMarkdown(Known.Runs().back(), Known, {}).find("Accepted as intended") != std::string::npos);
}

TEST(TheBestReproductionIsKept)
{
	Finding Long = Found(Problem::Stuck, {0, 0, 0}), Short = Long, Unconfirmed = Long;
	Long.Repro.Segments = {{{}, 50}};
	Long.ReplaysTried = Long.ReplaysShown = 3;
	Short.Repro.Segments = {{{}, 5}};
	Short.ReplaysTried = Short.ReplaysShown = 3;
	Unconfirmed.Repro.Segments = {{{}, 2}};
	const History Past({RunOf("a", 1, {Long}), RunOf("a", 2, {Short}), RunOf("a", 3, {Unconfirmed}), RunOf("a", 4, {Long})});
	const std::vector<KnownProblem> All = Past.Problems("Bunker");
	REQUIRE(All.size() == 1);
	EXPECT_EQ(All[0].Latest.Repro.Steps(), std::uint64_t(5));
	EXPECT_EQ(All[0].Latest.ReplaysShown, 3);

	// What was confirmed in an older build says nothing about this one: here the replays failed, and the report must say so.
	Unconfirmed.ReplaysTried = 3;
	const History Later({RunOf("a", 1, {Short}), RunOf("b", 2, {Unconfirmed})});
	EXPECT_EQ(Later.Problems("Bunker").at(0).Latest.ReplaysShown, 0);
	EXPECT_EQ(Later.Problems("Bunker").at(0).Latest.Repro.Steps(), std::uint64_t(2));
}

// ---------------------------------------------------------------- comparing builds

TEST(ComparisonDoesNotCryWolf)
{
	Rng Random(77);
	constexpr int Pairs = 400;
	int Alarms = 0;
	for (int Pair = 0; Pair < Pairs; ++Pair)
	{
		std::vector<RunRecord> Runs;
		for (int I = 0; I < 8; ++I)
		{
			Runs.push_back(Noisy("a", 10 + I, Random));
			Runs.push_back(Noisy("b", 100 + I, Random));
		}
		Alarms += !History(Runs).Compare("Bunker", "a", "b").empty();
	}
	std::printf("NOTE comparison: %d of %d pairs of equal builds reported a change\n", Alarms, Pairs);
	EXPECT(Alarms <= Pairs * 5 / 100);
}

TEST(ComparisonFindsRealRegressions)
{
	Rng Random(78);
	constexpr int Pairs = 60;
	int Falls = 0, Deaths = 0, Slow = 0, Misplaced = 0;
	for (int Pair = 0; Pair < Pairs; ++Pair)
	{
		std::vector<RunRecord> Runs;
		for (int I = 0; I < 8; ++I)
		{
			Runs.push_back(Noisy("a", 10 + I, Random));
			Runs.push_back(Noisy("b", 100 + I, Random, 90, 1.7, 1));
		}
		const History Past(Runs);
		EXPECT_EQ(Past.PreviousBuild("Bunker", "b"), std::string("a"));
		for (const BuildChange& Each : Past.Compare("Bunker", "a", "b"))
		{
			Falls += Each.bWorse && Each.What.starts_with("FellOutOfWorld");
			Deaths += Each.bWorse && Each.What == "deaths_per_hour_under_pressure";
			const Vec3 Where = FrameStats::ZoneCentre(17);
			char Name[100];
			std::snprintf(Name, sizeof Name, "frame time near (%.0f, %.0f, %.0f)", Where.X, Where.Y, Where.Z);
			Slow += Each.bWorse && Each.What == Name;
			Misplaced += Each.What.starts_with("frame time near") && Each.What != Name;
		}
	}
	std::printf("NOTE comparison: of %d real regressions each, found %d new problems, %d harder builds, %d slower places\n", Pairs, Falls, Deaths, Slow);
	EXPECT(Falls >= 55);
	EXPECT(Deaths >= 55);
	EXPECT(Slow >= 55);
	EXPECT(Misplaced <= 2);
}

TEST(ComparisonStaysSilentWithoutEvidence)
{
	const Finding Fall = Found(Problem::FellOutOfWorld, {0, 0, 0});
	// One run each proves nothing; neither does comparing with runs a tenth as long.
	EXPECT(History({RunOf("a", 1), RunOf("b", 2, {Fall})}).Compare("Bunker", "a", "b").empty());
	std::vector<RunRecord> Runs;
	for (int I = 0; I < 10; ++I)
	{
		Runs.push_back(RunOf("a", 1 + I));
		Runs.back().Seconds = 60;
		Runs.push_back(RunOf("b", 100 + I, {Fall}));
	}
	const History Past(Runs);
	EXPECT(Past.Compare("Bunker", "a", "b").empty());
	EXPECT(Past.Compare("Bunker", "b", "b").empty());
	EXPECT(Past.Compare("Nowhere", "a", "b").empty());
	EXPECT(Past.Compare("Bunker", "", "b").empty());
}

// ---------------------------------------------------------------- files

TEST(RunFilesSurviveTheRoundTrip)
{
	Rng Random(5);
	RunRecord Run = Noisy("5.9 \"nightly\"\t100%\n", 1700000000, Random);
	Run.Seed = ~0ull;
	Run.bCovered = true;
	Run.ZoneMs[-5] = 12.5;
	Run.Metrics["bad"] = std::nan("");
	Finding Full = Found(Problem::Trapped, {-1234, 5678, -90}, "Tab\there, line\nthere, 100% and \"quotes\" \\");
	Full.Id = "Trapped-00ff00";
	Full.Count = 7;
	Full.Time = 12.5;
	Full.ReplaysTried = 3;
	Full.ReplaysShown = 2;
	Action Input;
	Input.MoveToward(200);
	Input.Look(-170, 45);
	Input.Buttons = 63;
	Full.Repro.Segments = {{Input, 12}, {{}, 3}};
	Run.Findings.push_back(Full);
	Run.BlindSpots = {{"no-enemies", "Tab\there"}, {"ended-early", ""}};
	Run.Sources = "health: Health of BP_Player";
	Run.Process = "box:77";

	RunRecord Back;
	const std::string Text = WriteRun(Run);
	REQUIRE(ReadRun(Text, Back));
	EXPECT_EQ(WriteRun(Back), Text);
	EXPECT_EQ(Back.Build, Run.Build);
	EXPECT_EQ(Back.Seed, Run.Seed);
	EXPECT_EQ(Back.ZoneMs[-5], 12.5);
	EXPECT(!Back.Metrics.contains("bad"));
	REQUIRE(Back.Findings.size() == Run.Findings.size());
	EXPECT_EQ(Back.Findings.back().Detail, Full.Detail);
	EXPECT_EQ(Back.Findings.back().Id, Full.Id);
	EXPECT_EQ(Back.Findings.back().Count, 7);
	EXPECT(Back.Findings.back().Repro.Segments == Full.Repro.Segments);
	EXPECT(Back.Findings.back().Location == Full.Location);
	EXPECT(Back.BlindSpots == Run.BlindSpots && Back.Sources == Run.Sources && Back.Process == Run.Process);
}

TEST(DamagedRunFilesAreRefusedOrHarmless)
{
	Rng Random(6);
	RunRecord Run = Noisy("b", 5, Random);
	Run.Findings.push_back(Found(Problem::Stuck, {1, 2, 3}));
	Run.Findings.back().Repro.Segments = {{{}, 3}};
	const std::string Whole = WriteRun(Run);
	RunRecord Back;
	for (std::size_t Length = 0; Length + 4 < Whole.size(); Length += 7) { EXPECT(!ReadRun(std::string_view(Whole).substr(0, Length), Back)); }
	for (const std::string_view Bad : {"", "end\n", "playtest-run\t2\nend\n", "playtest-run\t1\nseconds\tnan\nend\n", "playtest-run\t1\nbots\t1e9\nend\n", "playtest-run\t1\nfinding\tNonsense\t0\t0\t0\t0\t0\t0\t0\t\t\nend\n", "playtest-run\t1\nfinding\tStuck\t1e300\t0\t0\t0\t0\t0\t0\t\t\nend\n", "playtest-run\t1\nfinding\tStuck\nend\n"})
	{
		EXPECT(!ReadRun(Bad, Back));
	}
	EXPECT(ReadRun("playtest-run\t1\r\nmap\tA%\r\nfuture\tfield\r\nend\r\n", Back) && Back.Map == "A%");
	int Read = 0;
	for (int Try = 0; Try < 3000; ++Try)
	{
		std::string Damaged = Whole;
		for (int Hit = Random.Below(5); Hit >= 0; --Hit) { Damaged[std::size_t(Random.Below(int(Damaged.size())))] = char(Random.Below(256)); }
		if (ReadRun(Damaged, Back))
		{
			++Read;
			const History Past({Back});
			JsonReader Reader{{}, 0};
			const std::string Json = WriteJson(Past.Runs()[0], Past, {});
			Reader.Text = Json;
			if (!Reader.Whole()) { EXPECT(Reader.Whole()); break; }
		}
	}
	EXPECT(Read > 100);
}

TEST(ReportsAreValidAndComplete)
{
	Rng Random(8);
	std::vector<RunRecord> Runs;
	for (int I = 0; I < 8; ++I)
	{
		Runs.push_back(Noisy("one", 10 + I, Random));
		Runs.push_back(Noisy("two \"b\"\\", 100 + I, Random, 100, 1.8, 1));
	}
	Finding Crash = Found(Problem::Crash, {1, 2, 3}, "Said:\t\"boom\"\n\x01");
	Action Input;
	Input.MoveToward(90);
	Crash.Repro.Segments.assign(40, {Input, 4});
	for (std::size_t I = 0; I < 40; ++I) { Crash.Repro.Segments[I].Input.Buttons = std::uint8_t(I % 2); }
	Runs.back().Findings.push_back(Crash);
	const History Past(Runs);
	const RunRecord* Last = Past.FindRun(Runs.back());
	REQUIRE(Last);
	const std::string Json = WriteJson(*Last, Past, {}), Markdown = WriteMarkdown(*Last, Past, {});
	JsonReader Reader{Json};
	EXPECT(Reader.Whole());
	EXPECT(!JsonReader{"{\"a\": 1,}"}.Whole() && !JsonReader{"{\"a\" 1}"}.Whole());
	for (const KnownProblem& Each : Past.Problems("Bunker"))
	{
		EXPECT(Json.find(Each.Id) != std::string::npos);
		EXPECT(Markdown.find(Each.Id) != std::string::npos);
	}
	EXPECT(Json.find("\"chance_of_luck\"") != std::string::npos);
	EXPECT(Markdown.find("## Changes since build one") != std::string::npos);
	EXPECT(Markdown.find("all 40 steps") != std::string::npos);
	EXPECT(Markdown.find("(serious)") != std::string::npos);
}

TEST(OnlyARunThatSawEverythingPasses)
{
	const std::vector<std::string> Accepted{"no-enemies"};
	const auto Judged = [&](const RunRecord& Run, std::span<const std::string> Fine)
	{
		const History Past({Run}, Fine);
		const std::string Json = WriteJson(Past.Runs()[0], Past, {}), Markdown = WriteMarkdown(Past.Runs()[0], Past, {});
		const Verdict Result = Judge(Past.Runs()[0], Past, {});
		JsonReader Reader{Json};
		EXPECT(Reader.Whole());
		EXPECT(Json.find("\"verdict\": \"" + std::string(VerdictName(Result)) + "\"") != std::string::npos);
		for (const BlindSpot& Each : Run.BlindSpots)
		{
			// Before anything else, and with what to do about it.
			EXPECT(Json.find("{\"id\": \"" + Each.Id + "\"") < Json.find("\"problems\": ["));
			EXPECT(Markdown.find(Each.Id) < std::min(Markdown.find("## 1."), Markdown.find("## How far")));
			EXPECT(Markdown.find(Each.Detail) != std::string::npos);
		}
		// What even a perfect run cannot promise is always said.
		EXPECT(Json.find("one in four") != std::string::npos && Markdown.find("one in four") != std::string::npos);
		return Result;
	};
	RunRecord Run = RunOf("a", 1);
	EXPECT(Judged(Run, {}) == Verdict::Passed);
	Run.BlindSpots = {{"no-enemies", "No enemy was seen."}};
	EXPECT(Judged(Run, {}) == Verdict::NotJudged);
	EXPECT(Judged(Run, Accepted) == Verdict::Passed);
	Run.BlindSpots.push_back({"ended-early", "The level was left."});
	EXPECT(Judged(Run, Accepted) == Verdict::NotJudged);
	Run.Findings = {Found(Problem::Hitches, {0, 0, 0})};
	EXPECT(Judged(Run, Accepted) == Verdict::NotJudged);
	Run.Findings.push_back(Found(Problem::Stuck, {0, 0, 0}));
	EXPECT(Judged(Run, Accepted) == Verdict::Problems);
	Run = RunOf("a", 1);
	Run.bFinished = false;
	EXPECT(Judged(Run, {}) == Verdict::NotJudged);
}

TEST(TheOutcomeCanBeTrustedByAScript)
{
	const auto Written = [](Verdict Which, int Serious) { return WriteOutcome(Which, "Said \"so\"", Serious, {"C:\\a.md", "b.md"}); };
	for (const Verdict Each : {Verdict::Passed, Verdict::NotJudged, Verdict::Problems, Verdict::NoResult, Verdict::Hung, Verdict::Running})
	{
		const std::string Text = Written(Each, 2);
		JsonReader Reader{Text};
		EXPECT(Reader.Whole());
		EXPECT(Text.find("\"outcome\": \"" + std::string(VerdictName(Each)) + "\"") != std::string::npos);
		// Engine failures end with small numbers, among them 1 and 3.
		EXPECT(Each == Verdict::Passed ? ExitCode(Each) == 0 : ExitCode(Each) >= 10);
	}
	// A process that vanished leaves this behind; it must not look like any result.
	EXPECT(Written(Verdict::Running, 0).find("\"exit_code\": null") != std::string::npos);
	EXPECT_EQ(ExitCode(Verdict::Problems), 10);
	// Of several levels the worst counts.
	EXPECT(std::max({Verdict::Passed, Verdict::Problems, Verdict::NotJudged}) == Verdict::Problems);
	EXPECT(std::max(Verdict::Passed, Verdict::NotJudged) == Verdict::NotJudged);
}

TEST(ValuesAreRecognizedHoweverTheyAreSpelled)
{
	EXPECT_EQ(PlainName("bIsDead"), "isdead");
	EXPECT_EQ(PlainName("Is Dead?"), "isdead");
	EXPECT_EQ(PlainName("Current_Health"), "currenthealth");
	EXPECT_EQ(PlainName("bullets"), "bullets");
	EXPECT_EQ(PlainName("Health_12_0123456789ABCDEF0123456789ABCDEF"), "health"); // In a Blueprint struct.
	EXPECT_EQ(PlainName("Health_12_0123456789ABCDEF0123456789ABCDEG"), "health120123456789abcdef0123456789abcdeg");
	EXPECT_EQ(PlainName(""), "");
	EXPECT(ReturnsValue("GetHealth", "Health") && ReturnsValue("IsDead", "bIsDead") && ReturnsValue("IsDead", "Dead") && ReturnsValue("Health", "Health"));
	EXPECT(!ReturnsValue("GetMaxHealth", "Health") && !ReturnsValue("ResetHealth", "Health") && !ReturnsValue("Get", ""));
	EXPECT(IsActionFor("IA_Fire", "Fire") && IsActionFor("InputAction_Primary_Fire", "PrimaryFire") && IsActionFor("Fire", "Fire"));
	EXPECT(!IsActionFor("IA_FireMode", "Fire") && !IsActionFor("IA_CeaseFire", "Fire") && !IsActionFor("IA", ""));
}

TEST(ALongHistoryIsReadQuickly)
{
	Rng Random(9);
	std::vector<RunRecord> Runs;
	for (int I = 0; I < 1000; ++I) { Runs.push_back(Noisy("build" + std::to_string(I / 10), 10 + I, Random)); }
	const auto Begin = std::chrono::steady_clock::now();
	const History Past(Runs);
	const std::string Json = WriteJson(Past.Runs().back(), Past, {});
	const double Ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - Begin).count();
	std::printf("NOTE history: 1000 runs put together and reported in %.0f ms\n", Ms);
	EXPECT(!Json.empty());
	EXPECT(Ms < 5000);
}
