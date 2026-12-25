#include "Core/CrowdManager.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace reuse::crowdbudget
{
namespace
{
constexpr double PlannedShare = 0.9;     // of a budget; the rest absorbs differences between frames
constexpr float KeepLevel = 1.25f;       // a new claim must be this much better than the one it replaces
constexpr float KeepFreshLevel = 3;      // the same within the dwell time after going up
constexpr float ForgetSeconds = 0.5f;    // for significance; it rises at once
constexpr float WorkVariation = 0.15f;   // how much the work of Shared channels moves, to learn its cost
constexpr float SightTestSeconds = 0.15f;
constexpr std::uint32_t NoSlot = ~0u;
}

CrowdManager::CrowdManager(const CrowdConfig& InConfig) : Config(Sanitized(InConfig)), Random(Config.Seed | 1u)
{
	for (int C = 0; C < Config.ChannelCount; ++C)
	{
		Channels[C].AllowedMs = Config.Channels[C].BudgetMs;
	}
}

// ---------------------------------------------------------------- characters

const CrowdManager::Character* CrowdManager::Find(CharacterId Who) const
{
	return Who.Slot < Characters.size() && Characters[Who.Slot].Alive
		&& Characters[Who.Slot].Generation == Who.Generation ? &Characters[Who.Slot] : nullptr;
}

CrowdManager::Character* CrowdManager::Find(CharacterId Who)
{
	return const_cast<Character*>(static_cast<const CrowdManager*>(this)->Find(Who));
}

bool CrowdManager::IsValid(CharacterId Who) const
{
	return Find(Who) != nullptr;
}

CharacterId CrowdManager::Add(const CharacterInput& Input)
{
	if (!IsUsable(Input.Position))
	{
		return {};
	}
	if (Free.empty())
	{
		Free.push_back(static_cast<std::uint32_t>(Characters.size()));
		Characters.emplace_back();
		Sights.resize(Characters.size() * SightStride);
		for (int C = 0; C < Config.ChannelCount; ++C)
		{
			Channels[C].Timers.emplace_back();
			Channels[C].Lanes.emplace_back();
		}
	}
	const std::uint32_t Slot = Free.back();
	Free.pop_back();
	Character& Who = Characters[Slot];
	Who.Input = Sanitized(Input);
	Who.Worth = {};
	Who.Alive = true;
	std::fill_n(Sights.begin() + static_cast<std::ptrdiff_t>(Slot * SightStride), SightStride, Sight{});
	for (int C = 0; C < Config.ChannelCount; ++C)
	{
		StartLane(Channels[C], Config.Channels[C], Slot, (Input.Channels >> C & 1) != 0);
		Channels[C].Lanes[Slot].Override = -1;
	}
	++Alive;
	return {Slot, Who.Generation};
}

bool CrowdManager::Remove(CharacterId Who)
{
	Character* Found = Find(Who);
	if (!Found)
	{
		return false;
	}
	Found->Alive = false;
	++Found->Generation;
	for (int C = 0; C < Config.ChannelCount; ++C)
	{
		Channels[C].Timers[Who.Slot] = {};
	}
	Free.push_back(Who.Slot);
	--Alive;
	return true;
}

bool CrowdManager::Update(CharacterId Who, const CharacterInput& Input)
{
	Character* Found = Find(Who);
	if (!Found || !IsUsable(Input.Position))
	{
		return false;
	}
	Found->Input = Sanitized(Input);
	for (int C = 0; C < Config.ChannelCount; ++C)
	{
		const bool bActive = (Input.Channels >> C & 1) != 0;
		if (Channels[C].Timers[Who.Slot].Active != bActive)
		{
			StartLane(Channels[C], Config.Channels[C], Who.Slot, bActive);
		}
	}
	return true;
}

/** Everyone starts at the cheapest level; the next Tick raises who deserves it. */
void CrowdManager::StartLane(ChannelState& State, const ChannelConfig& Channel, std::size_t Slot, bool bActive)
{
	Lane& Each = State.Lanes[Slot];
	const std::int8_t Override = Each.Override;
	Each = {};
	Each.Override = Override;
	Each.Level = Each.Required = static_cast<std::uint8_t>(Channel.LevelCount - 1);
	UpdateTimer& Timer = State.Timers[Slot];
	Timer = {};
	Timer.Active = bActive;
	Timer.LastTime = Time;
	Timer.LastClock = Clock;
	Timer.SetInterval(Channel.Levels[Each.Level].Interval, Clock, Frame, NextSpread());
}

/** Any number of consecutive results covers 0..1 evenly. */
float CrowdManager::NextSpread()
{
	Spread += 0.6180339887498949;
	Spread -= std::floor(Spread);
	return static_cast<float>(Spread);
}

bool CrowdManager::SetOverride(CharacterId Who, int Channel, int Level)
{
	if (!Find(Who) || Channel < 0 || Channel >= Config.ChannelCount || Level >= Config.Channels[Channel].LevelCount)
	{
		return false;
	}
	Channels[Channel].Lanes[Who.Slot].Override = static_cast<std::int8_t>(std::max(Level, -1));
	return true;
}

bool CrowdManager::RequestUpdate(CharacterId Who, int Channel)
{
	if (!Find(Who) || Channel < 0 || Channel >= Config.ChannelCount)
	{
		return false;
	}
	Channels[Channel].Timers[Who.Slot].Urgent = true;
	return true;
}

// ---------------------------------------------------------------- viewers

std::uint32_t CrowdManager::ViewerSlot(std::uint32_t Id, const Vec3& Forward)
{
	std::uint32_t Slot = NoSlot;
	for (std::uint32_t S = 0; S < KnownViewers.size(); ++S)
	{
		if (KnownViewers[S].Used && KnownViewers[S].Id == Id)
		{
			return S;
		}
		Slot = !KnownViewers[S].Used && Slot == NoSlot ? S : Slot;
	}
	if (Slot == NoSlot)
	{
		Slot = static_cast<std::uint32_t>(KnownViewers.size());
		KnownViewers.emplace_back();
	}
	KnownViewers[Slot] = {Id, Forward, true, false};
	if (Slot >= SightStride)
	{
		std::vector<Sight> Wider(Characters.size() * SightStride * 2);
		for (std::size_t I = 0; I < Sights.size(); ++I)
		{
			Wider[I / SightStride * SightStride * 2 + I % SightStride] = Sights[I];
		}
		Sights.swap(Wider);
		SightStride *= 2;
	}
	for (std::size_t I = Slot; I < Sights.size(); I += SightStride)
	{
		Sights[I] = {};
	}
	return Slot;
}

void CrowdManager::SetViewers(std::span<const Viewer> Viewers)
{
	Views.clear();
	ViewSlots.clear();
	for (KnownViewer& Each : KnownViewers)
	{
		Each.Present = false;
	}
	for (const Viewer& Each : Viewers)
	{
		if (!IsUsable(Each))
		{
			continue;
		}
		const std::uint32_t Slot = ViewerSlot(Each.Id, Each.Forward);
		if (!KnownViewers[Slot].Present)
		{
			KnownViewers[Slot].Present = true;
			Views.push_back(Each);
			ViewSlots.push_back(Slot);
		}
	}
	for (KnownViewer& Each : KnownViewers)
	{
		Each.Used = Each.Present;
	}
}

int CrowdManager::PickSightTests(std::span<SightTest> Out)
{
	const std::size_t Pairs = Characters.size() * Views.size();
	std::size_t Found = 0;
	for (std::size_t Looked = 0; Looked < Pairs && Found < Out.size(); ++Looked)
	{
		NextSight = (NextSight + 1) % Pairs;
		const std::size_t Slot = NextSight / Views.size();
		const Viewer& View = Views[NextSight % Views.size()];
		const Character& Who = Characters[Slot];
		Sight& Memory = Sights[Slot * SightStride + ViewSlots[NextSight % Views.size()]];
		const bool bRendererKnows = View.Local && Who.Input.OnLocalScreen != Rendered::Unknown;
		if (Who.Alive && View.HasEyes && !bRendererKnows && Memory.OnScreen && Memory.SinceTested > SightTestSeconds)
		{
			Memory.SinceTested = 0;
			Memory.Occluded = false;
			Out[Found++] = {{static_cast<std::uint32_t>(Slot), Who.Generation}, View.Id};
		}
	}
	return static_cast<int>(Found);
}

void CrowdManager::SetOccluded(const SightTest& Test, bool bOccluded)
{
	for (std::size_t V = 0; V < Views.size() && Find(Test.Who); ++V)
	{
		if (Views[V].Id == Test.Viewer)
		{
			Sights[Test.Who.Slot * SightStride + ViewSlots[V]].Occluded = bOccluded;
			return;
		}
	}
}

// ---------------------------------------------------------------- the frame

void CrowdManager::Tick(double Seconds)
{
	Seconds = Bounded(Seconds, 0, 3600);
	const float Step = std::min(static_cast<float>(Seconds), Config.HitchSeconds);
	LearnCosts(Step);
	Time += Seconds;
	Clock += Step;
	Frame = Frame > 0 ? Frame + 0.1f * (Step - Frame) : Step;
	if (Seconds > 0)
	{
		JudgeCharacters(Step);
	}
	SharedExpectedMs = PacedExpectedMs = 0;
	Random ^= Random << 13;
	Random ^= Random >> 17;
	Random ^= Random << 5;
	WorkSign = (Random >> 16 & 1) != 0 ? 1.f : -1.f;
	for (int C = 0; C < Config.ChannelCount; ++C)
	{
		ChannelState& State = Channels[C];
		State.Runs.clear();
		if (Seconds > 0) // nothing happens while the game is paused
		{
			ChooseLevels(State, Config.Channels[C], C);
			ChooseUpdates(State, Config.Channels[C]);
		}
	}
}

void CrowdManager::LearnCosts(float Seconds)
{
	double BudgetMs = 0;
	for (int C = 0; C < Config.ChannelCount; ++C)
	{
		ChannelState& State = Channels[C];
		const ChannelConfig& Channel = Config.Channels[C];
		if (Channel.Kind == Work::Timed)
		{
			State.Costs.Forget(Seconds);
			for (int L = 0; L < Channel.LevelCount; ++L)
			{
				if (State.SampleUnits[L] > 0)
				{
					State.Costs.Add(L, static_cast<float>(State.SampleMs[L] / State.SampleUnits[L]));
				}
			}
			// The learned costs need some samples to follow a jump. Until then the pressure does.
			const double Ground = 0.1 * State.AllowedMs + 1e-6;
			const double Over = (State.SpentMs + Ground) / (State.ExpectedMs + Ground);
			State.Pressure.Update(static_cast<float>(Over > 1.25 ? std::min(Over, 10.0) : 1), Seconds);
			State.SampleMs = {};
			State.SampleUnits = {};
			State.ExpectedMs = State.SpentMs = 0;
		}
		BudgetMs += Channel.Kind == Work::LevelOnly ? 0 : State.DemandMs;
	}
	if (RestMs >= 0)
	{
		Shared.Add(static_cast<float>(SharedExpectedMs), WorkSign, static_cast<float>(RestMs));
		// Paced work that costs more than expected counts as other work, so the budgets still shrink.
		const double Other = RestMs - Shared.Ratio() * SharedExpectedMs - PacedExpectedMs;
		Others.Update(static_cast<float>(Bounded(Other, 0, Config.TargetMs)), Seconds);
		RestMs = -1;
	}
	if (Config.TargetMs > 0 && BudgetMs > 0)
	{
		Share = static_cast<float>(Bounded((Config.TargetMs - Others.Get()) / BudgetMs, Config.MinBudgetShare, 1));
	}
}

void CrowdManager::JudgeCharacters(float Seconds)
{
	Prepared.clear();
	for (std::size_t V = 0; V < Views.size(); ++V)
	{
		KnownViewer& Known = KnownViewers[ViewSlots[V]];
		Prepared.emplace_back(Config.Significance, Views[V], Known.Forward, Seconds);
		Known.Forward = Prepared.back().Direction();
	}
	const float Kept = 1 - std::min(1.f, Seconds / ForgetSeconds);
	const auto Follow = [Kept](float Before, float Now) { return std::max(Now, Now + (Before - Now) * Kept); };
	for (std::size_t Slot = 0; Slot < Characters.size(); ++Slot)
	{
		Character& Who = Characters[Slot];
		if (!Who.Alive)
		{
			continue;
		}
		Significance Now;
		for (std::size_t V = 0; V < Prepared.size(); ++V)
		{
			Now.Add(Prepared[V].Judge(Who.Input, Sights[Slot * SightStride + ViewSlots[V]]));
		}
		if (Who.Input.InCombat || Who.Input.Critical)
		{
			Now.Gameplay += 0.6f * (1 - Now.Gameplay);
		}
		Now.Visual = Follow(Who.Worth.Visual, Now.Visual);
		Now.LocalVisual = Follow(Who.Worth.LocalVisual, Now.LocalVisual);
		Now.Gameplay = Follow(Who.Worth.Gameplay, Now.Gameplay);
		Who.Worth = Now;
	}
}

void CrowdManager::RequireLevel(Lane& Each, const ChannelConfig& Channel, const Character& Who, bool bBest) const
{
	const std::uint8_t Worst = static_cast<std::uint8_t>(Channel.LevelCount - 1);
	const bool bCombat = Who.Worth.InMelee || Who.Input.InCombat || Who.Input.Critical;
	const std::uint8_t Now = bBest ? 0 : bCombat ? static_cast<std::uint8_t>(Channel.CombatLevel) : Worst;
	if (Now <= Each.Required)
	{
		Each.Required = Now;
		Each.RequiredUntil = Clock + Config.RequiredHoldSeconds;
	}
	else if (Clock >= Each.RequiredUntil)
	{
		Each.Required = Now;
	}
}

void CrowdManager::PriceLevels(ChannelState& State, const ChannelConfig& Channel) const
{
	std::array<float, MaxLevels> UpdateMs{};
	std::array<float, MaxLevels> FrameMs{};
	bool bMoved = false;
	const float SharedRatio = Shared.Ratio();
	for (int L = 0; L < Channel.LevelCount; ++L)
	{
		const Level& Each = Channel.Levels[L];
		const float Ratio = Channel.Kind == Work::Timed ? State.Costs.Ratio(L) * State.Pressure.Get()
			: Channel.Kind == Work::Shared ? SharedRatio : 1;
		const float Updates = Each.Interval > Frame ? Frame / Each.Interval : 1; // per frame
		UpdateMs[L] = Channel.UpdateMs * Each.Cost * Ratio;
		FrameMs[L] = Updates * UpdateMs[L] + (1 - Updates) * Channel.UpdateMs * Each.IdleCost * Ratio;
		bMoved |= std::fabs(FrameMs[L] - State.FrameMs[L]) > 0.05f * State.FrameMs[L];
	}
	// Prices that move with every measurement would send everybody back and forth between two levels.
	if (bMoved)
	{
		State.UpdateMs = UpdateMs;
		State.FrameMs = FrameMs;
	}
}

void CrowdManager::ChooseLevels(ChannelState& State, const ChannelConfig& Channel, int Index)
{
	PriceLevels(State, Channel);
	const std::size_t Levels = static_cast<std::size_t>(Channel.LevelCount);
	std::array<float, MaxLevels> Quality{};
	for (std::size_t L = 0; L < Levels; ++L)
	{
		Quality[L] = Channel.Levels[L].Quality;
	}

	Candidates.clear();
	CandidateSlots.clear();
	double WantedMs = 0;
	for (std::size_t Slot = 0; Slot < State.Lanes.size(); ++Slot)
	{
		if (!State.Timers[Slot].Active)
		{
			continue;
		}
		Lane& Each = State.Lanes[Slot];
		const Character& Who = Characters[Slot];
		RequireLevel(Each, Channel, Who, (Who.Input.BestLevelChannels >> Index & 1) != 0);
		const float Visual = Channel.LocalEyesOnly ? Who.Worth.LocalVisual : Who.Worth.Visual;
		const bool bFresh = Clock - Each.ChangedAt < Channel.DwellSeconds;
		Candidate Now;
		Now.Value = (Channel.VisualShare * Visual + (1 - Channel.VisualShare) * Who.Worth.Gameplay) * Who.Input.Importance;
		Now.Weight = Who.Input.CostWeight;
		Now.Keep = bFresh && !Each.bWentDown ? KeepFreshLevel : KeepLevel;
		Now.Current = Each.Level;
		Now.Worst = Each.Required;
		if (Each.Override >= 0)
		{
			Now.Worst = std::min(Now.Worst, static_cast<std::uint8_t>(Each.Override));
			Now.Best = Now.Worst;
		}
		else if (bFresh && Each.bWentDown)
		{
			Now.Best = Each.Level;
		}
		WantedMs += Now.Weight * State.FrameMs[0];
		Candidates.push_back(Now);
		CandidateSlots.push_back(static_cast<std::uint32_t>(Slot));
	}
	State.DemandMs = std::min<double>(Channel.BudgetMs, 1.01 * WantedMs / PlannedShare); // 1.01: rounding
	State.AllowedMs = Share * State.DemandMs;
	const Allocation Result = Solver.Solve(Candidates, std::span(std::as_const(State.FrameMs)).first(Levels),
		std::span(std::as_const(Quality)).first(Levels), PlannedShare * State.AllowedMs);
	State.PlannedMs = Result.Cost;
	State.Overcommitted = Result.Overcommitted;

	State.Changes = 0;
	const std::size_t Count = Candidates.size();
	State.FirstToChange = Count > 0 ? (State.FirstToChange + 1) % Count : 0;
	for (std::size_t I = 0; I < Count; ++I)
	{
		const std::size_t At = (State.FirstToChange + I) % Count; // so that a limit is fair
		const Candidate& Now = Candidates[At];
		Lane& Each = State.Lanes[CandidateSlots[At]];
		UpdateTimer& Timer = State.Timers[CandidateSlots[At]];
		const bool bOptional = Each.Level <= Now.Worst && Each.Override < 0;
		const bool bLimited = Channel.ChangesPerFrame > 0 && State.Changes >= Channel.ChangesPerFrame;
		if (Now.Chosen != Each.Level && !(bOptional && bLimited))
		{
			Each.bWentDown = Now.Chosen > Each.Level;
			Each.Level = Now.Chosen;
			Each.ChangedAt = Clock;
			Timer.SetInterval(Channel.Levels[Each.Level].Interval, Clock, Frame, NextSpread());
			++State.Changes;
		}
		Timer.Cost = Now.Weight * State.UpdateMs[Each.Level];
		Timer.Protected = Each.Required + 1u < Levels && Each.Level <= Each.Required;
	}
}

void CrowdManager::ChooseUpdates(ChannelState& State, const ChannelConfig& Channel)
{
	State.PutOff = 0;
	if (Channel.Kind == Work::LevelOnly || Channel.Kind == Work::Paced)
	{
		PacedExpectedMs += Channel.Kind == Work::Paced ? State.PlannedMs : 0;
		return;
	}
	for (const UpdateTimer& Timer : State.Timers)
	{
		State.PutOff += Timer.Due;
	}
	State.Scheduler.Pick(State.Timers, Clock, Frame, Channel.Kind == Work::Shared ? WorkVariation * WorkSign : 0);

	for (std::size_t Slot = 0; Slot < State.Timers.size(); ++Slot)
	{
		UpdateTimer& Timer = State.Timers[Slot];
		Lane& Each = State.Lanes[Slot];
		Each.bUpdate = Timer.Due;
		if (!Timer.Active)
		{
			continue;
		}
		if (Channel.Kind == Work::Shared)
		{
			const Level& At = Channel.Levels[Each.Level];
			SharedExpectedMs += Channel.UpdateMs * Characters[Slot].Input.CostWeight * (Timer.Due ? At.Cost : At.IdleCost);
			Each.Step = Timer.Due ? Timer.Ran(Time, Clock) : 0;
		}
		else if (Timer.Due)
		{
			Each.Step = Time - Timer.LastTime;
			State.Runs.push_back({{static_cast<std::uint32_t>(Slot), Characters[Slot].Generation}, Each.Level,
				Timer.Must, Timer.Urgency(Clock) + (Timer.Urgent ? 1000 : 0)});
		}
	}
	std::sort(State.Runs.begin(), State.Runs.end(), [](const Run& A, const Run& B) {
		return A.Must != B.Must ? A.Must : A.Urgency != B.Urgency ? A.Urgency > B.Urgency : A.Who.Slot < B.Who.Slot;
	});
}

std::span<const Run> CrowdManager::Runs(int Channel) const
{
	return Channel >= 0 && Channel < Config.ChannelCount ? std::span<const Run>(Channels[Channel].Runs) : std::span<const Run>();
}

bool CrowdManager::MayRun(int Channel, const Run& Which) const
{
	if (!Find(Which.Who) || Channel < 0 || Channel >= Config.ChannelCount)
	{
		return false;
	}
	// When the budget cannot pay for the guaranteed updates, doing them evenly is better than
	// stopping at the budget now and doing all the late ones in one frame.
	const ChannelState& State = Channels[Channel];
	const double Limit = std::max(State.AllowedMs, State.PlannedMs / PlannedShare);
	return State.Timers[Which.Who.Slot].Due && (Which.Must || State.SpentMs < Limit);
}

void CrowdManager::Ran(int Channel, const Run& Which, double Ms)
{
	if (Channel < 0 || Channel >= Config.ChannelCount)
	{
		return;
	}
	ChannelState& State = Channels[Channel];
	const ChannelConfig& Settings = Config.Channels[Channel];
	Ms = Bounded(Ms, 0, 1e5);
	State.SpentMs += Ms;
	const Character* Who = Find(Which.Who); // the update may have removed its own character
	if (Who && State.Timers[Which.Who.Slot].Due)
	{
		const int L = State.Lanes[Which.Who.Slot].Level;
		State.Timers[Which.Who.Slot].Ran(Time, Clock);
		State.SampleMs[L] += Ms;
		State.SampleUnits[L] += Who->Input.CostWeight * Settings.UpdateMs * Settings.Levels[L].Cost;
		State.ExpectedMs += Who->Input.CostWeight * State.UpdateMs[L];
	}
}

void CrowdManager::EndFrame(double InRestMs)
{
	RestMs = Bounded(InRestMs, 0, 1e5);
}

// ---------------------------------------------------------------- answers

Decision CrowdManager::Decide(CharacterId Who, int Channel) const
{
	Decision Out;
	if (Find(Who) && Channel >= 0 && Channel < Config.ChannelCount)
	{
		const Lane& Each = Channels[Channel].Lanes[Who.Slot];
		const UpdateTimer& Timer = Channels[Channel].Timers[Who.Slot];
		Out.Level = Each.Level;
		Out.Update = Each.bUpdate;
		Out.Seconds = Each.bUpdate ? Each.Step : 0;
		const double Left = Timer.PhaseStart + Timer.Interval - Clock;
		Out.Blend = Left > Frame ? static_cast<float>(Frame / Left) : 1;
	}
	return Out;
}

int CrowdManager::LevelOf(CharacterId Who, int Channel) const
{
	return Decide(Who, Channel).Level;
}

Significance CrowdManager::SignificanceOf(CharacterId Who) const
{
	const Character* Found = Find(Who);
	return Found ? Found->Worth : Significance{};
}

ChannelReport CrowdManager::Report(int Channel) const
{
	ChannelReport Out;
	if (Channel < 0 || Channel >= Config.ChannelCount)
	{
		return Out;
	}
	const ChannelState& State = Channels[Channel];
	const ChannelConfig& Settings = Config.Channels[Channel];
	const bool bTimers = Settings.Kind == Work::Timed || Settings.Kind == Work::Shared;
	for (std::size_t Slot = 0; Slot < State.Lanes.size(); ++Slot)
	{
		if (State.Timers[Slot].Active)
		{
			++Out.Characters[State.Lanes[Slot].Level];
			Out.Updates += State.Lanes[Slot].bUpdate;
			Out.LongestWait = bTimers ? std::max(Out.LongestWait, Time - State.Timers[Slot].LastTime) : 0;
		}
	}
	Out.AllowedMs = State.AllowedMs;
	Out.PlannedMs = State.PlannedMs;
	Out.MeasuredMs = State.SpentMs;
	Out.CostRatio = Settings.Kind == Work::Timed ? State.Costs.Ratio(0) : Settings.Kind == Work::Shared ? Shared.Ratio() : 1;
	Out.PutOff = State.PutOff;
	Out.Changes = State.Changes;
	Out.Overcommitted = State.Overcommitted;
	return Out;
}
}
