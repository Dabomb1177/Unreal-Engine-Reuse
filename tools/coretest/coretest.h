// Minimal test header for engine-free plugin cores. The runner supplies main().
#pragma once

#include <cmath>
#include <cstdio>
#include <sstream>
#include <string>
#include <vector>

namespace coretest
{
struct Case { const char* Name; void (*Run)(); };
inline std::vector<Case>& Cases() { static std::vector<Case> All; return All; }
inline int& Failures() { static int Count = 0; return Count; }
inline bool Add(const char* Name, void (*Run)()) { Cases().push_back({Name, Run}); return true; }

inline void Fail(const char* File, int Line, const std::string& Message)
{
	++Failures();
	std::printf("%s:%d:1: error: %s\n", File, Line, Message.c_str());
}

template <class T> std::string Show(const T& Value)
{
	if constexpr (requires(std::ostringstream& S) { S << Value; }) { std::ostringstream S; S << Value; return S.str(); }
	else { return "(value)"; }
}

// Functions rather than macro locals, so temporaries such as std::max(1, X) live long enough.
template <class A, class E>
void ExpectEqual(const A& Actual, const E& Expected, const char* Text, const char* File, int Line)
{
	if (!(Actual == Expected)) { Fail(File, Line, std::string(Text) + " is " + Show(Actual) + ", expected " + Show(Expected)); }
}

inline void ExpectNear(double Actual, double Expected, double Tolerance, const char* Text, const char* File, int Line)
{
	if (!(std::fabs(Actual - Expected) <= Tolerance))
	{
		Fail(File, Line, std::string(Text) + " is " + Show(Actual) + ", expected about " + Show(Expected));
	}
}
}

#define TEST(Name) \
	static void Name(); \
	static const bool Name##_Added = coretest::Add(#Name, &Name); \
	static void Name()

#define EXPECT(Condition) \
	do { if (!(Condition)) coretest::Fail(__FILE__, __LINE__, "expected " #Condition); } while (false)

#define EXPECT_EQ(Actual, Expected) coretest::ExpectEqual((Actual), (Expected), #Actual, __FILE__, __LINE__)

#define EXPECT_NEAR(Actual, Expected, Tolerance) \
	coretest::ExpectNear(double(Actual), double(Expected), double(Tolerance), #Actual, __FILE__, __LINE__)

/** Stop the test here when going on would crash. */
#define REQUIRE(Condition) \
	do { if (!(Condition)) { coretest::Fail(__FILE__, __LINE__, "required " #Condition); return; } } while (false)
