#include "Core/BlackBoxJson.h"

#include "Core/BlackBoxBytes.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <numeric>
#include <utility>

namespace reuse::blackbox
{
void Json::Separate()
{
	if (!Text.empty() && Text.back() != '{' && Text.back() != '[' && Text.back() != ':')
	{
		Text += ',';
	}
}

void Json::Quote(std::string_view V)
{
	Text += '"';
	for (const char C : V)
	{
		if (C == '"' || C == '\\')
		{
			Text += '\\';
			Text += C;
		}
		else if (std::uint8_t(C) < 0x20)
		{
			char Escape[8];
			std::snprintf(Escape, sizeof(Escape), "\\u%04x", unsigned(C));
			Text += Escape;
		}
		else
		{
			Text += C;
		}
	}
	Text += '"';
}

Json& Json::Key(std::string_view Name)
{
	Separate();
	Quote(Name);
	Text += ':';
	return *this;
}

Json& Json::String(std::string_view V)
{
	Separate();
	Quote(V);
	return *this;
}

Json& Json::Number(std::int64_t V)
{
	return Raw(std::to_string(V));
}

Json& Json::Number(double V)
{
	if (!std::isfinite(V))
	{
		return Null();
	}
	char Digits[40];
	for (const int Precision : {15, 16, 17}) // the shortest that reads back as the same number
	{
		std::snprintf(Digits, sizeof(Digits), "%.*g", Precision, V);
		if (std::strtod(Digits, nullptr) == V)
		{
			break;
		}
	}
	std::replace(Digits, Digits + sizeof(Digits), ',', '.'); // some locales write a comma
	return Raw(Digits);
}

std::string Clock(TimeUs Time)
{
	const std::uint64_t Ms = (Time < 0 ? std::uint64_t(0) - std::uint64_t(Time) : std::uint64_t(Time)) / 1000;
	const unsigned long long Hours = Ms / 3600000, Minutes = Ms / 60000 % 60, Seconds = Ms / 1000 % 60, Rest = Ms % 1000;
	char Digits[48];
	if (Hours)
	{
		std::snprintf(Digits, sizeof(Digits), "%llu:%02llu:%02llu.%03llu", Hours, Minutes, Seconds, Rest);
	}
	else
	{
		std::snprintf(Digits, sizeof(Digits), "%llu:%02llu.%03llu", Minutes, Seconds, Rest);
	}
	return (Time < 0 ? "-" : "") + std::string(Digits);
}

std::string Suggest(std::string_view Wrong, std::span<const std::string> Candidates)
{
	const std::string A = LowerCase(Wrong);
	std::string Best;
	std::size_t BestDistance = std::max<std::size_t>(2, A.size() / 3) + 1;
	std::vector<std::size_t> Row;
	for (const std::string& Candidate : Candidates)
	{
		const std::string B = LowerCase(Candidate);
		Row.resize(B.size() + 1);
		std::iota(Row.begin(), Row.end(), std::size_t(0));
		for (std::size_t I = 0; I < A.size(); ++I)
		{
			std::size_t Diagonal = std::exchange(Row[0], I + 1);
			for (std::size_t J = 0; J < B.size(); ++J)
			{
				const std::size_t Replace = Diagonal + (A[I] != B[J]);
				Diagonal = Row[J + 1];
				Row[J + 1] = std::min({Replace, Row[J] + 1, Row[J + 1] + 1});
			}
		}
		if (Row.back() < BestDistance && Row.back() < std::max(A.size(), B.size()))
		{
			BestDistance = Row.back();
			Best = Candidate;
		}
	}
	return Best;
}
}
