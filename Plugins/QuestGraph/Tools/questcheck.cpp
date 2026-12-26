// Checks quest files without Unreal. Build and use:
//   cd Plugins/QuestGraph
//   clang++ -std=c++20 -O2 -ISource/QuestGraph/Public -ISource/QuestGraph/Private Tools/questcheck.cpp Source/QuestGraph/Private/Core/*.cpp -o questcheck
//   ./questcheck [--states N] file.quest ...
// Exit code 0: every file passed. 1: errors, or not everything could be tried. 2: a file could not be read, or none was named.
#include "Core/QuestChecker.h"
#include "Core/QuestMap.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>

int main(int Count, char** Arguments)
{
	using namespace reuse::questgraph;
	CheckOptions Options;
	int ExitCode = 0, Files = 0;
	for (int I = 1; I < Count; ++I)
	{
		const std::string Name = Arguments[I];
		if (Name == "--states" && I + 1 < Count)
		{
			Options.MaxStates = std::max(1, std::atoi(Arguments[++I]));
			continue;
		}
		++Files;
		std::ifstream File(Name, std::ios::binary);
		if (!File)
		{
			std::printf("%s:1:1: error: cannot read this file\n", Name.c_str());
			ExitCode = 2;
			continue;
		}
		const std::string Text((std::istreambuf_iterator<char>(File)), std::istreambuf_iterator<char>());
		const ParseResult Parsed = Parse(Text);
		for (const ParseError& Mistake : Parsed.Errors)
		{
			std::printf("%s:%d:%d: error: %s\n", Name.c_str(), Mistake.Line, Mistake.Column, Mistake.Message.c_str());
		}
		bool bPassed = false;
		if (Parsed.Quests)
		{
			const CheckReport Report = Check(Parsed.Quests, Options);
			std::fputs(Report.Text(*Parsed.Quests, Name).c_str(), stdout);
			bPassed = Report.Passed();
		}
		if (bPassed)
		{
			std::printf("It takes for granted that the map and the game have:\n");
			for (const std::string& Need : NeedsOf(*Parsed.Quests))
			{
				std::printf("    %s\n", Need.c_str());
			}
		}
		ExitCode = std::max(ExitCode, bPassed ? 0 : 1);
	}
	if (Files == 0)
	{
		std::printf("nothing was checked; use: questcheck [--states N] file.quest ...\n");
		return 2;
	}
	return ExitCode;
}
