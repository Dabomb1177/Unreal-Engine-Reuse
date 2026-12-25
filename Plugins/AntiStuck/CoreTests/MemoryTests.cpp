// What characters learn about places, and the report about them.
#include "Sim.h"
#include "coretest.h"

#include <cctype>
#include <cstring>

using namespace sim;

namespace
{
const Vec East{1, 0, 0};

/** Just enough of a JSON reader to know that the report is one, and to count its values. */
struct Json
{
	const std::string& S;
	std::size_t At = 0;
	int Numbers = 0, Strings = 0, Objects = 0;
	bool bGood = true;

	void Space() { while (At < S.size() && std::strchr(" \t\n", S[At])) { ++At; } }
	bool Eat(char C) { Space(); if (At < S.size() && S[At] == C) { ++At; return true; } return false; }
	void Need(char C) { bGood = Eat(C) && bGood; }
	void String()
	{
		Need('"');
		for (; bGood && At < S.size() && S[At] != '"'; ++At)
		{
			bGood = static_cast<unsigned char>(S[At]) >= 0x20;
			if (S[At] == '\\')
			{
				++At;
				bGood = At + 1 < S.size() && std::strchr("\"\\u", S[At]);
				if (S[At] == 'u') { At += 4; }
			}
		}
		Need('"');
		++Strings;
	}
	void Value()
	{
		Space();
		const char C = At < S.size() ? S[At] : 0;
		if (C == '"') { String(); }
		else if (Eat('{'))
		{
			++Objects;
			if (Eat('}')) { return; }
			do { Space(); String(); Need(':'); Value(); } while (bGood && Eat(','));
			Need('}');
		}
		else if (Eat('['))
		{
			if (Eat(']')) { return; }
			do { Value(); } while (bGood && Eat(','));
			Need(']');
		}
		else
		{
			const std::size_t Start = At;
			if (S[At] == '-') { ++At; }
			const std::size_t Digits = At;
			while (At < S.size() && std::isdigit(static_cast<unsigned char>(S[At]))) { ++At; }
			bGood = bGood && At > Digits && (S[Digits] != '0' || At == Digits + 1);
			if (At < S.size() && S[At] == '.') { ++At; bGood = bGood && std::isdigit(static_cast<unsigned char>(S[At])); ++At; }
			bGood = bGood && At > Start;
			++Numbers;
		}
	}
	bool Read() { Value(); Space(); return bGood && At == S.size(); }
};
}

TEST(APlaceIsAPointAndADirection)
{
	PlaceMemory Places;
	const PlaceId A = Places.Confirm({0, 0, 0}, East, Cause::Wall, 1);
	EXPECT_EQ(Places.Confirm({40, 30, 10}, {0.9, 0.3, 0}, Cause::Wall, 2).Index, A.Index);
	EXPECT(Places.Confirm({0, 0, 0}, {-1, 0, 0}, Cause::Wall, 3).Index != A.Index);	// The other side.
	EXPECT(Places.Confirm({0, 0, 300}, East, Cause::Wall, 3).Index != A.Index);		// The floor above.
	EXPECT(Places.Confirm({250, 0, 0}, East, Cause::Wall, 3).Index != A.Index);
	EXPECT_EQ(Places.Num(), 4);
	EXPECT_EQ(Places.Get(A)->TimesStuck, 2);
	EXPECT_EQ(Places.Get(A)->FirstSeen, 1.0);
	EXPECT_EQ(Places.Get(A)->LastSeen, 2.0);

	// The most frequent cause counts, not the last one.
	Places.Confirm({0, 0, 0}, East, Cause::CrowdJam, 4);
	EXPECT_EQ(int(Places.Get(A)->Why), int(Cause::Wall));
	Places.Confirm({0, 0, 0}, East, Cause::CrowdJam, 5);
	Places.Confirm({0, 0, 0}, East, Cause::CrowdJam, 6);
	EXPECT_EQ(int(Places.Get(A)->Why), int(Cause::CrowdJam));
}

TEST(ItLearnsAndLearnsAgain)
{
	PlaceMemory Places;
	const PlaceId Id = Places.Confirm({}, East, Cause::LowObstacle, 0);
	EXPECT_EQ(Places.Expect(Id, Action::Hop, 0.6), 0.6);
	EXPECT(!Places.HasWayOut(Id));
	Places.Learn(Id, Action::SteerClear, false, nullptr);
	EXPECT(Places.Expect(Id, Action::SteerClear, 0.7) < Places.Expect(Id, Action::Hop, 0.6));
	Places.Learn(Id, Action::Hop, true, nullptr);
	EXPECT(Places.Expect(Id, Action::Hop, 0.6) > 0.7);
	EXPECT(Places.HasWayOut(Id));

	// A hundred successes, and then the place changes: a few failures must be enough.
	for (int I = 0; I < 100; ++I) { Places.Learn(Id, Action::Hop, true, nullptr); }
	int Failures = 0;
	while (Places.Expect(Id, Action::Hop, 0.6) > 0.5 && Failures < 100) { Places.Learn(Id, Action::Hop, false, nullptr); ++Failures; }
	EXPECT(Failures >= 2 && Failures <= 6);

	// Relocation is a last resort and never a reason to act early.
	const PlaceId Other = Places.Confirm({500, 0, 0}, East, Cause::Wall, 0);
	for (int I = 0; I < 5; ++I) { Places.Learn(Other, Action::Relocate, true, nullptr); }
	EXPECT(!Places.HasWayOut(Other));
}

