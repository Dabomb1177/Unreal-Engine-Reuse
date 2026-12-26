#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

/** The quest format: what a .quest file means once it has been read and every name in it resolved. */
namespace reuse::questgraph
{
inline constexpr int MaxPlayers = 16;
inline constexpr int None = -1;

enum class FactType : std::uint8_t { Bool, Int, Choice };

struct Fact
{
	std::string Name, Label, Was;
	FactType Type = FactType::Bool;
	bool bPlayer = false; // one value for each player
	bool bWorld = false;  // changed by the game, never by a quest
	bool bSecret = false; // never sent to clients
	bool bChance = false; // it may change, but players cannot count on it
	bool bFromCode = false; // the file says that no trigger on the map sets it
	int Direction = 0;    // 1 only rises, -1 only falls
	std::int32_t Low = 0, High = 1, Default = 0;
	std::vector<std::string> Values; // names of a Choice
	int Quest = None;                // reset whenever this quest starts
	int Index = 0;                   // place among the shared facts, or among the facts of one player
	int Line = 0;
};

enum class Op : std::uint8_t
{
	Const, Not, And, Or,
	Value,       // a fact against a number
	Pair,        // a fact against another fact
	PlayerCount, // players present against a number
	Any, All,    // a condition (Left) over the players present
	Count,       // players for which Left holds, against a number, or against all players if bAgainstAll
	StepDone, StepActive, QuestDone, QuestActive, QuestFailed
};
enum class Cmp : std::uint8_t { Eq, Ne, Lt, Le, Gt, Ge };

struct Node
{
	Op Kind = Op::Const;
	Cmp Compare = Cmp::Eq;
	bool bAgainstAll = false;
	int A = None, B = None; // facts, a step or a quest
	std::int32_t Number = 0;
	int Left = None, Right = None;
	int Line = 0, Column = 0;
};

enum class Target : std::uint8_t { Shared, Actor, Everyone };
enum class Change : std::uint8_t { Set, Add, Random };

struct Effect
{
	int Fact = None;
	Target Who = Target::Shared;
	Change How = Change::Set;
	std::int32_t Number = 0;
};

/** Something that reacts to an event. Conditions are indices into Program::Nodes, None meaning "always". */
enum class Reacts : std::uint8_t { Rule, QuestStart, StepDone, StepFail };
struct Listener
{
	Reacts Kind = Reacts::Rule;
	int Index = None;
	int If = None;
};

struct Event
{
	std::string Name, Label;
	bool bWorld = false;
	bool bChance = false;
	bool bBuiltIn = false; // player_joined and player_left
	bool bFromCode = false; // the file says that no trigger on the map raises it
	int If = None;         // it can only happen while this holds
	std::vector<Listener> Listeners;
	int Line = 0;
};

struct Rule
{
	std::vector<Effect> Effects;
	int Line = 0;
};

/** Amount 0 is a single thing. An amount adds up. */
struct Reward
{
	std::string Name;
	std::int32_t Amount = 0;
	bool bToActor = false;
	int Quest = None, Step = None;
	int Line = 0;
};

enum class Trigger : std::uint8_t { Missing, Event, When, Wait };
enum class OnFail : std::uint8_t { Missing, Retry, RetryFrom, Skip, EndQuest };

struct Step
{
	std::string Name, Title, Was;
	int Quest = None;
	bool bOptional = false, bHidden = false;
	std::vector<std::vector<int>> After; // all of these, each satisfied by any one of its steps
	int OnlyIf = None;
	int Choice = None;    // steps with the same number exclude each other
	int InsteadOf = None; // the step this one can replace
	int InsteadWhen = None;

	Trigger Done = Trigger::Missing;
	int When = None;
	int Times = 1;
	int Crowd = 0;               // different players needed, 0 meaning one is enough
	bool bCrowdAtMostAll = false; // everyone is enough when fewer players than Crowd are present
	int Except = None;            // players for whom this holds are not waited for then
	std::int64_t WindowMs = 0;   // the crowd has this long from the first player on
	std::int64_t WaitMs = 0, LimitMs = 0;

	int FailWhen = None, SkipWhen = None;
	bool bCanFailOnEvent = false;
	OnFail Failure = OnFail::Missing;
	int RetryFrom = None;
	std::vector<Effect> Effects, FailEffects;
	std::vector<int> Rewards;
	std::vector<std::string> Hints;
	int Line = 0;

	std::vector<int> Rivals;    // closed when this step is done
	std::vector<int> Stand;     // alternatives of the same step: also closed when this one is skipped
	std::vector<int> Resets;    // steps that `failure retry from` opens again
	std::vector<int> Followers; // steps that wait for this one
};

enum class Start : std::uint8_t { AtOnce, When, Event };

struct Quest
{
	std::string Name, Title, Was;
	Start How = Start::AtOnce;
	int StartWhen = None, FailWhen = None;
	bool bRepeatable = false;
	int FirstStep = 0, NumSteps = 0;
	std::vector<int> Rewards;
	int Line = 0;
};

/** What has to be looked at again after something changed: a step, or a quest when Step is None. */
struct Unit
{
	int Quest = None, Step = None;
};

struct Program
{
	int MinPlayers = 1, MaxParty = 4;
	std::vector<Fact> Facts;
	std::vector<Event> Events;
	std::vector<Rule> Rules;
	std::vector<Quest> Quests;
	std::vector<Step> Steps;
	std::vector<Reward> Rewards;
	std::vector<std::string> Choices;
	std::vector<Node> Nodes;

	int NumShared = 0, NumPrivate = 0;  // shared facts, and facts of one player
	std::vector<int> SharedFacts, PrivateFacts; // Fact::Index back to the fact
	int EventJoined = None, EventLeft = None;

	/** In the order they are looked at: the steps of a quest, then the quest. */
	std::vector<Unit> Units;
	std::vector<int> UnitOfStep, UnitOfQuest;
	std::vector<std::vector<int>> FactReaders, StepReaders, QuestReaders; // units
	std::vector<int> PlayerReaders;                                      // units that count players

	int FindFact(std::string_view Name) const;
	int FindEvent(std::string_view Name) const;
	int FindQuest(std::string_view Name) const;
	int FindStep(int Quest, std::string_view Name) const;

	/** The value in the words of the file: true, 12 or north. */
	std::string ValueText(int Fact, std::int32_t Value) const;
	/** Reads such a word. Returns false when it is no value of this fact. Whole numbers are clamped. */
	bool ParseValue(int Fact, std::string_view Text, std::int32_t& Value) const;
	/** The condition in the words of the file. */
	std::string ConditionText(int Root) const;
};

struct ParseError
{
	int Line = 0, Column = 0;
	std::string Message;
};

struct ParseResult
{
	std::shared_ptr<const Program> Quests; // null when there are errors
	std::vector<ParseError> Errors;        // at most 50, in file order
};

ParseResult Parse(std::string_view Text);

/** "; did you mean ...?" with the name that is most like the wrong one, or nothing if none is. */
std::string Suggest(std::string_view Wrong, const std::vector<std::string>& Names);

/** Calls Visit(const Node&) for every node of a condition. */
template <class F> void VisitCondition(const Program& P, int Root, F&& Visit)
{
	if (Root == None)
	{
		return;
	}
	const Node& N = P.Nodes[std::size_t(Root)];
	Visit(N);
	VisitCondition(P, N.Left, Visit);
	VisitCondition(P, N.Right, Visit);
}
}
