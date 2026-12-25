#include "Core/ShotJudge.h"

#include <numbers>

namespace reuse::hitrewind
{
namespace
{
constexpr double Radians = std::numbers::pi / 180;
constexpr double LongestSwing = 0.3;

Weapon Usable(Weapon W)
{
	W.Interval = Bounded(W.Interval, 0.01, 3600);
	W.Range = Bounded(W.Range, 1, 1e6);
	W.Radius = Bounded(W.Radius, 0, 500);
	W.Pellets = std::clamp(W.Pellets, 1, 32);
	W.SpreadDegrees = Bounded(W.SpreadDegrees, 0, 89);
	W.MostTargets = std::clamp(W.MostTargets, 1, 8);
	W.PierceScale = Bounded(W.PierceScale, 0, 1);
	W.ArcDegrees = Bounded(W.ArcDegrees, 1, 360);
	W.TiltDegrees = Bounded(W.TiltDegrees, -180, 180);
	W.SwingSeconds = Bounded(W.SwingSeconds, 0, LongestSwing);
	W.Speed = Bounded(W.Speed, 1, 1e6);
	W.Gravity = Bounded(W.Gravity, -1e5, 1e5);
	return W;
}

/** SplitMix64: every input bit affects every output bit. */
std::uint64_t Scramble(std::uint64_t V)
{
	V += 0x9E3779B97F4A7C15ull;
	V = (V ^ (V >> 30)) * 0xBF58476D1CE4E5B9ull;
	V = (V ^ (V >> 27)) * 0x94D049BB133111EBull;
	return V ^ (V >> 31);
}

/** Two directions square to Forward. Right is level with the ground. */
void RightAndUp(const Vec3& Forward, Vec3& OutRight, Vec3& OutUp)
{
	OutRight = Normalized(Cross(std::fabs(Forward.Z) < 0.999 ? Vec3{0, 0, 1} : Vec3{1, 0, 0}, Forward));
	OutUp = Cross(Forward, OutRight);
}

/** The rate that K of N observations show at least, allowing for luck (Wilson bound, 1 in 2000). */
double RateAtLeast(double K, double N)
{
	constexpr double Z = 3.3;
	if (N < 1)
	{
		return 0;
	}
	const double P = K / N;
	const double Spread = Z * std::sqrt(P * (1 - P) / N + Z * Z / (4 * N * N));
	return (P + Z * Z / (2 * N) - Spread) / (1 + Z * Z / N);
}

void RemoveSpared(std::vector<Hit>& Found, const PoseHistory& History, const Friends& Spared)
{
	std::erase_if(Found, [&](const Hit& H)
		{ return H.Target == Spared.Self || (Spared.Team && History.TeamOf(H.Target) == Spared.Team); });
}

void AddHit(std::vector<ShotHit>& Hits, const Hit& Found, std::uint32_t Pellet, double Left, const Vec3& Direction,
	HitOutcome Outcome)
{
	const double Scale = Found.DamageScale * Left;
	for (ShotHit& Known : Hits)
	{
		if (Known.Target == Found.Target)
		{
			if (Found.DamageScale > Known.DamageScale)
			{
				static_cast<Hit&>(Known) = Found;
				Known.Direction = Direction;
			}
			Known.Pellets |= 1u << Pellet;
			Known.Scale += Scale;
			return;
		}
	}
	ShotHit New;
	static_cast<Hit&>(New) = Found;
	New.Outcome = Outcome;
	New.Pellets = 1u << Pellet;
	New.Scale = Scale;
	New.Direction = Direction;
	Hits.push_back(New);
}
}

double ShooterReport::Shots() const
{
	double Sum = 0;
	for (const double Count : Verdicts)
	{
		Sum += Count;
	}
	return Sum;
}

std::uint32_t ShooterReport::Flags() const
{
	return (RateAtLeast(Shots() - Accepted(), Shots()) > 0.2 ? ManyRefused : 0u)
		| (RateAtLeast(ShiftedTimes, Accepted()) > 0.25 ? ShiftsTime : 0u)
		| (RateAtLeast(Hits, Accepted()) > 0.97 ? NeverMisses : 0u)
		| (RateAtLeast(WeakSpotHits, Hits) > 0.8 ? OnlyWeakSpots : 0u);
}

void ShooterReport::Forget()
{
	if (Shots() < 2000)
	{
		return;
	}
	for (double& Count : Verdicts)
	{
		Count /= 2;
	}
	for (double* Sum : {&Hits, &WeakSpotHits, &ShiftedTimes, &RewindSum, &CorrectionSum, &Corrections})
	{
		*Sum /= 2;
	}
}

void Shooter::RecordOrigin(double Now, const Vec3& Origin)
{
	if (IsUsable(Now) && IsUsable(Origin))
	{
		Places[NextPlace] = {Now, Origin};
		NextPlace = (NextPlace + 1) % Places.size();
	}
}

void Shooter::Restart()
{
	Latency = {};
	Places = {};
	NextShot = LastShot = LastView = -1e9;
	LateReserve = 0;
}

void Shooter::SetAmmo(std::uint8_t WeaponIndex, std::int32_t Rounds)
{
	if (WeaponIndex >= Ammo.size())
	{
		Ammo.resize(WeaponIndex + std::size_t(1), -1);
	}
	Ammo[WeaponIndex] = std::max(Rounds, -1);
}

bool Shooter::TakeSequence(std::uint32_t Sequence)
{
	// Honest numbers have no gaps. A huge one would use up the numbers of whoever fires this weapon next.
	constexpr std::uint64_t LargestGap = 1 << 16;
	if (Sequence == 0 || Sequence + std::uint64_t(64) <= Highest || Sequence > Highest + LargestGap)
	{
		return false;
	}
	if (Sequence > Highest)
	{
		const std::uint32_t Step = Sequence - Highest;
		Seen = Step < 64 ? (Seen << Step) | 1 : 1;
		Highest = Sequence;
		return true;
	}
	const std::uint64_t Bit = std::uint64_t(1) << (Highest - Sequence);
	const bool bNew = !(Seen & Bit);
	Seen |= Bit;
	return bNew;
}

Verdict Shooter::CheckOrigin(const Vec3& Origin, double Now, const Rules& R, const WorldGeometry& World) const
{
	// Compare with the path of the last moments rather than one point: movement and shots travel
	// separately, so either can be ahead of the other.
	double Best = std::numeric_limits<double>::infinity();
	Vec3 Closest;
	const Place* Later = nullptr;
	for (std::size_t I = 0; I < Places.size(); ++I)
	{
		const Place& P = Places[(NextPlace + Places.size() - 1 - I) % Places.size()];
		if (std::isinf(P.Time) || (Later && P.Time < Now - R.OriginWindow))
		{
			break;
		}
		const bool bMoved = Later && DistanceBetween(P.Position, Later->Position) < R.OriginTolerance;
		const Vec3 Point = ClosestOnSegment({P.Position, bMoved ? Later->Position : P.Position}, Origin);
		if (DistanceBetween(Point, Origin) < Best)
		{
			Best = DistanceBetween(Point, Origin);
			Closest = Point;
		}
		Later = &P;
	}
	if (!(Best <= R.OriginTolerance))
	{
		return Verdict::OriginTooFar;
	}
	// Otherwise the tolerance could be used to shoot from the other side of a thin wall.
	const bool bClear = Best < 1 || World.ClearDistance(Closest, Normalized(Origin - Closest), Best, 0) >= Best - 0.5;
	return bClear ? Verdict::Accepted : Verdict::OriginBlocked;
}

double Shooter::JudgedTime(const ShotRequest& Request, double Now, const Rules& R, const PoseHistory& History)
{
	const double Expected = bLocal ? 0 : Latency.RoundTrip(Now) + R.InterpolationDelay;
	LateReserve = std::min(LateReserve + std::max(Now - LastShot, 0.0) * R.LateRefill, R.MostRewind);

	const double Claimed = Request.ViewTime != 0 ? Now - Request.ViewTime : Expected;
	double Age = std::max(Claimed, Expected - R.JitterTolerance);
	const double Late = Age - (Expected + R.JitterTolerance + (bLocal ? 0 : Latency.Jitter(Now)));
	if (Late > 0)
	{
		const double Granted = std::min(Late, LateReserve);
		LateReserve -= Granted;
		Age -= Late - Granted;
	}
	Age = std::clamp(Age, 0.0, R.MostRewind);
	Report.ShiftedTimes += Late > 0.01 || std::fabs(Claimed - Age) > 0.01 ? 1 : 0;

	double Time = Now - Age;
	if (Request.Sequence == Highest)
	{
		Time = std::max(Time, LastView); // what was on screen only moves forward
		LastView = Time;
	}

	const double Low = std::max(Time - R.SeenWindow, Now - R.MostRewind);
	const double High = std::min(Time + R.SeenWindow, Now);
	if (Request.Seen.Target.IsSet() && !bLocal)
	{
		const double Matched = History.MomentSeenAt(Request.Seen.Target, Request.Seen.Root, Low, High, Time);
		Report.CorrectionSum += Matched - Time;
		Report.Corrections += 1;
		Time = Matched;
	}
	Report.RewindSum += Now - Time;
	return Time;
}

Vec3 SpreadDirection(const Vec3& Forward, double HalfAngleDegrees, std::uint64_t Key, std::uint32_t ShotIndex,
	std::uint32_t Pellet)
{
	if (!(HalfAngleDegrees > 0))
	{
		return Forward;
	}
	constexpr double Unit = 1.0 / 18446744073709551616.0;
	const std::uint64_t Seed = Scramble(Key ^ Scramble((std::uint64_t(ShotIndex) << 8) | Pellet));
	const double Turn = double(Seed) * Unit * 2 * std::numbers::pi;
	// The square root spreads the pellets evenly over the disc.
	const double Off = std::sqrt(double(Scramble(Seed)) * Unit) * std::tan(HalfAngleDegrees * Radians);
	Vec3 Right;
	Vec3 Up;
	RightAndUp(Forward, Right, Up);
	return Normalized(Forward + Right * (Off * std::cos(Turn)) + Up * (Off * std::sin(Turn)));
}

void SwingBlade(const Weapon& InWeapon, const Vec3& Origin, const Vec3& Direction, std::vector<BladeStep>& Out)
{
	constexpr double LargestStep = 10; // degrees; the tip then strays from the arc by under 0.4 % of its length
	const Weapon W = Usable(InWeapon);
	Vec3 Right;
	Vec3 Up;
	RightAndUp(Direction, Right, Up);
	const Vec3 Side = Right * std::cos(W.TiltDegrees * Radians) + Up * std::sin(W.TiltDegrees * Radians);
	const auto BladeAt = [&](double Part)
	{
		const double Angle = (0.5 - Part) * W.ArcDegrees * Radians;
		return Segment{Origin, Origin + (Direction * std::cos(Angle) + Side * std::sin(Angle)) * W.Range};
	};
	Out.clear();
	const int Num = int(std::ceil(W.ArcDegrees / LargestStep));
	for (int I = 0; I < Num; ++I)
	{
		const double From = double(I) / Num;
		const double To = double(I + 1) / Num;
		Out.push_back({From, To, {BladeAt(From), BladeAt(To), W.Radius}});
	}
}

ShotJudge::ShotJudge(const Rules& InRules) : R(InRules)
{
	R.MostRewind = Bounded(R.MostRewind, 0, 2);
	R.InterpolationDelay = Bounded(R.InterpolationDelay, 0, 1);
	R.JitterTolerance = Bounded(R.JitterTolerance, 0, 1);
	R.LateRefill = Bounded(R.LateRefill, 0, 1);
	R.SeenWindow = Bounded(R.SeenWindow, 0, 1);
	R.ClaimTolerance = Bounded(R.ClaimTolerance, 0, 100);
	R.OvershootWindow = Bounded(R.OvershootWindow, 0, 1);
	R.MostOvershoot = Bounded(R.MostOvershoot, 0, 500);
	R.OriginTolerance = Bounded(R.OriginTolerance, 1, 1e6);
	R.OriginWindow = Bounded(R.OriginWindow, 0, 2);
	R.FireRateTolerance = Bounded(R.FireRateTolerance, 0, 2);
	R.MostCatchUp = Bounded(R.MostCatchUp, 0, 2);
}

Verdict ShotJudge::Judge(Shooter& By, const Weapon& InWeapon, const ShotRequest& InRequest, double Now,
	const PoseHistory& History, const WorldGeometry& World, ShotResult& Out)
{
	const Weapon W = Usable(InWeapon);
	Out.Hits.clear();
	Out.Flight = {};
	Out.Time = Now;
	Out.SpreadIndex = By.Accepted;

	ShotRequest Request = InRequest;
	const double Size = LengthOf(Request.Direction);
	const auto Decide = [&]
	{
		if (!IsUsable(Now) || !IsUsable(Request.Origin) || !IsUsable(Request.Direction) || !IsUsable(Request.ViewTime)
			|| !(Size > 0.5 && Size < 2))
		{
			return Verdict::Malformed;
		}
		if (!By.TakeSequence(Request.Sequence))
		{
			return Verdict::Replayed;
		}
		if (!By.bMayFire)
		{
			return Verdict::NotAllowed;
		}
		if (By.NextShot > Now)
		{
			return Verdict::TooFast;
		}
		if (By.GetAmmo(Request.WeaponIndex) == 0)
		{
			return Verdict::NoAmmo;
		}
		return By.CheckOrigin(Request.Origin, Now, R, World);
	};
	Out.Decision = Decide();
	By.Report.Forget();
	By.Report.Verdicts[std::size_t(Out.Decision)] += 1;
	if (Out.Decision != Verdict::Accepted)
	{
		return Out.Decision;
	}

	// Refill 1 % faster than the weapon fires, or a client whose clock runs fast would be refused in
	// the end.
	const double Early = R.FireRateTolerance + std::min(By.Latency.RoundTrip(Now) + By.Latency.Jitter(Now), R.MostRewind);
	By.NextShot = std::max(By.NextShot, Now - Early) + W.Interval * 0.99;
	if (Request.WeaponIndex < By.Ammo.size() && By.Ammo[Request.WeaponIndex] > 0)
	{
		--By.Ammo[Request.WeaponIndex];
	}
	Request.Direction = Request.Direction * (1 / Size);
	Out.Time = By.JudgedTime(Request, Now, R, History);
	By.LastShot = Now;
	Leniency Seen{Request.Seen.Target, Request.Seen.Shape, R.ClaimTolerance, {}};
	if (!By.bLocal)
	{
		Seen.Offset = History.Overshoot(Seen.Target, Request.Seen.Root, Out.Time, R.OvershootWindow, R.MostOvershoot);
	}

	if (W.Kind == WeaponKind::Bullet)
	{
		Bullets(By, W, Request, Seen, History, World, Out);
	}
	else if (W.Kind == WeaponKind::Melee)
	{
		Swing(By, W, Request, Seen, History, World, Out);
	}
	else
	{
		Projectile& Flight = Out.Flight;
		Flight.Settings = W;
		Flight.Spared = By.Spared;
		Flight.Start = Flight.Position = Request.Origin;
		Flight.Velocity = SpreadDirection(Request.Direction, W.SpreadDegrees, By.SpreadKey, By.Accepted, 0) * W.Speed;
		Flight.Time = std::max(Out.Time, Now - R.MostCatchUp);
		Flight.bFlying = true;
		Advance(Flight, Now, History, World, Out.Hits);
	}
	++By.Accepted;

	for (ShotHit& Each : Out.Hits)
	{
		if (W.Kind != WeaponKind::Projectile)
		{
			Each.Outcome = OutcomeOf(Each, Request.Origin, Now, History, World);
		}
	}
	const auto Weak = [](const ShotHit& H) { return H.DamageScale > 1; };
	By.Report.Hits += Out.Hits.empty() ? 0 : 1;
	By.Report.WeakSpotHits += std::any_of(Out.Hits.begin(), Out.Hits.end(), Weak) ? 1 : 0;
	return Out.Decision;
}

void ShotJudge::Bullets(const Shooter& By, const Weapon& W, const ShotRequest& Request, const Leniency& Seen,
	const PoseHistory& History, const WorldGeometry& World, ShotResult& Out)
{
	for (std::uint32_t Pellet = 0; Pellet < std::uint32_t(W.Pellets); ++Pellet)
	{
		const Vec3 Direction = SpreadDirection(Request.Direction, W.SpreadDegrees, By.SpreadKey, By.Accepted, Pellet);
		Leniency Lenient = Seen;
		if (!(Request.Seen.Pellets >> Pellet & 1))
		{
			Lenient.Distance = 0; // the shooter saw this pellet miss
		}
		Found.clear();
		History.TraceRay(Out.Time, Request.Origin, Direction, W.Range, W.Radius, Lenient, Found);
		RemoveSpared(Found, History, By.Spared);
		if (Found.empty())
		{
			continue;
		}
		const std::size_t Num = std::min(Found.size(), std::size_t(W.MostTargets));
		std::partial_sort(Found.begin(), Found.begin() + std::ptrdiff_t(Num), Found.end(), [](const Hit& A, const Hit& B)
			{ return A.Distance != B.Distance ? A.Distance < B.Distance : A.Target.Slot < B.Target.Slot; });
		const double Clear = World.ClearDistance(Request.Origin, Direction, Found[Num - 1].Distance, 0);
		double Left = 1;
		for (std::size_t I = 0; I < Num && Found[I].Distance <= Clear; ++I)
		{
			AddHit(Out.Hits, Found[I], Pellet, Left, Direction, HitOutcome::Damage);
			Left *= W.PierceScale;
		}
	}
}

void ShotJudge::Swing(const Shooter& By, const Weapon& W, const ShotRequest& Request, const Leniency& Seen,
	const PoseHistory& History, const WorldGeometry& World, ShotResult& Out)
{
	SwingBlade(W, Request.Origin, Request.Direction, Steps);
	std::int32_t Num = 0;
	double Left = 1;
	for (const BladeStep& Step : Steps)
	{
		Found.clear();
		History.Sweep(Out.Time - (1 - Step.From) * W.SwingSeconds, Out.Time - (1 - Step.To) * W.SwingSeconds, Step.Blade,
			Seen, Found);
		RemoveSpared(Found, History, By.Spared);
		std::sort(Found.begin(), Found.end(), [](const Hit& A, const Hit& B)
			{ return A.Distance != B.Distance ? A.Distance < B.Distance : A.Target.Slot < B.Target.Slot; });
		for (Hit& Touched : Found)
		{
			const bool bKnown = std::any_of(Out.Hits.begin(), Out.Hits.end(), [&](const ShotHit& H) { return H.Target == Touched.Target; });
			const Vec3 To = Touched.Point - Request.Origin;
			Touched.Distance = LengthOf(To);
			if (bKnown || Num >= W.MostTargets
				|| World.ClearDistance(Request.Origin, Normalized(To), Touched.Distance, 0) < Touched.Distance - 1)
			{
				continue;
			}
			AddHit(Out.Hits, Touched, 0, Left, Normalized(To, Request.Direction), HitOutcome::Damage);
			Left *= W.PierceScale;
			++Num;
		}
	}
}

void ShotJudge::Advance(Projectile& Flight, double Now, const PoseHistory& History, const WorldGeometry& World,
	std::vector<ShotHit>& Out)
{
	constexpr double LargestStep = 1.0 / 60;
	const Weapon& W = Flight.Settings;
	while (Flight.bFlying && Flight.Time < Now)
	{
		const double Step = std::min(LargestStep, Now - Flight.Time);
		const Vec3 From = Flight.Position;
		const Vec3 Move = Flight.Velocity * Step + Vec3{0, 0, -0.5 * W.Gravity * Step * Step};
		const double Length = LengthOf(Move);
		const Vec3 Direction = Normalized(Move);
		const double Wanted = std::min(Length, W.Range - Flight.Travelled);
		const double Clear = std::clamp(World.ClearDistance(From, Direction, Wanted, W.Radius), 0.0, Wanted);
		const double Part = Length > 0 ? Clear / Length : 0;
		const Vec3 To = From + Direction * Clear;

		Found.clear();
		History.Sweep(Flight.Time, Flight.Time + Step * Part, {{From, From}, {To, To}, W.Radius}, {}, Found);
		RemoveSpared(Found, History, Flight.Spared);
		std::sort(Found.begin(), Found.end(), [](const Hit& A, const Hit& B)
			{ return A.Distance != B.Distance ? A.Distance < B.Distance : A.Target.Slot < B.Target.Slot; });
		for (Hit& Touched : Found)
		{
			TargetHandle* const Last = Flight.Struck + Flight.StruckCount;
			if (std::find(Flight.Struck, Last, Touched.Target) != Last)
			{
				continue;
			}
			const double Along = Clear * Touched.Distance;
			Touched.Distance = Flight.Travelled + Along;
			AddHit(Out, Touched, 0, Flight.Scale, Direction, OutcomeOf(Touched, Flight.Start, Now, History, World));
			*Last = Touched.Target;
			Flight.Scale *= W.PierceScale;
			if (++Flight.StruckCount >= W.MostTargets)
			{
				Flight.bFlying = false;
				Flight.Position = From + Direction * Along;
				Flight.Time = Touched.Time;
				return;
			}
		}
		Flight.Position = To;
		Flight.Velocity.Z -= W.Gravity * Step;
		Flight.Travelled += Clear;
		Flight.Time += Step;
		Flight.bHitWorld = Clear < Wanted;
		Flight.bFlying = !Flight.bHitWorld && Flight.Travelled < W.Range;
	}
}

HitOutcome ShotJudge::OutcomeOf(const Hit& Struck, const Vec3& Origin, double Now, const PoseHistory& History,
	const WorldGeometry& World)
{
	if (Struck.bEnded)
	{
		return HitOutcome::AlreadyDead;
	}
	const double Protected = Now - History.CoverGraceOf(Struck.Target);
	if (Struck.Time >= Protected || !History.ShapesAt(Struck.Target, Protected, Shapes))
	{
		return HitOutcome::Damage;
	}
	// The shooter saw it further back than the grace allows. That is still fair while it was in the
	// open afterwards: only a target that had already hidden both the part that was hit and its
	// highest part is safe.
	const auto IsVisible = [&](const Capsule& Shape)
	{
		const Vec3 To = (Shape.Line.A + Shape.Line.B) * 0.5 - Origin;
		return World.ClearDistance(Origin, Normalized(To), LengthOf(To), 0) >= LengthOf(To) - Shape.Radius;
	};
	const auto Highest = std::max_element(Shapes.begin(), Shapes.end(), [](const Capsule& A, const Capsule& B)
		{ return A.Line.A.Z + A.Line.B.Z < B.Line.A.Z + B.Line.B.Z; });
	return IsVisible(Shapes[Struck.Shape]) || IsVisible(*Highest) ? HitOutcome::Damage : HitOutcome::ReachedCover;
}

bool ShotPredictor::TryFire(double Now, const Weapon& W, std::uint32_t& OutSequence)
{
	if (!IsReady(Now))
	{
		return false;
	}
	// Frames rarely end exactly when the weapon is ready. Carrying the rest of a frame over keeps the
	// average rate exact.
	Ready = (Now - Ready < 0.05 ? Ready : Now) + Usable(W).Interval;
	OutSequence = Next++;
	return true;
}

Claim ShotPredictor::Predict(ShotJudge& Judge, const Weapon& W, const ShotRequest& Request, double Now,
	const PoseHistory& Screen, const WorldGeometry& World, ShotResult& Out) const
{
	Shooter Self(SpreadKey);
	Self.bLocal = true;
	Self.Spared = Spared;
	Self.Accepted = SpreadIndex(Request.Sequence);
	Self.Highest = Request.Sequence - 1;
	Self.RecordOrigin(Now, Request.Origin);
	ShotRequest Local = Request;
	Local.ViewTime = Now;
	Local.Seen = {};
	Judge.Judge(Self, W, Local, Now, Screen, World, Out);

	const auto Best = std::max_element(Out.Hits.begin(), Out.Hits.end(), [](const ShotHit& A, const ShotHit& B)
		{ return A.Scale < B.Scale; });
	Claim Seen;
	Transform Root;
	if (Best != Out.Hits.end() && W.Kind != WeaponKind::Projectile && Screen.RootAt(Best->Target, Now, Root))
	{
		// One shape cannot speak for several pellets.
		Seen = {Best->Target, W.Pellets > 1 ? NoShape : Best->Shape, Best->Pellets, Root.Position};
	}
	return Seen;
}

void ShotPredictor::OnServerState(std::uint32_t LastSequence, std::uint32_t AcceptedShots)
{
	if (LastSequence >= Judged)
	{
		Judged = LastSequence;
		Accepted = AcceptedShots;
		Next = std::max(Next, LastSequence + 1);
	}
}
}
