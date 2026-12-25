#include "coretest.h"

#include "Core/Recording.h"

#include <algorithm>
#include <functional>

using namespace reuse::playtestbots;

namespace
{
Action Held(int Move, int Buttons = 0, int Yaw = 0)
{
	Action Result;
	Result.Move = std::uint8_t(Move);
	Result.Buttons = std::uint8_t(Buttons);
	Result.Yaw = std::int16_t(Yaw);
	return Result;
}

/** Plays a reproduction in a world without walls: 40 cm a step. */
Vec3 Walk(const Reproduction& Way)
{
	Vec3 At = Way.Start;
	for (const Segment& Part : Way.Segments)
	{
		if (Part.Input.Move)
		{
			const double Yaw = Part.Input.MoveYaw() / DegreesPerRadian;
			At = At + Vec3{std::cos(Yaw), std::sin(Yaw), 0} * (40.0 * Part.Steps);
		}
	}
	return At;
}

using Oracle = std::function<bool(const Reproduction&)>;

Reducer Reduced(std::vector<Reproduction> Starts, const Oracle& Shows, int MaxReplays = 400)
{
	Reducer Search(std::move(Starts), MaxReplays);
	for (int Guard = 0; !Search.Done() && Guard < 10000; ++Guard)
	{
		Search.Submit(Shows(Search.Candidate()));
	}
	return Search;
}

/** Nothing can be left out: neither a part, nor a single step of one. */
bool IsMinimal(const Reproduction& Best, const Oracle& Shows)
{
	for (std::size_t I = 0; I < Best.Segments.size(); ++I)
	{
		Reproduction Without = Best;
		Without.Segments.erase(Without.Segments.begin() + std::ptrdiff_t(I));
		Reproduction Shorter = Best;
		--Shorter.Segments[I].Steps;
		if (Shows(Without) || (Shorter.Segments[I].Steps > 0 && Shows(Shorter)))
		{
			return false;
		}
	}
	return true;
}

Reproduction RandomPlay(std::uint64_t Seed, int Parts)
{
	Rng Random(Seed);
	Reproduction Result;
	for (int I = 0; I < Parts; ++I)
	{
		Result.Segments.push_back({Held(Random.Below(33), Random.Below(64), Random.Below(60000) - 30000), std::uint32_t(1 + Random.Below(12))});
	}
	return Result;
}
}

TEST(TapeReplaysExactlyWhatWasPlayed)
{
	for (std::uint64_t Seed = 1; Seed <= 30; ++Seed)
	{
		Rng Random(Seed);
		Tape Recorded;
		std::vector<Action> Played;
		std::vector<Vec3> Where;
		Action Now;
		Vec3 At{1000, -2000, 300};
		for (int Step = 0; Step < 1500; ++Step)
		{
			if (Random.Unit() < 0.3)
			{
				Now = Held(Random.Below(33), Random.Below(64), Random.Below(65536) - 32768);
				Now.Pitch = std::int16_t(Random.Below(65536) - 32768);
			}
			Recorded.Record(Now, At, true);
			Played.push_back(Now);
			Where.push_back(At);
			At = At + Vec3{Random.Range(-60, 60), Random.Range(-60, 60), Random.Range(-10, 10)};
		}
		EXPECT_EQ(Recorded.Steps(), std::uint64_t(1500));

		// Every start of the tail must lead to the same end with the same input as played.
		const std::vector<Reproduction> Tail = Recorded.Tail(300);
		REQUIRE(Tail.size() >= 14);
		for (std::size_t I = 0; I < Tail.size(); ++I)
		{
			std::vector<Action> Again;
			for (const Segment& Part : Tail[I].Segments)
			{
				Again.insert(Again.end(), Part.Steps, Part.Input);
			}
			REQUIRE(Again.size() <= 300);
			const std::size_t From = Played.size() - Again.size();
			EXPECT(std::equal(Again.begin(), Again.end(), Played.begin() + std::ptrdiff_t(From)));
			EXPECT(Distance(Tail[I].Start, Where[From]) < 1);
			EXPECT(I == 0 || Tail[I].Steps() < Tail[I - 1].Steps());
		}
	}
}

