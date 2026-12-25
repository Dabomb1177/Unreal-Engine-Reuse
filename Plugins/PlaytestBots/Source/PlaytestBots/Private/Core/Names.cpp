#include "Core/Names.h"

#include <algorithm>
#include <cstdint>

namespace reuse::playtestbots
{
namespace
{
bool IsDigit(char Letter) { return Letter >= '0' && Letter <= '9'; }
bool IsHex(char Letter) { return IsDigit(Letter) || (Letter >= 'A' && Letter <= 'F') || (Letter >= 'a' && Letter <= 'f'); }
bool IsUpper(char Letter) { return Letter >= 'A' && Letter <= 'Z'; }
bool IsLetter(char Letter) { return IsUpper(Letter) || (Letter >= 'a' && Letter <= 'z') || std::uint8_t(Letter) >= 128; }
}

std::string PlainName(std::string_view Name)
{
	// Members of Blueprint structs are stored with a number and an id behind the name.
	constexpr std::size_t IdLength = 32;
	if (Name.size() > IdLength + 1 && Name[Name.size() - IdLength - 1] == '_' && std::all_of(Name.end() - IdLength, Name.end(), IsHex))
	{
		std::string_view Front = Name.substr(0, Name.size() - IdLength - 1);
		while (!Front.empty() && IsDigit(Front.back())) { Front.remove_suffix(1); }
		Name = !Front.empty() && Front.back() == '_' ? Front.substr(0, Front.size() - 1) : Name;
	}
	if (Name.size() > 1 && Name[0] == 'b' && IsUpper(Name[1]))
	{
		Name.remove_prefix(1);
	}
	std::string Result;
	for (const char Letter : Name)
	{
		if (IsLetter(Letter) || IsDigit(Letter))
		{
			Result += IsUpper(Letter) ? char(Letter - 'A' + 'a') : Letter;
		}
	}
	return Result;
}

bool ReturnsValue(std::string_view Function, std::string_view Value)
{
	const std::string Name = PlainName(Function), Wanted = PlainName(Value);
	return !Wanted.empty() && (Name == Wanted || Name == "get" + Wanted || Name == "is" + Wanted);
}

bool IsActionFor(std::string_view Asset, std::string_view Button)
{
	const std::string Name = PlainName(Asset), Wanted = PlainName(Button);
	return !Wanted.empty() && (Name == Wanted || Name == "ia" + Wanted || Name == "inputaction" + Wanted || Name == "iainput" + Wanted);
}
}
