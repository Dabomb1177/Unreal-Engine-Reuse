#include "Core/BlackBoxBytes.h"

#include <algorithm>

namespace reuse::blackbox
{
namespace
{
bool IsDigit(char C) { return C >= '0' && C <= '9'; }
bool IsHex(char C) { return IsDigit(C) || (LowerCase(C) >= 'a' && LowerCase(C) <= 'f'); }
/** Letters outside ASCII count as letters, so a name is not found inside a longer one. */
bool IsWord(char C) { return IsDigit(C) || (LowerCase(C) >= 'a' && LowerCase(C) <= 'z') || std::uint8_t(C) >= 0x80; }
bool IsMail(char C) { return IsWord(C) || C == '.' || C == '-' || C == '_' || C == '+'; }

template <class Test>
std::size_t RunLength(std::string_view T, Test Allowed)
{
	return std::size_t(std::find_if_not(T.begin(), T.end(), Allowed) - T.begin());
}

/** Length of "1.2.3.4", with its port if it has one, at the start of the text. */
std::size_t AddressV4(std::string_view T)
{
	std::size_t At = 0;
	for (int Part = 0; Part < 4; ++Part)
	{
		if (Part > 0 && (At >= T.size() || T[At++] != '.'))
		{
			return 0;
		}
		const std::size_t Digits = RunLength(T.substr(std::min(At, T.size())), IsDigit);
		if (Digits < 1 || Digits > 3 || (Digits == 3 && T.substr(At, 3) > "255"))
		{
			return 0;
		}
		At += Digits;
	}
	if (At < T.size() && T[At] == ':')
	{
		const std::size_t Port = RunLength(T.substr(At + 1), IsDigit);
		At += Port ? Port + 1 : 0;
	}
	return At < T.size() && IsWord(T[At]) ? 0 : At;
}

/** An address needs a digit and either "::" or seven colons, so C++ names such as Face::Add stay. */
std::size_t AddressV6(std::string_view T)
{
	std::size_t Size = RunLength(T, [](char C) { return IsHex(C) || C == ':'; });
	const std::string_view A = T.substr(0, Size);
	const auto Colons = std::count(A.begin(), A.end(), ':');
	const bool bShape = Colons == 7 || (Colons >= 2 && A.find("::") != A.npos);
	const bool bDigit = std::any_of(A.begin(), A.end(), IsDigit);
	if (bShape && Size < T.size() && T[Size] == '.')
	{
		const std::size_t Tail = A.rfind(':') + 1; // ::ffff:192.168.1.20
		const std::size_t Rest = AddressV4(T.substr(Tail));
		Size = Rest ? Tail + Rest : Size;
	}
	return bShape && bDigit && (Size == T.size() || !IsWord(T[Size])) ? Size : 0;
}

/** Runs of hexadecimal digits of these lengths, with this character between them. */
template <std::size_t Count>
std::size_t HexGroups(std::string_view T, char Between, const std::size_t (&Lengths)[Count])
{
	std::size_t At = 0;
	for (std::size_t I = 0; I < Count; ++I)
	{
		if ((I > 0 && (At >= T.size() || T[At++] != Between)) || RunLength(T.substr(std::min(At, T.size())), IsHex) != Lengths[I])
		{
			return 0;
		}
		At += Lengths[I];
	}
	return At < T.size() && (IsWord(T[At]) || T[At] == Between) ? 0 : At;
}

/** The address of a network adapter: 00:1A:2B:3C:4D:5E. */
std::size_t AdapterAddress(std::string_view T)
{
	constexpr std::size_t Pairs[] = {2, 2, 2, 2, 2, 2};
	const std::size_t Size = HexGroups(T, ':', Pairs);
	return Size ? Size : HexGroups(T, '-', Pairs);
}

/** Account numbers of the common platforms: long decimal or hexadecimal numbers, and the ways Steam writes its own. */
std::size_t AccountNumber(std::string_view T)
{
	const auto Whole = [&](std::size_t Size) { return Size && (Size == T.size() || !IsWord(T[Size])) ? Size : 0; };
	if (const std::size_t Hex = RunLength(T, IsHex); Hex >= 32)
	{
		return Whole(Hex);
	}
	if (const std::size_t Digits = RunLength(T, IsDigit); Digits >= 15)
	{
		return Whole(Digits);
	}
	constexpr std::size_t Guid[] = {8, 4, 4, 4, 12};
	if (const std::size_t Size = HexGroups(T, '-', Guid))
	{
		return Size;
	}
	if (SameText(T.substr(0, 2), "0x"))
	{
		// A pointer has as many digits, but not these first ones.
		const std::size_t Zeros = 2 + RunLength(T.substr(2), [](char C) { return C == '0'; });
		return T.substr(Zeros, 6) == "110000" && RunLength(T.substr(Zeros), IsHex) == 15 ? Whole(Zeros + 15) : 0;
	}
	if (const bool bLong = SameText(T.substr(0, 6), "STEAM_"); bLong || T.starts_with("U:1:"))
	{
		const std::size_t Start = bLong ? 6 : 0;
		const std::size_t Size = Start + RunLength(T.substr(Start), [](char C) { return IsDigit(C) || C == ':' || C == 'U'; });
		return Size > Start + 6 ? Whole(Size) : 0;
	}
	return 0;
}

/** If a home folder's name starts here, its length. Windows names may contain spaces and apostrophes. */
std::size_t HomeFolder(std::string_view Before, std::string_view T)
{
	const auto IsSlash = [](char C) { return C == '/' || C == '\\'; };
	std::size_t Slashes = 0; // two when the text was written for a program
	while (Slashes < Before.size() && IsSlash(Before[Before.size() - 1 - Slashes]))
	{
		++Slashes;
	}
	if (Slashes == 0 || Slashes > 2 || T.empty() || IsSlash(T[0]))
	{
		return 0;
	}
	Before.remove_suffix(Slashes);
	const bool bHome = Before.ends_with("home"); // in lower case, unlike a folder of the game
	if (!bHome && (Before.size() < 5 || !SameText(Before.substr(Before.size() - 5), "Users")))
	{
		return 0;
	}
	Before.remove_suffix(bHome ? 4 : 5);
	if (Before.empty() || !IsSlash(Before.back()))
	{
		return 0;
	}
	// The name reaches to the next slash or closing quote. In front of anything else it is one word, or a message
	// that goes on after the name would be lost.
	std::size_t End = 0;
	const auto IsApostrophe = [&](std::size_t I) { return T[I] == '\'' && I + 1 < T.size() && IsWord(T[I + 1]); };
	while (End < T.size() && End < 64 && (T.substr(End, 1).find_first_of("/\\\"'\n:<>|") == T.npos || IsApostrophe(End)))
	{
		++End;
	}
	const auto IsOpen = [&](char Quote) { return (Quote == '"' || Quote == '\'') && std::count(Before.begin(), Before.end(), Quote) % 2 == 1; };
	const bool bClosed = End < T.size() && (IsSlash(T[End]) || IsOpen(T[End]));
	return bClosed ? End : RunLength(T, [](char C) { return std::string_view(" \"'\n:,;<>|/\\").find(C) == std::string_view::npos; });
}
}

std::string Scrub(std::string_view Text, std::span<const std::string> PlayerNames)
{
	std::string Result;
	Result.reserve(Text.size());
	std::size_t At = 0;
	while (At < Text.size())
	{
		const std::string_view Rest = Text.substr(At);
		std::size_t Size = 0;
		const char* With = "";
		const auto Try = [&](std::size_t Found, const char* Replacement)
		{
			if (!Size && Found)
			{
				Size = Found;
				With = Replacement;
			}
		};
		Try(HomeFolder(Text.substr(0, At), Rest), "<user>");
		const bool bInsideWord = At > 0 && IsWord(Text[At - 1]);
		for (const std::string& Name : PlayerNames)
		{
			// A name is not found inside a longer word, but "[A]Bob" may follow one and "Bob*" may be followed by one.
			if (!Name.empty() && !(bInsideWord && IsWord(Name[0])) && SameText(Rest.substr(0, Name.size()), Name)
				&& !(IsWord(Name.back()) && Name.size() < Rest.size() && IsWord(Rest[Name.size()])))
			{
				Try(Name.size(), "<player>");
			}
		}
		if (!bInsideWord)
		{
			Try(AddressV6(Rest), "<address>");
			Try(AdapterAddress(Rest), "<address>");
			if (At == 0 || Text[At - 1] != '.')
			{
				Try(AddressV4(Rest), "<address>");
			}
			Try(AccountNumber(Rest), "<account>");
			if (IsWord(Rest[0]))
			{
				const std::size_t User = RunLength(Rest, IsMail);
				if (User < Rest.size() && Rest[User] == '@')
				{
					const std::size_t Host = RunLength(Rest.substr(User + 1), IsMail);
					Try(Rest.substr(User + 1, Host).find('.') != Rest.npos ? User + 1 + Host : 0, "<mail>");
				}
			}
		}
		if (Size)
		{
			Result += With;
			At += Size;
		}
		else
		{
			// Skipping the whole word keeps long texts linear; nothing but a name starts inside one.
			const std::size_t Word = IsWord(Rest[0]) ? RunLength(Rest, IsWord) : 1;
			Result += Rest.substr(0, Word);
			At += Word;
		}
	}
	return Result;
}

std::string CleanName(std::string_view Name)
{
	std::string Result(Name.substr(0, 64));
	for (char& C : Result)
	{
		if (!IsWord(C) || std::uint8_t(C) >= 0x80)
		{
			C = '_';
		}
	}
	if (Result.empty() || IsDigit(Result[0]))
	{
		Result.insert(0, "_");
	}
	return Result;
}
}
