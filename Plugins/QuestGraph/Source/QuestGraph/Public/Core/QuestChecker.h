#pragma once

#include "Core/QuestMachine.h"

/**
 * Finds out before anyone plays whether players can get stuck, by trying everything that players, the game,
 * chance and timers can do, in every order.
 */
namespace reuse::questgraph
{
struct CheckOptions
{
	int MaxStates = 300000; // for each quest; the actions tried are limited too, to 40 for each of these
	int MaxMegabytes = 512; // for the states of one quest
	int MaxProblems = 20;   // dead ends listed for each quest
	bool bRaces = true;
	int OnlyQuest = None;
};

enum class Act : std::uint8_t { Begin, Event, SetFact, Timer, Join, Leave, Wait };

/** A value that a fact takes; Player is a slot, or None for a shared fact. */
struct FactValue
{
	int Fact = None, Player = None;
	std::int32_t Value = 0;
};

/** One thing that happens. A trace can be played back on a Machine exactly as written. */
struct TraceStep
{
	Act Kind = Act::Begin;
	int Index = None;       // event, fact, or timer (step * 2, plus 1 for the window of a crowd)
	int Player = None;      // slot
	std::int32_t Value = 0; // of a fact, the number of players at the beginning, or the milliseconds of a wait
	int Times = 1;
	std::int64_t AtMs = 0;
	std::vector<FactValue> Rolls; // what facts became by chance
	std::string Text;
};

struct Problem
{
	enum class What : std::uint8_t
	{
		DeadEnd,       // the quest can no longer be finished although it has not failed
		NeverReached,  // no way of playing starts, or finishes, this step
		Contradiction, // a condition that no values can meet
		RewardTwice,   // the same thing can be earned from two lines; the second one gives nothing
		Race,          // two players act at the same moment and the order decides
		Endless,       // steps and quests keep changing each other
		NeverHolds,    // a condition that is possible in itself, but never holds when it matters
		Unused         // a fact or an event that makes no difference to anything
	};
	What Kind = What::DeadEnd;
	bool bError = true; // otherwise a warning
	int Quest = None, Step = None;
	int Line = 0, Column = 0;
	std::string Message;
	/** The shortest way there. Changes that the game can make at any time are listed but not counted. */
	std::vector<TraceStep> Trace;
	int Length = 0;
};

struct CheckReport
{
	/** False when a limit was reached. The problems listed are real even then, but there may be others. */
	bool bComplete = true;
	std::vector<std::string> Limits; // which limits were reached
	std::int64_t States = 0, Actions = 0;
	std::vector<Problem> Problems;
	int NotShown = 0; // dead ends beyond MaxProblems

	bool Passed() const;
	/** For people and agents to read. */
	std::string Text(const Program& P, std::string_view File) const;
};

const char* NameOf(Problem::What Kind);

CheckReport Check(const std::shared_ptr<const Program>& Quests, const CheckOptions& Options = {});

/** Looks ahead from a running game. */
struct Outlook
{
	enum class Answer : std::uint8_t { Yes, No, Unclear };
	/** Whether the quest can still be completed. Unclear if MaxStates was not enough to tell. */
	Answer CanFinish = Answer::Unclear;
	/** The shortest way to finish the next step that the quest needs, and that step. Empty if none was found. */
	std::vector<TraceStep> Next;
	int NextStep = None;
};
Outlook LookAhead(const Machine& Now, int Quest, int MaxStates = 20000);

/**
 * A hint for the next step the quest needs: first the hints written for it, one for each Level from 0 on, then
 * exactly what to do next.
 */
std::string MakeHint(const Machine& Now, int Quest, int Level, int MaxStates = 20000);
}