TEST(TapeNeverReplaysAcrossATeleport)
{
	Tape Recorded;
	for (int I = 0; I < 100; ++I) { Recorded.Record(Held(1), {I * 40.0, 0, 0}, true); }
	Recorded.Cut();
	EXPECT(Recorded.Tail(300).empty());
	for (int I = 0; I < 30; ++I) { Recorded.Record(Held(9), {9000, I * 40.0, 0}, true); }
	const std::vector<Reproduction> Tail = Recorded.Tail(300);
	REQUIRE(!Tail.empty());
	EXPECT_EQ(Tail.front().Start.X, 9000.0);
	EXPECT_EQ(Tail.front().Steps(), std::uint64_t(30));
}

TEST(TapeStartsOnlyWhereAPlayerCanStand)
{
	Tape Recorded;
	const double Bad = std::nan("");
	for (int I = 0; I < 50; ++I) { Recorded.Record(Held(3), {0, 0, 1000.0 - I}, false); }
	for (int I = 0; I < 50; ++I) { Recorded.Record(Held(3), {Bad, 0, 0}, true); }
	EXPECT(Recorded.Tail(300).empty());
	Recorded.Record(Held(3), {5, 6, 7}, true);
	REQUIRE(Recorded.Tail(300).size() == 1);
	EXPECT(Recorded.Tail(300).front().Start == (Vec3{5, 6, 7}));
}

TEST(TapeDecoderSurvivesDamagedBytes)
{
	Tape Recorded;
	Rng Random(5);
	for (int I = 0; I < 400; ++I) { Recorded.Record(Held(Random.Below(33), Random.Below(64), Random.Below(9000)), {I * 10.0, 0, 0}, true); }
	const std::vector<std::uint8_t> Whole = Recorded.Bytes();
	std::vector<Reproduction> Parts;
	REQUIRE(Tape::Decode(Whole, Parts));
	EXPECT_EQ(Parts.size(), std::size_t(20));
	int Refused = 0;
	for (int Try = 0; Try < 20000; ++Try)
	{
		std::vector<std::uint8_t> Damaged = Whole;
		if (Try % 2) { Damaged.resize(std::size_t(Random.Below(int(Damaged.size())))); }
		for (int Hit = Random.Below(6); Hit >= 0 && !Damaged.empty(); --Hit) { Damaged[std::size_t(Random.Below(int(Damaged.size())))] = std::uint8_t(Random.Below(256)); }
		Refused += !Tape::Decode(Damaged, Parts);
		for (const Reproduction& Part : Parts)
		{
			if (!IsSane(Part.Start)) { EXPECT(IsSane(Part.Start)); }
			for (const Segment& Each : Part.Segments)
			{
				if (Each.Input.Move > 32 || Each.Steps == 0) { EXPECT(Each.Input.Move <= 32 && Each.Steps > 0); }
			}
		}
	}
	EXPECT(Refused > 5000);
	const std::vector<std::uint8_t> Endless(64, 0xff);
	EXPECT(!Tape::Decode(Endless, Parts));
	EXPECT(Tape::Decode({}, Parts) && Parts.empty());
}

