#pragma once

#include "Core/BlackBoxTypes.h"

namespace reuse::blackbox
{
/** Writes JSON front to back. Commas take care of themselves. */
class Json
{
public:
	Json& Open(char Bracket) { Separate(); Text += Bracket; return *this; }
	Json& Close(char Bracket) { Text += Bracket; return *this; }
	Json& Key(std::string_view Name);
	Json& String(std::string_view V);
	Json& Number(double V); // null when it is not a finite number
	Json& Number(std::int64_t V);
	Json& Number(std::uint64_t V) { return Number(std::int64_t(V)); }
	Json& Number(int V) { return Number(std::int64_t(V)); }
	Json& Number(std::uint32_t V) { return Number(std::int64_t(V)); }
	Json& Bool(bool V) { return Raw(V ? "true" : "false"); }
	Json& Null() { return Raw("null"); }
	/** Something that already is JSON. */
	Json& Raw(std::string_view V) { Separate(); Text += V; return *this; }

	std::string Text;

private:
	void Separate();
	void Quote(std::string_view V);
};

/** 750.25 s is "12:30.250"; from one hour on "1:02:03.000". */
std::string Clock(TimeUs Time);

/** The candidate that Wrong is most likely a misspelling of, or an empty text. */
std::string Suggest(std::string_view Wrong, std::span<const std::string> Candidates);
}
