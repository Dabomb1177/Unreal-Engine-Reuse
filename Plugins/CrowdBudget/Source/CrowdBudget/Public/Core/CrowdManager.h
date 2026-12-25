#pragma once

#include "Core/Allocator.h"
#include "Core/CrowdConfig.h"
#include "Core/LoadControl.h"
#include "Core/Significance.h"
#include "Core/UpdateScheduler.h"

#include <span>
#include <vector>

namespace reuse::crowdbudget
{
/** Refers to a character. Becomes invalid, not wrong, when the character is removed. */
struct CharacterId
{
	std::uint32_t Slot = ~0u;
	std::uint32_t Generation = 0;
	bool operator==(const CharacterId&) const = default;
};

/** An update of a Timed channel that the host should run in this frame. */
struct Run
{
	CharacterId Who;
	std::uint8_t Level = 0;
	bool Must = false;
	float Urgency = 0;
};

/** What a character gets in one channel in this frame. */
struct Decision
{
	int Level = 0;
	bool Update = false;
	double Seconds = 0;  // time step for the update: everything since the one before
	float Blend = 1;     // how far to move the shown state towards the newest one in this frame
};

struct SightTest
{
	CharacterId Who;
	std::uint32_t Viewer = 0;
};

struct ChannelReport
{
	std::array<int, MaxLevels> Characters{}; // at each level
	double AllowedMs = 0;   // the budget after the reaction to load
	double PlannedMs = 0;   // what the chosen levels should cost per frame
	double MeasuredMs = 0;  // Timed channels only, last frame
	float CostRatio = 1;    // learned cost of level 0 over configured cost
	int Updates = 0;        // offered in this frame
	int PutOff = 0;         // offered in the last frame but not run
	int Changes = 0;        // level changes in this frame
	double LongestWait = 0; // seconds, over all characters, now. Timed and Shared channels only
	bool Overcommitted = false; // even the lowest permitted levels cost more than the budget
};

/**
 * Decides every frame how much each character may cost. The host calls, in this order:
 * Update() for each character and SetViewers(), Tick(), the updates in Runs(), EndFrame().
 */
class CrowdManager
{
public:
	explicit CrowdManager(const CrowdConfig& Config = {});

	/** An unusable position returns an invalid handle. */
	CharacterId Add(const CharacterInput& Input);
	bool Remove(CharacterId Who);
	bool Update(CharacterId Who, const CharacterInput& Input);
	bool IsValid(CharacterId Who) const;
	int Num() const { return Alive; }

	/** Fixes the level of one channel. Level -1 gives the choice back. */
	bool SetOverride(CharacterId Who, int Channel, int Level);
	/** Asks for an update as soon as possible, whatever the level. Not for Paced channels. */
	bool RequestUpdate(CharacterId Who, int Channel);

	/** Unusable viewers are left out. */
	void SetViewers(std::span<const Viewer> Viewers);

	void Tick(double Seconds);

	/** Most urgent first. Stays valid until the next Tick, also while characters come and go. */
	std::span<const Run> Runs(int Channel) const;
	/** False once the budget of the channel is used up, except for updates that may not wait. */
	bool MayRun(int Channel, const Run& Which) const;
	/** Reports an update as done. Call it after the work, with the time it took. */
	void Ran(int Channel, const Run& Which, double Ms);
	/** Time of the frame that was not reported through Ran(). Shared and Paced channels are part of it. */
	void EndFrame(double RestMs);

	Decision Decide(CharacterId Who, int Channel) const;
	int LevelOf(CharacterId Who, int Channel) const;
	Significance SignificanceOf(CharacterId Who) const;
	/** 0..1, the share of the budgets that the load of the rest of the frame leaves over. */
	float BudgetShare() const { return Share; }
	ChannelReport Report(int Channel) const;
	const CrowdConfig& GetConfig() const { return Config; }

	/** Pairs whose line of sight is worth testing now. Returns how many were written to Out. */
	int PickSightTests(std::span<SightTest> Out);
	void SetOccluded(const SightTest& Test, bool bOccluded);

private:
	struct Character
	{
		CharacterInput Input;
		Significance Worth;
		std::uint32_t Generation = 0;
		bool Alive = false;
	};

	/** One character in one channel. */
	struct Lane
	{
		double ChangedAt = 0;
		double RequiredUntil = 0;
		std::uint8_t Level = 0;
		std::uint8_t Required = 0;
		std::int8_t Override = -1;
		bool bWentDown = false; // the last change made it worse
		bool bUpdate = false;   // in this frame
		double Step = 0;        // time step of that update
	};

	struct ChannelState
	{
		std::vector<UpdateTimer> Timers;
		std::vector<Lane> Lanes;
		std::vector<Run> Runs;
		UpdateScheduler Scheduler;
		LevelCosts Costs;
		PeakHold Pressure{1}; // how much more than expected the updates cost right now
		std::array<float, MaxLevels> UpdateMs{};
		std::array<float, MaxLevels> FrameMs{}; // of a character at each level, on average
		std::array<double, MaxLevels> SampleMs{};   // measured in this frame
		std::array<double, MaxLevels> SampleUnits{}; // configured cost of what was measured
		double ExpectedMs = 0; // of the updates that ran, with the costs learned so far
		double SpentMs = 0;
		double DemandMs = 0;   // what the channel would use of its budget
		double AllowedMs = 0;
		double PlannedMs = 0;
		std::size_t FirstToChange = 0;
		int PutOff = 0;
		int Changes = 0;
		bool Overcommitted = false;
	};

	struct KnownViewer
	{
		std::uint32_t Id = 0;
		Vec3 Forward;
		bool Used = false;
		bool Present = false;
	};

	Character* Find(CharacterId Who);
	const Character* Find(CharacterId Who) const;
	void LearnCosts(float Seconds);
	void JudgeCharacters(float Seconds);
	void StartLane(ChannelState& State, const ChannelConfig& Channel, std::size_t Slot, bool bActive);
	void RequireLevel(Lane& Each, const ChannelConfig& Channel, const Character& Who, bool bBest) const;
	void PriceLevels(ChannelState& State, const ChannelConfig& Channel) const;
	void ChooseLevels(ChannelState& State, const ChannelConfig& Channel, int Index);
	void ChooseUpdates(ChannelState& State, const ChannelConfig& Channel);
	float NextSpread();
	std::uint32_t ViewerSlot(std::uint32_t Id, const Vec3& Forward);

	CrowdConfig Config;
	std::array<ChannelState, MaxChannels> Channels;
	std::vector<Character> Characters;
	std::vector<std::uint32_t> Free;
	int Alive = 0;

	std::vector<Viewer> Views;
	std::vector<std::uint32_t> ViewSlots;
	std::vector<KnownViewer> KnownViewers;
	std::vector<Sight> Sights; // Characters times SightStride
	std::size_t SightStride = 4;
	std::size_t NextSight = 0;
	std::vector<PreparedViewer> Prepared;

	Allocator Solver;
	std::vector<Candidate> Candidates;
	std::vector<std::uint32_t> CandidateSlots;

	double Time = 0;
	double Clock = 0;
	float Frame = 0; // usual length of a frame
	float Share = 1;
	SharedCost Shared;
	double SharedExpectedMs = 0;
	double PacedExpectedMs = 0;
	float WorkSign = 1; // whether Shared channels do a little more or less than their share now
	double RestMs = -1; // negative: not reported
	PeakHold Others{0, 5}; // time taken by everything that is not managed here
	std::uint32_t Random = 1;
	double Spread = 0;
};
}
