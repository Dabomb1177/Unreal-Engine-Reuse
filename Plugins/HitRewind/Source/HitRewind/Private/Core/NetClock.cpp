#include "Core/NetClock.h"

#include "Core/HitMath.h"

#include <algorithm>
#include <cmath>

namespace reuse::hitrewind
{
void LowestRecent::Add(double Value, double Now)
{
	Entries[Next] = {Value, Now};
	Next = (Next + 1) % Entries.size();
	Count = std::min<std::uint32_t>(Count + 1, std::uint32_t(Entries.size()));
}

double LowestRecent::Get(double Now) const
{
	constexpr double WorsePerSecond = 0.002; // more than two clocks drift apart
	double Best = 0;
	double BestScore = 0;
	for (std::uint32_t I = 0; I < Count; ++I)
	{
		const double Score = Entries[I].Value + (Now - Entries[I].Time) * WorsePerSecond;
		if (I == 0 || Score < BestScore)
		{
			Best = Entries[I].Value;
			BestScore = Score;
		}
	}
	return Best;
}

double LowestRecent::Mean() const
{
	double Sum = 0;
	for (std::uint32_t I = 0; I < Count; ++I)
	{
		Sum += Entries[I].Value;
	}
	return Count ? Sum / Count : 0;
}

bool ClientClock::AddStamp(double ServerTime, double Now)
{
	if (!IsUsable(ServerTime) || !IsUsable(Now))
	{
		return false;
	}
	// A stamp that was overtaken is a little older. One that is much older comes from another world.
	constexpr double Overtaken = 1;
	if (bReady && ServerTime < NewestStamp - Overtaken)
	{
		*this = {};
	}
	Lags.Add(Now - ServerTime, Now);
	NewestStamp = std::max(NewestStamp, ServerTime);
	if (!bReady)
	{
		bReady = true;
		Lag = Now - ServerTime;
		LastNow = Now;
		LastSeen = ServerTime;
	}
	return true;
}

double ClientClock::NewestSeen(double Now)
{
	constexpr double LargestSlew = 0.05; // seconds of correction per second
	constexpr double Jump = 0.25;        // beyond this the server's clock itself has changed
	constexpr std::uint32_t Settling = 8; // stamps during which the first, perhaps slow, one is corrected at once
	if (!bReady || !IsUsable(Now))
	{
		return LastSeen;
	}
	const double Error = Lags.Get(Now) - Lag;
	if (std::fabs(Error) > Jump)
	{
		Lag += Error;
		LastSeen = Now - Lag;
	}
	else
	{
		const double Most = Lags.Num() < Settling ? Jump : std::max(Now - LastNow, 0.0) * LargestSlew;
		Lag += std::clamp(Error, -Most, Most);
	}
	LastNow = std::max(LastNow, Now);
	LastSeen = std::max(LastSeen, Now - Lag);
	return LastSeen;
}

std::uint8_t LatencyMeter::Stamp(double Now)
{
	const std::uint8_t Id = NextId++;
	Pending[Id % Pending.size()] = {Now, Id};
	return Id;
}

double LatencyMeter::Jitter(double Now) const
{
	return std::clamp(Trips.Mean() - RoundTrip(Now), 0.0, 0.1);
}

bool LatencyMeter::Echo(std::uint8_t Id, double Now)
{
	Sent& Entry = Pending[Id % Pending.size()];
	if (Entry.Id != Id || !(Now >= Entry.Time))
	{
		return false;
	}
	Trips.Add(Now - Entry.Time, Now);
	Entry = {};
	return true;
}
}
