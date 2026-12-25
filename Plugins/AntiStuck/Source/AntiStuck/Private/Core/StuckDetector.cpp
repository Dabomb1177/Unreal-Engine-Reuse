#include "Core/StuckDetector.h"

#include <algorithm>

namespace reuse::antistuck
{
namespace
{
constexpr double BucketTime = 0.1;
/** The most time one update may count for. Movement itself gives up on longer frames, so must we. */
constexpr double MaxCredit = 0.25;
/** Progress that is always enough, in cm/s, so characters far slower than their nominal speed pass. */
constexpr double EnoughSpeed = 14;
constexpr double EnoughShare = 0.15;
constexpr double QuickWindow = 0.3;
constexpr double LongWindow = 5;
constexpr double FullTurn = 6.283185307179586;

bool MadeProgress(double Progress, double Demand, double Time, double Strictness = 1)
{
	return Progress >= Strictness * std::min(EnoughShare * Demand, EnoughSpeed * Time);
}
}

double Detector::Totals::Progress() const
{
	// Straight along a wall it gets somewhere too, however little of that is the wanted direction.
	const bool bSteady = Along > 0 && Net() >= 0.8 * Travel;
	return std::max(bSteady ? Net() : std::min<double>(Along, Net()), double(Gain));
}

void Detector::Reset()
{
	Head = Count = SinceLongCheck = Depth = 0;
	Open = {};
	bStarted = bSuspicious = bInAir = false;
	State = Motion::Standing;
	PeerGone = ParkedFor = FirstFor = AirStill = IdleTime = 0;
	AirDrift = {};
}

Detector::Totals Detector::Sum(double Seconds) const
{
	Totals T{};
	for (int I = 0; I < Count; ++I)
	{
		const Bucket& B = Buckets[static_cast<std::size_t>((Head - 1 - I + 2 * Capacity) % Capacity)];
		T.Time += B.Time; T.Demand += B.Demand; T.Travel += B.Travel; T.Along += B.Along; T.Gain += B.Gain;
		T.GoalTravel += B.GoalTravel; T.Turn += B.Turn; T.SolidTime += B.SolidTime;
		T.QueueTime += B.QueueTime;
		T.X += B.X; T.Y += B.Y; T.Z += B.Z; T.Flips += B.Flips;
		if (T.Time >= Seconds - 1e-3)
		{
			T.bFull = true;
			break;
		}
	}
	return T;
}

void Detector::CloseBucket()
{
	if (Count > 0)
	{
		const Bucket& Before = Buckets[static_cast<std::size_t>((Head - 1 + Capacity) % Capacity)];
		const Vec A{Before.X, Before.Y, 0}, B{Open.X, Open.Y, 0};
		const double Turn = A.Length2() > 3 && B.Length2() > 3 ? std::atan2(A.Cross2(B), A.Dot2(B)) : 0;
		if (std::fabs(Turn) < 2)
		{
			Open.Turn = static_cast<float>(Turn); // Sharper is going back and forth, not a circle.
		}
	}
	Buckets[static_cast<std::size_t>(Head)] = Open;
	Head = (Head + 1) % Capacity;
	Count = std::min(Count + 1, Capacity);
	Open = {};
}

Motion Detector::JudgeAir(const Sample& Now, const Vec& Own, double Credit)
{
	if (!bInAir)
	{
		Reset();
		bStarted = bInAir = true;
		Last = Now;
	}
	AirDrift = AirDrift + Own;
	AirStill += Credit;
	if (AirDrift.Length() > 10 || Now.Desired.Length2() < 1)
	{
		AirDrift = {};
		AirStill = 0;
	}
	// Caught between two surfaces, the engine can leave a character falling for ever on the spot.
	return AirStill >= 1.5 ? Motion::Stuck : Motion::Airborne;
}

bool Detector::JudgeQueue(const Contact& Touch, double Credit)
{
	if (Touch.bKnown && Touch.bPeer)
	{
		// Characters that wait for each other in a circle raise this number for ever; a real queue cannot.
		Depth = std::clamp(Touch.PeerDepth, 0, 1 << 20) + 1;
		PeerGone = 0;
		ParkedFor = Touch.bPeerParked ? ParkedFor + Credit : 0;
		FirstFor = Touch.bGoesFirst ? FirstFor + Credit : 0;
	}
	else if (Depth > 0)
	{
		PeerGone += Credit;
		if (PeerGone > 0.5 || !bSuspicious)
		{
			Depth = 0;
			ParkedFor = FirstFor = PeerGone = 0;
		}
	}
	return Depth > 0;
}

Motion Detector::Judge(const Contact& Touch)
{
	const Totals Quick = Sum(QuickWindow);
	bSuspicious = Quick.bFull && !MadeProgress(Quick.Progress(), Quick.Demand, Quick.Time, 2.3) && !Quick.IsPushed();

	const Totals Window = Sum(Config.ConfirmTime);
	const bool bIdle = Window.bFull && !Window.IsPushed()
		&& !MadeProgress(Window.Progress(), Window.Demand, Window.Time);
	if (Depth > 0)
	{
		const bool bJammed = bIdle && (Depth > Config.MaxQueueDepth
			|| ParkedFor > Config.ParkedPatience || FirstFor > Config.ConfirmTime);
		return bJammed ? Motion::Jammed : Motion::Queued;
	}
	if (bIdle)
	{
		const auto Kind = [](const Totals& T)
		{
			return T.Travel < 0.3 * T.Demand || T.Travel < 3 * T.Net() ? Motion::Stuck
				: std::fabs(T.Turn) >= 0.9 * FullTurn ? Motion::Orbiting : Motion::Jittering;
		};
		if (Window.SolidTime >= 0.3 * Window.Time || (Touch.bKnown && Touch.bInside))
		{
			return Kind(Window);
		}
		// Nothing solid explains it. The game may be holding it (a flinch, a slow), so wait much longer.
		const Totals Patient = Sum(3 * Config.ConfirmTime);
		if (Patient.bFull && Patient.QueueTime <= 0 && !Patient.IsPushed() && !MadeProgress(Patient.Progress(), Patient.Demand, Patient.Time)
			&& (Kind(Patient) == Motion::Stuck || Patient.GoalTravel < 0.5 * Patient.Travel))
		{
			return Kind(Patient);
		}
		return Motion::Suspicious;
	}
	if (bSuspicious)
	{
		return Motion::Suspicious;
	}

	// Moving well can still lead nowhere. Movement of the goal is given the benefit of the doubt,
	// because whoever chases a player who runs in circles runs in circles too.
	if ((State == Motion::Orbiting || State == Motion::Jittering || ++SinceLongCheck >= 10) && (Last.bHasPath || Last.bHasGoal))
	{
		SinceLongCheck = 0;
		const Totals Long = Sum(LongWindow);
		if (Long.bFull && Long.Travel >= 0.5 * Long.Demand && Long.Net() <= 0.2 * Long.Travel)
		{
			const bool bAimless = Long.GoalTravel <= 0.15 * Long.Travel;
			const double Turned = std::fabs(Long.Turn);
			if (Last.bHasPath && bAimless && Long.Gain + Long.GoalTravel <= 0.15 * Long.Travel)
			{
				return Turned >= 0.9 * FullTurn ? Motion::Orbiting : Motion::Jittering;
			}
			if (Last.bHasPath && bAimless && Long.Flips >= 3)
			{
				return Motion::Jittering;
			}
			if (!Last.bHasPath && bAimless && Turned >= 1.75 * FullTurn)
			{
				return Motion::Orbiting;
			}
		}
	}
	return Window.Demand > 0 && Window.Along < 0.5 * Window.Demand ? Motion::Slowed : Motion::Flowing;
}

Motion Detector::Update(const Sample& Now, const Contact& Touch)
{
	if (!Now.IsValid())
	{
		return State;
	}
	if (!bStarted)
	{
		Last = Now;
		bStarted = true;
		return State;
	}
	const double Dt = Now.Time - Last.Time;
	if (Dt < -1 || Dt > 10)
	{
		Reset(); // Another clock, or nobody was looking: start again.
		Last = Now;
		bStarted = true;
		return State;
	}
	if (Dt <= 0)
	{
		return State;
	}
	const double Credit = std::min(Dt, MaxCredit);
	const double Wanted = Now.Desired.Length2();
	const Vec Own = Now.Feet - Last.Feet - Now.Carried;

	// Moved by something else than walking: a teleport, a respawn.
	const bool bJumped = Own.Length2() > 150 + 4 * std::max(Wanted, 600.0) * Dt;
	if (bJumped)
	{
		Reset();
	}
	else if (!Now.bGrounded)
	{
		State = JudgeAir(Now, Own, Credit);
	}
	else if (bInAir)
	{
		Reset();
	}
	else if (Wanted < 1)
	{
		// Behaviour trees ask again and again, with a moment of nothing in between.
		if ((IdleTime += Dt) > 0.35)
		{
			Reset();
		}
	}
	else
	{
		IdleTime = 0;
		const Vec Direction = Now.Desired.Unit2();
		const double Travel = Own.Length();
		const double GoalMoved = Now.bHasGoal && Last.bHasGoal ? (Now.Goal - Last.Goal).Length() : 0;
		Open.Time += static_cast<float>(Credit);
		Open.Demand += static_cast<float>(Wanted * Credit);
		Open.Travel += static_cast<float>(Travel);
		Open.Along += static_cast<float>(Own.Dot2(Direction));
		Open.X += static_cast<float>(Own.X);
		Open.Y += static_cast<float>(Own.Y);
		Open.Z += static_cast<float>(Own.Z);
		Open.GoalTravel += static_cast<float>(std::min(GoalMoved, 3000 * Dt + 200));
		if (Now.bHasPath && Last.bHasPath)
		{
			if (Now.PathId == Last.PathId)
			{
				// No step shortens the path by more than its own length, whatever the caller reports.
				Open.Gain += static_cast<float>(std::clamp(Last.Remaining - Now.Remaining, -1.5 * Travel, 1.5 * Travel));
			}
			else if (Now.Remaining > Last.Remaining + 100 && GoalMoved < 10)
			{
				++Open.Flips;
			}
		}
		if (Touch.bKnown && (Touch.bWorld || Touch.bInside))
		{
			Open.SolidTime += static_cast<float>(Credit);
		}
		if (JudgeQueue(Touch, Credit))
		{
			Open.QueueTime += static_cast<float>(Credit);
		}
		if (Open.Time >= BucketTime - 1e-3)
		{
			CloseBucket();
			State = Judge(Touch);
		}
	}
	Last = Now;
	bStarted = true;
	return State;
}

bool Detector::IsHeldAtOnce() const
{
	const Totals T = Sum(Config.KnownPlaceConfirmTime);
	return bSuspicious && Depth == 0 && T.bFull && T.SolidTime > 0 && !T.IsPushed()
		&& !MadeProgress(T.Progress(), T.Demand, T.Time);
}
}
