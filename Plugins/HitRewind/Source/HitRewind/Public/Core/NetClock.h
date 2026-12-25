#pragma once

#include <array>
#include <cstdint>

namespace reuse::hitrewind
{
/**
 * The lowest of the last 32 values. A value counts for less as it ages, so a lasting change wins
 * within seconds, while jitter and spikes, which only ever add delay, are never picked.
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
	std::array<Entry, 32> Entries;
	std::uint32_t Count = 0;
	std::uint32_t Next = 0;
};

/**
 * Client: which server moment is arriving right now?
 *
 * The server sends its time together with its actor updates. "Local time minus server time" is then
 * the clock difference plus the travel time, exactly the lag of what is on screen, so neither the
 * clock difference nor unequal up and down latency has to be known. The result never runs backwards
 * and is corrected smoothly.
 */
class ClientClock
{
public:
	/** RoundTrip is the server's measurement for this client, 0 when it has none yet. */
	bool AddStamp(double ServerTime, double RoundTrip, double Now);
	bool IsReady() const { return bReady; }

	/** Server time of the newest state that can have arrived. Subtract your interpolation delay. */
	double NewestSeen(double Now);
	/** The server's clock at this moment. Off by half the difference between up and down latency. */
	double ServerNow(double Now) { return NewestSeen(Now) + HalfRoundTrip; }
	double RoundTrip() const { return HalfRoundTrip * 2; }

private:
	LowestRecent Lags;
	double Lag = 0;
	double HalfRoundTrip = 0;
	double LastNow = 0;
	double LastSeen = 0;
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
		double Time = -1;
		std::uint8_t Id = 0;
	};
	std::array<Sent, 32> Pending;
	LowestRecent Trips;
	std::uint8_t NextId = 0;
};
}
