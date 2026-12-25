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
	const std::size_t Size = RunLength(T, [](char C) { return IsHex(C) || C == ':'; });
	const std::string_view A = T.substr(0, Size);
	const auto Colons = std::count(A.begin(), A.end(), ':');
	const bool bShape = Colons == 7 || (Colons >= 2 && A.find("::") != A.npos);
	const bool bDigit = std::any_of(A.begin(), A.end(), IsDigit);
	return bShape && bDigit && (Size == T.size() || !IsWord(T[Size])) ? Size : 0;
}

/** Account numbers of the common platforms: long decimal numbers and 32 hexadecimal digits. */
std::size_t AccountNumber(std::string_view T)
{
	const std::size_t Digits = RunLength(T, IsDigit), Hex = RunLength(T, IsHex);
	const std::size_t Size = Hex == 32 ? Hex : Digits >= 15 ? Digits : 0;
	return Size && (Size == T.size() || !IsWord(T[Size])) ? Size : 0;
}

/** If a home folder's name starts here, its length. Windows names may contain spaces. */
std::size_t HomeFolder(std::string_view Before, std::string_view T)
{
	const auto EndsWith = [&](std::string_view Folder)
	{
		return Before.size() > Folder.size() + 1 && SameText(Before.substr(Before.size() - Folder.size() - 1, Folder.size()), Folder)
			&& (Before[Before.size() - Folder.size() - 2] == '/' || Before[Before.size() - Folder.size() - 2] == '\\');
	};
	if (Before.empty() || (Before.back() != '/' && Before.back() != '\\') || !(EndsWith("Users") || EndsWith("home")))
	{
		return 0;
	}
	const std::size_t End = T.find_first_of("/\\\"'\n:<>|");
	if (End != T.npos && (T[End] == '/' || T[End] == '\\'))
	{
		return End;
	}
	return RunLength(T, [](char C) { return C != ' ' && C != '"' && C != '\'' && C != '\n' && C != ':'; });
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
		if (At == 0 || !IsWord(Text[At - 1]))
		{
			for (const std::string& Name : PlayerNames)
			{
				const bool bWhole = Name.size() >= Rest.size() || !IsWord(Rest[Name.size()]);
				Try(!Name.empty() && SameText(Rest.substr(0, Name.size()), Name) && bWhole ? Name.size() : 0, "<player>");
			}
			Try(AddressV6(Rest), "<address>");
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
