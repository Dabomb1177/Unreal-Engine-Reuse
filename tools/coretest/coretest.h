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
}

#define TEST(Name) \
	static void Name(); \
	static const bool Name##_Added = coretest::Add(#Name, &Name); \
	static void Name()

#define EXPECT(Condition) \
	do { if (!(Condition)) coretest::Fail(__FILE__, __LINE__, "expected " #Condition); } while (false)

#define EXPECT_EQ(Actual, Expected) \
	do { const auto& A_ = (Actual); const auto& E_ = (Expected); \
		if (!(A_ == E_)) coretest::Fail(__FILE__, __LINE__, \
			std::string(#Actual " is ") + coretest::Show(A_) + ", expected " + coretest::Show(E_)); } while (false)

#define EXPECT_NEAR(Actual, Expected, Tolerance) \
	do { const double A_ = double(Actual), E_ = double(Expected); \
		if (!(std::fabs(A_ - E_) <= double(Tolerance))) coretest::Fail(__FILE__, __LINE__, \
			std::string(#Actual " is ") + coretest::Show(A_) + ", expected about " + coretest::Show(E_)); } while (false)

/** Stop the test here when going on would crash. */
#define REQUIRE(Condition) \
	do { if (!(Condition)) { coretest::Fail(__FILE__, __LINE__, "required " #Condition); return; } } while (false)