TEST(RoutesThroughABadPlaceAreRecognized)
{
	PlaceMemory Places;
	const PlaceId Id = Places.Confirm({0, 0, 0}, East, Cause::Wall, 0);
	Places.Describe(Id, 0, 45, 200, 50, "");
	EXPECT(Places.Crosses(Id, {{-300, 0, 0}, {300, 0, 0}}));
	EXPECT(Places.Crosses(Id, {{-300, 150, 0}, {300, 150, 0}}));	// It is wide to the left,
	EXPECT(!Places.Crosses(Id, {{-300, -150, 0}, {300, -150, 0}}));	// and not to the right.
	EXPECT(!Places.Crosses(Id, {{300, 0, 0}, {-300, 0, 0}}));		// The way back is no problem.
	EXPECT(!Places.Crosses(Id, {{-300, 0, 300}, {300, 0, 300}}));	// Nor is the floor above.
	EXPECT(!Places.Crosses(Id, {{-300, 0, 0}, {0, 0, 0}, {0, 400, 0}, {300, 400, 0}, {300, 0, 0}}));
	EXPECT(!Places.Crosses(Id, {}));
	EXPECT(!Places.Crosses(Id, {{0, 0, 0}}));
	EXPECT_EQ(Places.RouteCost({{0, 500, 0}, {300, 500, 0}}), 300.0);
	EXPECT(Places.RouteCost({{-300, 0, 0}, {300, 0, 0}}) >= 1000);
}

TEST(AFullMemoryForgetsTheLeastUsefulPlace)
{
	PlaceMemory Places(50);
	PlaceId Busy;
	for (int I = 0; I < 10; ++I) { Busy = Places.Confirm({-5000, 0, 0}, East, Cause::Wall, I); }
	std::vector<PlaceId> Ids;
	for (int I = 0; I < 5000; ++I) { Ids.push_back(Places.Confirm({I * 300.0, 0, 0}, East, Cause::Wall, 10 + I)); }
	EXPECT_EQ(Places.Num(), 50);
	REQUIRE(Places.Get(Busy) != nullptr);
	EXPECT_EQ(Places.Get(Busy)->TimesStuck, 10);
	EXPECT(Places.Get(Ids.front()) == nullptr);
	EXPECT(Places.Get(Ids.back()) != nullptr);

	// What is forgotten stays forgotten, whatever is done with its id.
	const std::string Before = Places.Report("Map");
	for (const PlaceId Id : {Ids.front(), PlaceId{}, PlaceId{50, 1}, PlaceId{2147483647, 0}, PlaceId{-7, 3}})
	{
		Places.Learn(Id, Action::Hop, true, nullptr);
		Places.NoteEnd(Id, true);
		Places.Describe(Id, 1, 1, 1, 1, "x");
		EXPECT(!Places.HasWayOut(Id));
		EXPECT(!Places.Crosses(Id, {{-300, 0, 0}, {300, 0, 0}}));
		EXPECT_EQ(Places.Expect(Id, Action::Hop, 0.4), 0.4);
	}
	EXPECT(Before == Places.Report("Map"));
}

TEST(TheReportIsJsonWhateverIsInIt)
{
	PlaceMemory Places;
	const std::string Nothing = Places.Report("Empty");
	EXPECT(Json{Nothing}.Read());
	EXPECT(Nothing.find("\"spots\": []") != std::string::npos);

	const PlaceId Seldom = Places.Confirm({-0.04, -0.5, 1234567.89}, {0, -1, 0}, Cause::Embedded, 0.25);
	Places.Learn(Seldom, Action::BackOff, true, nullptr);
	PlaceId Often;
	for (int I = 0; I < 3; ++I) { Often = Places.Confirm({1500.25, -20, 0}, East, Cause::LowObstacle, 60 + I); }
	Places.Describe(Often, 95, 45, 0, 0, "Rail\"ing\\ \n\x01 Gel\xc3\xa4nder");
	Places.Learn(Often, Action::Hop, true, nullptr);
	Places.Learn(Often, Action::Hop, false, nullptr);
	Places.NoteEnd(Often, true);
	Places.Confirm({std::nan(""), HUGE_VAL, -1e300}, {std::nan(""), 0, 0}, Cause::Unexplained, std::nan(""));

	const std::string Text = Places.Report("Main\\Line \"1\"");
	Json Reader{Text};
	EXPECT(Reader.Read());
	EXPECT_EQ(Reader.Objects, 1 + 3 * 2 + 2);
	const auto Has = [&Text](const char* Part)
	{
		if (Text.find(Part) == std::string::npos) { coretest::Fail(__FILE__, __LINE__, std::string("missing ") + Part + " in " + Text); }
	};
	Has("\"map\": \"Main\\\\Line \\\"1\\\"\"");
	Has("\"location\": [1500.3, -20, 0], \"cause\": \"LowObstacle\", \"heading_degrees\": 0, \"times_stuck\": 3, \"times_freed\": 1");
	Has("\"obstacle_height_cm\": 95, \"character_step_height_cm\": 45, \"obstacle\": \"Rail\\\"ing\\\\ \\u000a\\u0001 Gel\xc3\xa4nder\"");
	Has("\"actions\": {\"Hop\": {\"tried\": 2, \"worked\": 1}}");
	Has("\"location\": [0, -0.5, 1234567.9]");
	Has("\"heading_degrees\": -90");
	EXPECT(Text.find("LowObstacle") < Text.find("Embedded"));	// The worst place comes first.
	EXPECT(Text.find("nan") == std::string::npos && Text.find("inf") == std::string::npos);
}
