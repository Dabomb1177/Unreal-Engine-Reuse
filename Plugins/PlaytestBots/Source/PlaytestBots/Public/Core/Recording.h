#pragma once

#include "Core/PlaytestTypes.h"

namespace reuse::playtestbots
{
/** Everything one bot did, a few bytes per change of input, with regular checkpoints a replay can start from. */
class Tape
{
public:
	static constexpr int CheckpointSteps = 20;

	/** Call once per step with the input chosen at this position. */
	void Record(const Action& Input, const Vec3& Position, bool bGrounded);
	/** The bot was moved by something other than its own input. Replays never start before this. */
	void Cut();

	/** The last steps, once from every checkpoint in that window, the longest first. */
	std::vector<Reproduction> Tail(std::uint64_t WindowSteps) const;

	std::uint64_t Steps() const { return Total; }
	std::vector<std::uint8_t> Bytes() const;
	/** One reproduction per checkpoint, each up to the next. False, with what was read so far, when the bytes are damaged. */
	static bool Decode(std::span<const std::uint8_t> Data, std::vector<Reproduction>& Parts);

private:
	struct Checkpoint
	{
		std::uint64_t Step;
		std::size_t Offset;
	};

	static void Append(std::vector<std::uint8_t>& To, const Action& Previous, const Segment& Part);

	std::vector<std::uint8_t> Data;
	std::vector<Checkpoint> Checkpoints;
	std::size_t FirstUsable = 0;
	std::uint64_t Total = 0;
	Action Written;  // Input the encoder last wrote; the next is stored as a difference.
	Segment Pending;
	bool bNeedCheckpoint = true;
};

/**
 * Finds a short reproduction by replaying it with parts removed (delta debugging). The caller plays Candidate() from a
 * clean state and reports the outcome with Submit(), until Done(). Replays may take any amount of time.
 */
class Reducer
{
public:
	/** Starts: the same ending from several starting points, longest first. */
	explicit Reducer(std::vector<Reproduction> InStarts, int InMaxReplays = 400);

	bool Done() const { return Stage == Stages::Finished; }
	const Reproduction& Candidate() const { return Trial; }
	void Submit(bool bShown);

	/** The shortest version that showed the problem; the full recording if none did. */
	const Reproduction& Best() const { return Shortest; }
	bool Reproduced() const { return bReproduced; }
	int Replays() const { return Played; }
	/** Final replays of Best(), to tell a reliable reproduction from a lucky one. */
	int FinalTried() const { return Tried; }
	int FinalShown() const { return Shown; }

private:
	enum class Stages { Confirm, LaterStart, Remove, Shorten, Simplify, Verify, Finished };
	static constexpr int ConfirmTries = 3;

	void Enter(Stages Next);
	/** Prepares the next trial, moving through the stages as they run out of ideas. */
	void Propose();
	bool ProposeInStage();

	std::vector<Reproduction> Starts;
	Reproduction Shortest, Trial;
	Stages Stage = Stages::Confirm;
	std::size_t Index = 0;
	std::size_t Chunk = 0;
	int MaxReplays;
	int Played = 0, Tried = 0, Shown = 0;
	bool bReproduced = false;
	bool bChanged = false; // Something got shorter since the last round began.
};

/** Plain instructions a person or an agent can follow. */
std::string Describe(const Reproduction& Steps, double StepSeconds);
}
