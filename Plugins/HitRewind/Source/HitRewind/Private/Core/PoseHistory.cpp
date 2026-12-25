#include "Core/PoseHistory.h"

#include <utility>

namespace reuse::hitrewind
{
namespace
{
constexpr double RootUnits = 64;  // per centimetre
constexpr double LineUnits = 16;
constexpr double FarthestRoot = 3e7; // keeps the root inside 32 bits

/** A hit this little deeper still counts as the more valuable shape: capsules overlap at the joints,
 *  so a shot at the head often enters the neck first. */
constexpr double OverlapDepth = 5;

void Pack(const Vec3& V, std::int16_t (&Out)[3])
{
	const auto One = [](double Value) { return std::int16_t(std::lround(std::clamp(Value * LineUnits, -32767.0, 32767.0))); };
	Out[0] = One(V.X);
	Out[1] = One(V.Y);
	Out[2] = One(V.Z);
}

Vec3 Unpack(const std::int16_t (&From)[3], const std::int16_t (&To)[3], double Alpha)
{
	constexpr double Unit = 1 / LineUnits;
	return {(From[0] + (To[0] - From[0]) * Alpha) * Unit, (From[1] + (To[1] - From[1]) * Alpha) * Unit,
		(From[2] + (To[2] - From[2]) * Alpha) * Unit};
}
}

bool PickShape(std::span<const ShapeInfo> Shapes, const Segment* Lines, const Vec3& Origin, const Vec3& Direction,
	double Length, double Radius, double Extra, std::uint8_t Preferred, std::uint8_t& OutShape, double& OutDistance)
{
	double Enter = 0;
	double Exit = 0;
	const auto Test = [&](std::size_t I, double Grow)
	{
		return IntersectCapsule(Origin, Direction, Length, {Lines[I], Shapes[I].Radius + Grow}, Enter, Exit);
	};
	if (Extra > 0 && Preferred < Shapes.size() && Test(Preferred, Radius + Extra))
	{
		OutShape = Preferred;
		OutDistance = Enter;
		return true;
	}
	for (const double Grow : {Radius, Radius + Extra})
	{
		double Enters[MostShapes];
		double First = std::numeric_limits<double>::infinity();
		for (std::size_t I = 0; I < Shapes.size(); ++I)
		{
			Enters[I] = Test(I, Grow) ? Enter : std::numeric_limits<double>::infinity();
			First = std::min(First, Enters[I]);
		}
		if (First <= Length)
		{
			OutDistance = First;
			OutShape = NoShape;
			for (std::size_t I = 0; I < Shapes.size(); ++I)
			{
				if (Enters[I] <= First + OverlapDepth
					&& (OutShape == NoShape || Shapes[I].DamageScale > Shapes[OutShape].DamageScale))
				{
					OutShape = std::uint8_t(I);
				}
			}
			return true;
		}
		if (Extra <= 0)
		{
			break;
		}
	}
	return false;
}

PoseHistory::PoseHistory(const HistoryConfig& InConfig) : Config(InConfig)
{
	Config.KeepSeconds = Bounded(Config.KeepSeconds, 0.05, 5);
	Config.SamplesPerSecond = Bounded(Config.SamplesPerSecond, 5, 240);
	Config.TeleportSpeed = Bounded(Config.TeleportSpeed, 100, 1e9);
	Capacity = std::uint32_t(std::ceil(Config.KeepSeconds * Config.SamplesPerSecond)) + 3;
}

const PoseHistory::Target* PoseHistory::Find(TargetHandle Handle) const
{
	return Handle.Slot < Targets.size() && Targets[Handle.Slot].bInUse
			&& Targets[Handle.Slot].Generation == Handle.Generation ? &Targets[Handle.Slot] : nullptr;
}

bool PoseHistory::AreUsable(std::span<const Segment> Pose)
{
	return std::all_of(Pose.begin(), Pose.end(), [](const Segment& S) { return IsUsable(S.A) && IsUsable(S.B); });
}

void PoseHistory::AssignShapes(Target& T, std::span<const ShapeInfo> Shapes)
{
	T.Shapes.assign(Shapes.begin(), Shapes.end());
	for (ShapeInfo& Shape : T.Shapes)
	{
		Shape.Radius = Bounded(Shape.Radius, 0.1, 1000);
		Shape.DamageScale = Bounded(Shape.DamageScale, 0, 1000);
	}
	T.Lines.resize(Capacity * Shapes.size());
}

TargetHandle PoseHistory::Add(std::span<const ShapeInfo> Shapes)
{
	if (!AreUsable(Shapes) || (Free.empty() && Targets.size() >= Config.MostTargets))
	{
		return {};
	}
	std::uint32_t Slot = std::uint32_t(Targets.size());
	if (Free.empty())
	{
		Targets.emplace_back();
		Bounds.emplace_back();
	}
	else
	{
		Slot = Free.back();
		Free.pop_back();
	}
	Target& T = Targets[Slot];
	AssignShapes(T, Shapes);
	T.Frames.resize(Capacity);
	T.First = T.Count = T.UntilRefit = 0;
	T.EndTime = std::numeric_limits<double>::infinity();
	T.CoverGrace = std::numeric_limits<double>::infinity();
	T.Team = 0;
	T.bInUse = true;
	T.bForgotStart = false;
	Bounds[Slot].Radius = -1;
	++Used;
	return {Slot, T.Generation};
}

void PoseHistory::Configure(TargetHandle Handle, std::uint8_t Team, double CoverGrace)
{
	if (Find(Handle))
	{
		Targets[Handle.Slot].Team = Team;
		Targets[Handle.Slot].CoverGrace = Bounded(CoverGrace, 0, std::numeric_limits<double>::infinity());
	}
}

bool PoseHistory::SetShapes(TargetHandle Handle, std::span<const ShapeInfo> Shapes, std::span<const Segment> Pose)
{
	if (!IsAlive(Handle) || !AreUsable(Shapes) || Pose.size() != Shapes.size() || !AreUsable(Pose))
	{
		return false;
	}
	Target& T = Targets[Handle.Slot];
	AssignShapes(T, Shapes);
	for (std::uint32_t I = 0; I < T.Count; ++I)
	{
		T.Frames[RingIndex(T, I)].Reach = StorePose(T, RingIndex(T, I), Pose);
	}
	if (T.Count)
	{
		Refit(Handle.Slot);
		UpdateBound(Handle.Slot);
	}
	return true;
}

float PoseHistory::StorePose(Target& T, std::uint32_t Index, std::span<const Segment> Pose)
{
	double FarthestSquared = 0;
	double Thickest = 0;
	for (std::size_t I = 0; I < Pose.size(); ++I)
	{
		PackedSegment& Line = T.Lines[Index * Pose.size() + I];
		Pack(Pose[I].A, Line.A);
		Pack(Pose[I].B, Line.B);
		const Vec3 A = Unpack(Line.A, Line.A, 0);
		const Vec3 B = Unpack(Line.B, Line.B, 0);
		FarthestSquared = std::max({FarthestSquared, Dot(A, A), Dot(B, B)});
		Thickest = std::max(Thickest, T.Shapes[I].Radius);
	}
	return float(std::sqrt(FarthestSquared) + Thickest + 0.1); // rounding
}

bool PoseHistory::Record(TargetHandle Handle, double Time, const Transform& Root, std::span<const Segment> Shapes,
	bool bTeleported)
{
	if (!Find(Handle))
	{
		return false;
	}
	Target& T = Targets[Handle.Slot];
	const Vec3& P = Root.Position;
	const Quat& Q = Root.Rotation;
	if (T.EndTime < std::numeric_limits<double>::infinity() || Shapes.size() != T.Shapes.size() || !IsUsable(Time)
		|| !IsUsable(P) || std::max({std::fabs(P.X), std::fabs(P.Y), std::fabs(P.Z)}) > FarthestRoot
		|| !IsUsable(Q.X) || !IsUsable(Q.Y) || !IsUsable(Q.Z) || !IsUsable(Q.W)
		|| !AreUsable(Shapes)
		|| (T.Count && Time < FrameAt(T, T.Count - 1).Time))
	{
		return false;
	}

	Frame Sample;
	Sample.Time = Time;
	const Quat Unit = Normalized(Q);
	for (const auto& [Out, Value] : {std::pair{0, P.X}, std::pair{1, P.Y}, std::pair{2, P.Z}})
	{
		Sample.Position[Out] = std::int32_t(std::lround(Value * RootUnits));
	}
	for (const auto& [Out, Value] : {std::pair{0, Unit.X}, std::pair{1, Unit.Y}, std::pair{2, Unit.Z}, std::pair{3, Unit.W}})
	{
		Sample.Rotation[Out] = std::int16_t(std::lround(Value * 32767));
	}

	// The newest sample is replaced until one is due. The latest state is therefore always known, and a
	// high tick rate cannot shorten the memory. Ticks come a little early or late: without the slack every
	// other sample would be lost at a tick rate equal to the sample rate.
	const double Interval = 1 / Config.SamplesPerSecond;
	const double Slack = Interval / 4;
	bool bReplace = false;
	if (T.Count)
	{
		const Frame& Newest = FrameAt(T, T.Count - 1);
		const Vec3 Last = RootOf(T, {T.Count - 1, T.Count - 1, 0}).Position;
		constexpr double AnyStep = 100;
		Sample.bJumped = bTeleported
			|| DistanceBetween(Last, P) > AnyStep + Config.TeleportSpeed * (Time - Newest.Time);
		if (Time == Newest.Time)
		{
			bReplace = true;
			Sample.bJumped |= Newest.bJumped;
		}
		else if (T.Count > 1 && !Sample.bJumped && !Newest.bJumped)
		{
			bReplace = Newest.Time < T.Due - Slack;
		}
	}
	if (!bReplace)
	{
		const double Kept = T.Count ? FrameAt(T, T.Count - 1).Time : Time;
		T.Due = std::clamp(T.Due, Kept - Slack, Kept + Slack) + Interval;
		if (T.Count == Capacity)
		{
			T.First = (T.First + 1) % Capacity;
			T.bForgotStart = true;
		}
		else
		{
			++T.Count;
		}
	}

	const std::uint32_t Index = RingIndex(T, T.Count - 1);
	Sample.Reach = StorePose(T, Index, Shapes);
	T.Frames[Index] = Sample;

	// Grow the bound with every sample and fit it again once the ring has been replaced.
	if (T.UntilRefit == 0)
	{
		Refit(Handle.Slot);
	}
	else
	{
		--T.UntilRefit;
		T.Low = {std::min(T.Low.X, P.X), std::min(T.Low.Y, P.Y), std::min(T.Low.Z, P.Z)};
		T.High = {std::max(T.High.X, P.X), std::max(T.High.Y, P.Y), std::max(T.High.Z, P.Z)};
		T.Reach = std::max(T.Reach, double(Sample.Reach));
	}
	UpdateBound(Handle.Slot);
	return true;
}

void PoseHistory::UpdateBound(std::uint32_t Slot)
{
	const Target& T = Targets[Slot];
	Bounds[Slot] = {(T.Low + T.High) * 0.5, LengthOf(T.High - T.Low) * 0.5 + T.Reach + 0.1};
}

void PoseHistory::Refit(std::uint32_t Slot)
{
	Target& T = Targets[Slot];
	T.UntilRefit = Capacity;
	T.Low = T.High = RootOf(T, {0, 0, 0}).Position;
	T.Reach = 0;
	for (std::uint32_t I = 0; I < T.Count; ++I)
	{
		const Vec3 P = RootOf(T, {I, I, 0}).Position;
		T.Low = {std::min(T.Low.X, P.X), std::min(T.Low.Y, P.Y), std::min(T.Low.Z, P.Z)};
		T.High = {std::max(T.High.X, P.X), std::max(T.High.Y, P.Y), std::max(T.High.Z, P.Z)};
		T.Reach = std::max(T.Reach, double(FrameAt(T, I).Reach));
	}
}

void PoseHistory::End(TargetHandle Handle, double Time)
{
	if (Find(Handle) && IsUsable(Time))
	{
		Targets[Handle.Slot].EndTime = std::min(Targets[Handle.Slot].EndTime, Time);
	}
}

void PoseHistory::Expire(double Now)
{
	for (std::uint32_t Slot = 0; Slot < Targets.size(); ++Slot)
	{
		Target& T = Targets[Slot];
		if (T.bInUse && T.EndTime + Config.KeepSeconds < Now)
		{
			T.bInUse = false;
			++T.Generation;
			Bounds[Slot].Radius = -1;
			Free.push_back(Slot);
			--Used;
		}
	}
}

bool PoseHistory::Locate(const Target& T, double Time, Moment& Out) const
{
	if (!T.Count || !(Time < T.EndTime))
	{
		return false;
	}
	if (Time < FrameAt(T, 0).Time)
	{
		Out = {0, 0, 0};
		return T.bForgotStart; // otherwise it had not appeared yet
	}
	std::uint32_t Low = 0;
	std::uint32_t High = T.Count;
	while (High - Low > 1)
	{
		const std::uint32_t Middle = (Low + High) / 2;
		(FrameAt(T, Middle).Time <= Time ? Low : High) = Middle;
	}
	if (High == T.Count || FrameAt(T, High).bJumped)
	{
		Out = {Low, Low, 0};
	}
	else
	{
		const double Start = FrameAt(T, Low).Time;
		Out = {Low, High, (Time - Start) / (FrameAt(T, High).Time - Start)};
	}
	return true;
}

Transform PoseHistory::RootOf(const Target& T, const Moment& When) const
{
	const Frame& A = FrameAt(T, When.Before);
	const Frame& B = FrameAt(T, When.After);
	const Vec3 From{double(A.Position[0]), double(A.Position[1]), double(A.Position[2])};
	const Vec3 To{double(B.Position[0]), double(B.Position[1]), double(B.Position[2])};
	const auto Turn = [](const Frame& F) { return Quat{double(F.Rotation[0]), double(F.Rotation[1]), double(F.Rotation[2]), double(F.Rotation[3])}; };
	return {Mix(From, To, When.Alpha) * (1 / RootUnits), Mix(Turn(A), Turn(B), When.Alpha)};
}

void PoseHistory::LinesOf(const Target& T, const Moment& When, Segment* Out) const
{
	const std::size_t Num = T.Shapes.size();
	const PackedSegment* From = &T.Lines[RingIndex(T, When.Before) * Num];
	const PackedSegment* To = &T.Lines[RingIndex(T, When.After) * Num];
	for (std::size_t I = 0; I < Num; ++I)
	{
		Out[I] = {Unpack(From[I].A, To[I].A, When.Alpha), Unpack(From[I].B, To[I].B, When.Alpha)};
	}
}

std::uint32_t PoseHistory::TraceRay(double Time, const Vec3& Origin, const Vec3& Direction, double Length,
	double Radius, const Leniency& Lenient, std::vector<Hit>& Out) const
{
	std::uint32_t Tested = 0;
	const double Widest = Radius + Lenient.Distance + LengthOf(Lenient.Offset);
	const auto IsNear = [&](const Vec3& Centre, double Reach)
	{
		const Vec3 To = Centre - Origin;
		const Vec3 Off = To - Direction * std::clamp(Dot(To, Direction), 0.0, Length);
		return Dot(Off, Off) <= Reach * Reach;
	};
	for (std::uint32_t Slot = 0; Slot < Bounds.size(); ++Slot)
	{
		if (Bounds[Slot].Radius < 0 || !IsNear(Bounds[Slot].Centre, Bounds[Slot].Radius + Widest))
		{
			continue;
		}
		const Target& T = Targets[Slot];
		Moment When;
		if (!Locate(T, Time, When))
		{
			continue;
		}
		const Transform Root = RootOf(T, When);
		if (!IsNear(Root.Position, std::max(FrameAt(T, When.Before).Reach, FrameAt(T, When.After).Reach) + Widest))
		{
			continue;
		}
		++Tested;
		Segment Lines[MostShapes];
		LinesOf(T, When, Lines);
		const bool bLenient = Lenient.Target == TargetHandle{Slot, T.Generation};
		const Vec3 From = bLenient ? Origin - Lenient.Offset : Origin;
		Hit Found;
		if (PickShape(T.Shapes, Lines, Root.ToLocal(From), Unrotate(Root.Rotation, Direction), Length, Radius,
				bLenient ? Lenient.Distance : 0, bLenient ? Lenient.Shape : NoShape, Found.Shape, Found.Distance))
		{
			const ShapeInfo& Shape = T.Shapes[Found.Shape];
			Found.Target = {Slot, T.Generation};
			Found.Zone = Shape.Zone;
			Found.DamageScale = Shape.DamageScale;
			Found.bEnded = T.EndTime < std::numeric_limits<double>::infinity();
			Found.Time = Time;
			Found.Point = From + Direction * Found.Distance;
			const Segment World{Root.ToWorld(Lines[Found.Shape].A), Root.ToWorld(Lines[Found.Shape].B)};
			Found.Normal = Normalized(Found.Point - ClosestOnSegment(World, Found.Point), Direction * -1);
			Out.push_back(Found);
		}
	}
	return Tested;
}

std::uint32_t PoseHistory::Sweep(double T0, double T1, const MovingCapsule& Mover, const Leniency& Lenient,
	std::vector<Hit>& Out) const
{
	// The middle of the mover follows this line, and the rest of it stays within Reach of that.
	const Segment Middle{(Mover.Start.A + Mover.Start.B) * 0.5, (Mover.End.A + Mover.End.B) * 0.5};
	const double Reach = Mover.Radius + Lenient.Distance + LengthOf(Lenient.Offset)
		+ 0.5 * std::max(DistanceBetween(Mover.Start.A, Mover.Start.B), DistanceBetween(Mover.End.A, Mover.End.B));
	std::uint32_t Tested = 0;
	for (std::uint32_t Slot = 0; Slot < Bounds.size(); ++Slot)
	{
		const Bound& Around = Bounds[Slot];
		if (Around.Radius < 0 || DistanceBetween(Around.Centre, ClosestOnSegment(Middle, Around.Centre)) > Around.Radius + Reach)
		{
			continue;
		}
		const Target& T = Targets[Slot];
		Moment Before;
		Moment After;
		if (!Locate(T, T0, Before))
		{
			continue;
		}
		// Hold still through a jump or the end: it was at the old place until that moment.
		if (!Locate(T, T1, After))
		{
			After = Before;
		}
		for (std::uint32_t I = Before.Before + 1; I <= After.Before; ++I)
		{
			if (FrameAt(T, I).bJumped)
			{
				After = Before;
			}
		}
		++Tested;
		const bool bLenient = Lenient.Target == TargetHandle{Slot, T.Generation};
		const Vec3 Offset = bLenient ? Lenient.Offset : Vec3{};
		Transform RootA = RootOf(T, Before);
		Transform RootB = RootOf(T, After);
		RootA.Position = RootA.Position + Offset;
		RootB.Position = RootB.Position + Offset;
		Segment LinesA[MostShapes];
		Segment LinesB[MostShapes];
		LinesOf(T, Before, LinesA);
		LinesOf(T, After, LinesB);
		const auto World = [](const Transform& Root, const Segment& Line) { return Segment{Root.ToWorld(Line.A), Root.ToWorld(Line.B)}; };

		const double Extra = bLenient ? Lenient.Distance : 0;
		std::uint8_t Best = NoShape;
		double First = 2;
		for (std::size_t I = 0; I < T.Shapes.size(); ++I)
		{
			const MovingCapsule Body{World(RootA, LinesA[I]), World(RootB, LinesB[I]), T.Shapes[I].Radius + Extra};
			double At = 0;
			if (SweepCapsules(Mover, Body, At) && (At < First || (At == First && T.Shapes[I].DamageScale > T.Shapes[Best].DamageScale)))
			{
				First = At;
				Best = std::uint8_t(I);
			}
		}
		if (Best != NoShape)
		{
			Hit Found;
			Found.Target = {Slot, T.Generation};
			Found.Shape = Best;
			Found.Zone = T.Shapes[Best].Zone;
			Found.DamageScale = T.Shapes[Best].DamageScale;
			Found.bEnded = T.EndTime < std::numeric_limits<double>::infinity();
			Found.Distance = First;
			Found.Time = T0 + (T1 - T0) * First;
			const Segment Body = MovingCapsule{World(RootA, LinesA[Best]), World(RootB, LinesB[Best]), 0}.At(First);
			// Three alternating projections land within a fraction of a centimetre of the closest pair.
			Vec3 OnMover = ClosestOnSegment(Mover.At(First), (Body.A + Body.B) * 0.5);
			for (int I = 0; I < 3; ++I)
			{
				OnMover = ClosestOnSegment(Mover.At(First), ClosestOnSegment(Body, OnMover));
			}
			const Vec3 OnBody = ClosestOnSegment(Body, OnMover);
			Found.Normal = Normalized(OnMover - OnBody, {0, 0, 1});
			Found.Point = OnBody + Found.Normal * std::min(T.Shapes[Best].Radius, DistanceBetween(OnMover, OnBody)) - Offset;
			Out.push_back(Found);
		}
	}
	return Tested;
}

double PoseHistory::MomentSeenAt(TargetHandle Handle, const Vec3& Seen, double Low, double High, double Preferred) const
{
	constexpr double Unbelievable = 150;    // farther from its path than this, the report is ignored
	constexpr double CentimetresPerSecond = 5; // makes a target that stands still keep the preferred time
	const Target* T = Find(Handle);
	if (!T || !IsUsable(Seen) || !(Low <= High))
	{
		return Preferred;
	}
	double Best = Preferred;
	double BestCost = std::numeric_limits<double>::infinity();
	const auto Consider = [&](double Time)
	{
		Moment When;
		if (Locate(*T, Time, When))
		{
			const double Away = DistanceBetween(RootOf(*T, When).Position, Seen);
			const double Cost = Away + std::fabs(Time - Preferred) * CentimetresPerSecond;
			if (Away < Unbelievable && Cost < BestCost)
			{
				BestCost = Cost;
				Best = Time;
			}
		}
	};
	Consider(Preferred);
	Consider(Low);
	Consider(High);
	// The path is straight between samples, so the nearest moment on each piece is a projection.
	for (std::uint32_t I = 0; I + 1 < T->Count; ++I)
	{
		const double Start = FrameAt(*T, I).Time;
		const double Stop = FrameAt(*T, I + 1).Time;
		if (Stop < Low || Start > High || FrameAt(*T, I + 1).bJumped)
		{
			continue;
		}
		const Vec3 From = RootOf(*T, {I, I, 0}).Position;
		const Vec3 Step = RootOf(*T, {I + 1, I + 1, 0}).Position - From;
		const double Along = Dot(Step, Step) > 1e-6 ? Dot(Seen - From, Step) / Dot(Step, Step) : 0;
		Consider(std::clamp(Start + (Stop - Start) * std::clamp(Along, 0.0, 1.0), Low, High));
	}
	return Best;
}

Vec3 PoseHistory::Overshoot(TargetHandle Handle, const Vec3& Seen, double Time, double Window, double Most) const
{
	const Target* T = Find(Handle);
	Moment When;
	if (!T || !IsUsable(Seen) || !Locate(*T, Time, When))
	{
		return {};
	}
	const Vec3 There = RootOf(*T, When).Position;
	Vec3 Best = There;
	double Away = DistanceBetween(There, Seen);
	// For every sample that can have been the last news: from there straight on until Time.
	for (std::uint32_t I = When.Before; I > 0; --I)
	{
		const Frame& News = FrameAt(*T, I);
		if (News.bJumped || News.Time < Time - Window)
		{
			break;
		}
		const Vec3 At = RootOf(*T, {I, I, 0}).Position;
		const Vec3 Step = At - RootOf(*T, {I - 1, I - 1, 0}).Position;
		const Vec3 Drawn = At + Step * ((Time - News.Time) / (News.Time - FrameAt(*T, I - 1).Time));
		const Vec3 Blended = ClosestOnSegment({There, Drawn}, Seen);
		if (DistanceBetween(Blended, Seen) < Away)
		{
			Away = DistanceBetween(Blended, Seen);
			Best = Blended;
		}
	}
	const Vec3 Offset = Best - There;
	return Offset * std::min(1.0, Most / std::max(LengthOf(Offset), 1e-9));
}

bool PoseHistory::RootAt(TargetHandle Handle, double Time, Transform& Out) const
{
	const Target* T = Find(Handle);
	Moment When;
	if (!T || !Locate(*T, Time, When))
	{
		return false;
	}
	Out = RootOf(*T, When);
	return true;
}

bool PoseHistory::ShapesAt(TargetHandle Handle, double Time, std::vector<Capsule>& Out) const
{
	Out.clear();
	const Target* T = Find(Handle);
	Moment When;
	if (!T || !Locate(*T, Time, When))
	{
		return false;
	}
	const Transform Root = RootOf(*T, When);
	Segment Lines[MostShapes];
	LinesOf(*T, When, Lines);
	for (std::size_t I = 0; I < T->Shapes.size(); ++I)
	{
		Out.push_back({{Root.ToWorld(Lines[I].A), Root.ToWorld(Lines[I].B)}, T->Shapes[I].Radius});
	}
	return true;
}

std::uint8_t PoseHistory::TeamOf(TargetHandle Handle) const
{
	const Target* T = Find(Handle);
	return T ? T->Team : std::uint8_t(0);
}

double PoseHistory::CoverGraceOf(TargetHandle Handle) const
{
	const Target* T = Find(Handle);
	return T ? T->CoverGrace : std::numeric_limits<double>::infinity();
}

bool PoseHistory::IsAlive(TargetHandle Handle) const
{
	const Target* T = Find(Handle);
	return T && T->EndTime == std::numeric_limits<double>::infinity();
}

std::size_t PoseHistory::MemoryBytes() const
{
	std::size_t Bytes = Targets.capacity() * sizeof(Target) + Bounds.capacity() * sizeof(Bound);
	for (const Target& T : Targets)
	{
		Bytes += T.Frames.capacity() * sizeof(Frame) + T.Lines.capacity() * sizeof(PackedSegment)
			+ T.Shapes.capacity() * sizeof(ShapeInfo);
	}
	return Bytes;
}
}