TEST(ReducerFindsTheFewStepsThatMatter)
{
	// The problem needs a jump of three steps, later a crouch of two, and a walk between them that ends far enough east.
	const Oracle Shows = [](const Reproduction& Way)
	{
		int Stage = 0;
		std::uint32_t Run = 0;
		double East = 0;
		for (const Segment& Part : Way.Segments)
		{
			const bool bWanted = Stage == 0 ? (Part.Input.Buttons & ButtonJump) != 0 : Stage == 1 ? East > 400 && (Part.Input.Buttons & ButtonCrouch) : false;
			East += Stage == 1 && Part.Input.Move ? 40 * std::cos(Part.Input.MoveYaw() / DegreesPerRadian) * Part.Steps : 0;
			Run = bWanted ? Run + Part.Steps : 0;
			if (bWanted && Run >= (Stage == 0 ? 3u : 2u))
			{
				++Stage;
				Run = 0;
			}
		}
		return Stage == 2;
	};
	int Solved = 0, Most = 0;
	for (std::uint64_t Seed = 1; Seed <= 60; ++Seed)
	{
		const Reproduction Long = RandomPlay(Seed, 80);
		if (!Shows(Long)) { continue; }
		const Reducer Search = Reduced({Long}, Shows);
		++Solved;
		EXPECT(Search.Reproduced());
		EXPECT(Shows(Search.Best()));
		EXPECT(IsMinimal(Search.Best(), Shows));
		EXPECT(Search.Best().Segments.size() <= 6);
		EXPECT(Search.Best().Steps() <= 24);
		EXPECT_EQ(Search.FinalShown(), 3);
		Most = std::max(Most, Search.Replays());
	}
	EXPECT(Solved >= 20);
	EXPECT(Most < 200);
	std::printf("NOTE reducer: %d recordings of about 520 steps reduced to 24 steps or fewer with at most %d replays each\n", Solved, Most);
}

TEST(ReducerPrefersALaterStart)
{
	std::vector<Reproduction> Starts;
	for (int I = 0; I < 10; ++I)
	{
		Starts.push_back({{I * 400.0, 0, 0}, {{Held(1), std::uint32_t(100 - 10 * I)}}});
	}
	const Oracle Shows = [](const Reproduction& Way) { return std::fabs(Walk(Way).X - 4000) < 100; };
	const Reducer Search = Reduced(Starts, Shows);
	EXPECT_EQ(Search.Best().Start.X, 3600.0);
	EXPECT(IsMinimal(Search.Best(), Shows));
	EXPECT(Search.Best().Steps() <= 8);
}

TEST(ReducerIsHonestAboutWhatDoesNotReproduce)
{
	const Reproduction Long = RandomPlay(3, 50);
	const Reducer Never = Reduced({Long}, [](const Reproduction&) { return false; });
	EXPECT(!Never.Reproduced());
	EXPECT_EQ(Never.Replays(), 3);
	EXPECT(Never.Best().Segments == Long.Segments); // The full recording is kept.
	const Reducer Nothing = Reduced({}, [](const Reproduction&) { return true; });
	EXPECT(Nothing.Done() && !Nothing.Reproduced());

	// A problem that shows up two times in three: the number of final replays that showed it must say so.
	int Shown = 0, Tried = 0;
	for (std::uint64_t Seed = 1; Seed <= 200; ++Seed)
	{
		Rng Luck(Seed);
		const Reducer Flaky = Reduced({RandomPlay(Seed, 30)}, [&](const Reproduction& Way) { return Way.Steps() > 0 && Luck.Unit() < 0.67; });
		Shown += Flaky.FinalShown();
		Tried += Flaky.FinalTried();
	}
	EXPECT_NEAR(double(Shown) / Tried, 0.67, 0.07);
}

TEST(ReducerKeepsToItsBudget)
{
	const Oracle Shows = [](const Reproduction& Way) { return Way.Steps() > 50; };
	const Reducer Search = Reduced({RandomPlay(9, 100)}, Shows, 20);
	EXPECT(Search.Done());
	EXPECT(Search.Replays() <= 23); // Three more to confirm the result.
	EXPECT(Shows(Search.Best()));
}

TEST(DescriptionCanBeFollowedByAPerson)
{
	Reproduction Way{{100, -200, 300}, {{Held(1), 5}, {Held(1, 0, 900), 5}, {Held(9, ButtonJump | ButtonSprint), 12}, {Held(0, ButtonInteract), 1}}};
	EXPECT_EQ(Describe(Way, 0.1), std::string("Stand at (100, -200, 300), then move toward yaw 0 for 1.0 s, then move toward yaw 90 + jump + sprint for 1.2 s, then stand still + interact for 0.1 s."));
}
