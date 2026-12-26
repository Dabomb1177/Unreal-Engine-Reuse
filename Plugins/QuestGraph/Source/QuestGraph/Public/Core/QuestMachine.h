#pragma once

#include "Core/QuestProgram.h"

#include <array>

/** Runs the quests of one file. Equal inputs in equal order give equal results. */
namespace reuse::questgraph
{
enum class StepStatus : std::uint8_t
{
	Open,    // cannot be worked on yet
	Running, // can be worked on
	Done,
	Skipped, // not needed any more; steps after it go on
	Closed   // another choice was made; steps after it are closed too
};
enum class QuestStatus : std::uint8_t { Waiting, Active, Completed, Failed };

inline bool IsResolved(StepStatus Status) { return Status >= StepStatus::Done; }
inline bool IsFinished(QuestStatus Status) { return Status >= QuestStatus::Completed; }

/** A value the checker has not chosen yet, because nothing has looked at it. Never seen in a game. */
inline constexpr std::int32_t Unknown = INT32_MIN;
inline constexpr std::int64_t TimerOff = -1;
inline constexpr std::size_t MaxRemembered = 256; // people who have left, but whose rewards are known

/** Everything that changes. Arrays are parallel to those of the Program. */
struct State
{
	std::vector<std::int32_t> Shared;  // by Fact::Index
	std::vector<std::int32_t> Private; // by slot * NumPrivate + Fact::Index
	std::uint32_t Present = 0;         // a bit for every player slot in use
	std::vector<QuestStatus> Quests;
	std::vector<std::int32_t> Runs; // times each quest has started
	std::vector<StepStatus> Steps;
	std::vector<std::int32_t> Counts;
	std::vector<std::uint32_t> Crowds;   // players who have done their part
	std::vector<std::int64_t> Deadlines; // two for each step: wait or limit, then the crowd's window
	std::vector<std::uint32_t> Given;    // players who have received each reward in this run of its quest
	std::int64_t NowMs = 0;
	std::uint64_t Random = 0;

	bool operator==(const State&) const = default;
};

enum class Result : std::uint8_t
{
	Applied,
	NoEffect,     // valid, but nothing reacted
	NotNow,       // the condition of the event does not hold
	WrongWay,     // a fact that only rises would fall, or the reverse
	NotWorldFact, // quests own this fact
	NoSuchPlayer,
	Invalid
};

struct Output
{
	enum class What : std::uint8_t
	{
		Step,       // Index: step
		StepFailed, // Index: step
		Quest,      // Index: quest
		Fact,       // Index: fact; Slot for a player's own
		Reward,     // Index: reward, for the player in Slot
		Endless     // quests kept changing each other; Index is the quest that was stopped at
	};
	What Kind = What::Step;
	int Index = None;
	int Slot = None;
};

/** Where chance comes from. The machine has its own; the checker tries every outcome instead. */
class Chooser
{
public:
	/** Returns the value that `fact = random` sets. */
	virtual std::int32_t Roll(int Fact, int Slot) = 0;
	/** Returns the value of a fact that is still Unknown. */
	virtual std::int32_t Reveal(int Fact, int Slot) = 0;

protected:
	~Chooser() = default;
};

/** What has been seen while running, for the checker. */
struct SeenLog
{
	std::vector<std::uint8_t> Conditions; // by root node: 1 false, 2 true, 3 both
	std::vector<std::uint8_t> Steps;      // a bit for each StepStatus
};

/** Whether the steps that a step comes after let it begin. */
enum class Path : std::uint8_t { Blocked, Ready, Never };
Path PathTo(const Step& Step, const std::vector<StepStatus>& Steps);

class Machine
{
public:
	/** An empty machine refuses everything. */
	Machine() = default;
	explicit Machine(std::shared_ptr<const Program> Quests, std::uint64_t Seed = 0);

	const Program* GetProgram() const { return P.get(); }
	const std::shared_ptr<const Program>& ShareProgram() const { return P; }
	const State& Get() const { return S; }

	/**
	 * Returns the player's slot, or None when the game is full. A player who is here already keeps the slot.
	 * The key identifies a person across saves and visits; an empty key is somebody new every time.
	 */
	int AddPlayer(std::string_view Key);
	/** Raises player_left while the facts of the player are still there, then forgets them. */
	bool RemovePlayer(int Slot);
	bool IsPresent(int Slot) const { return Slot >= 0 && Slot < MaxPlayers && (S.Present >> Slot & 1) != 0; }
	const std::string& KeyOf(int Slot) const { return Keys[std::size_t(Slot)]; }

	/** Slot is ignored for world events. */
	Result Raise(int Event, int Slot);
	/** For world facts only. Numbers outside the range are clamped. Slot is for facts of one player. */
	Result SetFact(int Fact, int Slot, std::int32_t Value);
	/**
	 * Moves the clock and lets timers run out, each at its own moment. Call it before anything else that happens
	 * at that time. Returns false if MaxTimers ran out before the clock got there; call it again then.
	 */
	bool Advance(std::int64_t NowMs, int MaxTimers = 10000);

