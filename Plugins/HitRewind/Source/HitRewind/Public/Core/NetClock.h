#pragma once

#include <array>
#include <cstdint>
#include <limits>

namespace reuse::hitrewind
{
/**
 * The lowest of the last 20 values. A value counts for less as it ages, so a lasting change wins
 * within seconds, while jitter and spikes, which only ever add delay, are not picked.
 */
class LowestRecent
{
public:
	void Add(double Value, double Now);
	std::uint32_t Num() const { return Count; }
	double Get(double Now) const;
	double Mean() const;

private:
	struct Entry
	{
		double Value = 0, Time = 0;
	};
	std::array<Entry, 20> Entries;
	std::uint32_t Count = 0;
	std::uint32_t Next = 0;
};

/**
 * Client: which server moment is arriving right now?
 *
 * The server sends its time together with its actor updates. "Local time minus server time" is then
 * the clock difference plus the travel time, exactly the lag of what is on screen, so neither the
 * clock difference nor unequal up and down latency has to be known. The result is corrected smoothly and
 * never runs backwards, unless the server's clock does.
 */
class ClientClock
{
public:
	bool AddStamp(double ServerTime, double Now);
	bool IsReady() const { return bReady; }

	/** Server time of the newest state that can have arrived, 0 before the first stamp. Subtract your
	 *  interpolation delay. */
	double NewestSeen(double Now);

private:
	LowestRecent Lags;
	double Lag = 0;
	double LastNow = 0;
	double LastSeen = 0;
	double NewestStamp = 0;
	bool bReady = false;
};

/**
 * Server: how long does this client need to answer? A client can answer late and so look slower than
 * it is, which is the same as having that connection. It cannot look faster and gain from it.
 */
class LatencyMeter
{
public:
	/** Returns the number to send along with the server time. */
	std::uint8_t Stamp(double Now);
	/** The client returned a number. False when it was not sent, was used before, or is too old. */
	bool Echo(std::uint8_t Id, double Now);
	/** 0 until the first answer: without evidence of delay there is no compensation. */
	double RoundTrip(double Now) const { return Trips.Num() ? Trips.Get(Now) : 0.0; }
	/** How much slower than that the answers are on average, at most 0.1. */
	double Jitter(double Now) const;

private:
	struct Sent
	{
		double Time = std::numeric_limits<double>::infinity(); // nothing sent
		std::uint8_t Id = 0;
	};
	std::array<Sent, 32> Pending;
	LowestRecent Trips;
	std::uint8_t NextId = 0;
};
}
