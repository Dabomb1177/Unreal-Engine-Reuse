#include "coretest.h"

#include <chrono>

int main()
{
	std::setvbuf(stdout, nullptr, _IOLBF, 1 << 12);
	for (const coretest::Case& Test : coretest::Cases())
	{
		const int Before = coretest::Failures();
		std::printf("RUN %s\n", Test.Name);
		const auto Start = std::chrono::steady_clock::now();
		Test.Run();
		const auto Ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - Start);
		std::printf("%s %s %lld\n", coretest::Failures() == Before ? "PASS" : "FAIL", Test.Name, (long long)Ms.count());
	}
	return coretest::Failures() ? 1 : 0;
}