	std::int32_t Value(int Fact, int Slot) const;
	/** Whether this condition holds. Actor is the player that `player.` stands for. */
	bool Holds(int Condition, int Actor) const;
	/** Players needed now for a step done by several. Those who are excepted count only if they have done their part. */
	int CrowdNeeded(int Step) const;
	/** The time at which the wait, limit or window runs out, or TimerOff. */
	std::int64_t DeadlineOf(int Step, bool bWindow) const { return S.Deadlines[std::size_t(Step * 2 + bWindow)]; }

	/** What still has to happen before this step is done, most basic reason first. Empty once it is resolved. */
	std::vector<std::string> Explain(int Step) const;

	std::vector<Output> TakeOutputs();

	/**
	 * Keeps a reward for a person who is away, until TakeKept asks for it or a save of this game is thrown away. Nothing
	 * is kept for an empty key, because nobody can come back as nobody.
	 */
	void Keep(std::string_view Key, int Reward);
	/** The rewards kept for this person, oldest first. After this they are no longer kept. */
	std::vector<int> TakeKept(std::string_view Key);
	std::size_t NumKept() const { return KeptRewards.size(); }
	/**
	 * The form in which AddPlayer remembers a key: without quotes and control characters, and not too long. Number is
	 * for several people with the same key: from 2 on it is added to the end.
	 */
	static std::string CleanKey(std::string_view Key, int Number = 1);

	std::string Save() const;
	/**
	 * Continues a save, also when the quest file has been edited since. Notes says what could not be carried over.
	 * Returns false and changes nothing if the text is not a save.
	 */
	bool Load(std::string_view Text, std::vector<std::string>& Notes);

	// ---- for the checker and tests

	/** The state before anything has happened. */
	static State Fresh(const Program& Quests);
	/** Replaces the state as it is, without evaluating anything. It must fit the program. */
	void SetState(const State& Other) { S = Other; }
	/** Evaluates everything once, as at the beginning of a game. */
	void Restart();
	/** Lets one timer run out now, whatever its deadline. */
	void Expire(int Timer);
	void SetChooser(Chooser* Other) { Chance = Other; }
	void SetLog(SeenLog* Other) { Log = Other; }
	void KeepOutputs(bool bKeep) { bKeepOutputs = bKeep; }
	/** Whether the last call changed anything. */
	bool Changed() const { return bChanged; }
	/** Whether the last call was cut off because it would never have come to rest. */
	bool WasEndless() const { return bEndless; }
	/** The rewards that the last call held back because another line had already given the same thing. */
	const std::vector<int>& HeldBack() const { return HeldBackRewards; }
	std::uint64_t Evaluations() const { return NumEvaluations; }

private:
	/** Rewards already given to somebody who has left, so that coming back does not earn them twice. */
	struct Absent
	{
		std::string Key;
		std::vector<int> Given;
	};
	struct Kept
	{
		std::string Key;
		int Reward = None;
	};

	void Begin();
	void Emit(Output::What Kind, int Index, int Slot = None);
	void Mark(int Unit);
	void Mark(const std::vector<int>& Units);
	int TakeMarked();
	void Settle();
	bool Review(int Unit);
	bool ReviewStep(int Step);
	bool ReviewQuest(int Quest);

	bool Evaluate(int Root, int Actor) const;
	bool EvaluateNode(int Root, int Actor) const;
	std::int32_t Read(int Fact, int Slot) const;
	void Write(int Fact, int Slot, std::int32_t Value);
	void Apply(const std::vector<Effect>& Effects, int Actor);
	std::int32_t Roll(int Fact, int Slot);

	void RaiseUnguarded(int Event, int Actor);
	bool Matches(const Listener& Listener, int Actor) const;
	void React(const Listener& Listener, int Actor);

	void SetStep(int Step, StepStatus Status);
	void ClearProgress(int Step);
	void Resolve(int Step, StepStatus Status, int Actor);
	void FailStep(int Step);
	void StartQuest(int Quest);
	void FinishQuest(int Quest, QuestStatus Status);
	void Give(const std::vector<int>& Rewards, int Actor);

	std::string WhyNot(int Root, bool bWanted, int Actor) const;
	std::string WhyNobody(int Root) const;

	std::shared_ptr<const Program> P;
	mutable State S; // mutable because reading an Unknown value chooses it
	std::array<std::string, MaxPlayers> Keys;
	std::vector<Absent> Left;
	std::vector<Kept> KeptRewards;
	std::vector<Output> Outputs;
	std::vector<std::uint64_t> Marked; // units to look at, a bit each
	std::size_t FirstMarked = 0;       // no word below this one has a bit set
	std::vector<Listener> Matched;
	Chooser* Chance = nullptr;
	SeenLog* Log = nullptr;
	mutable std::uint64_t NumEvaluations = 0;
	std::vector<int> HeldBackRewards;
	bool bKeepOutputs = true, bChanged = false, bEndless = false;
};
}
