#include "Core/MapSamples.h"

#include <array>
#include <cstdio>

namespace reuse::mapdoctor
{
namespace
{
constexpr double FarthestCoordinate = 1e7;
constexpr std::int64_t MaxColumns = 40'000'000;

bool IsUsableBody(const Body& Who)
{
	return std::isfinite(Who.Radius + Who.Height + Who.StepHeight + Who.MaxSlopeDegrees) && Who.Radius >= 1
		&& Who.Radius <= 2000 && Who.Height >= 2 && Who.Height <= 10000 && Who.StepHeight >= 0
		&& Who.StepHeight <= 1000 && Who.MaxSlopeDegrees >= 0 && Who.MaxSlopeDegrees <= 90;
}

/** Keeps the part of a convex polygon where Sign * (coordinate - Limit) <= 0. */
template <class Axis>
void Clip(const std::vector<Vec>& From, std::vector<Vec>& To, Axis Coordinate, double Limit, double Sign)
{
	To.clear();
	for (std::size_t I = 0; I < From.size(); ++I)
	{
		const Vec& A = From[I];
		const Vec& B = From[(I + 1) % From.size()];
		const double DA = Sign * (Coordinate(A) - Limit), DB = Sign * (Coordinate(B) - Limit);
		if (DA <= 0)
		{
			To.push_back(A);
		}
		if ((DA < 0 && DB > 0) || (DA > 0 && DB < 0))
		{
			To.push_back(A + (B - A) * (DA / (DA - DB)));
		}
	}
}

double AreaAndCenter(const std::vector<Vec>& Shape, double& X, double& Y)
{
	double Twice = 0, SumX = 0, SumY = 0;
	for (std::size_t I = 1; I + 1 < Shape.size(); ++I)
	{
		const Vec A = Shape[I] - Shape[0], B = Shape[I + 1] - Shape[0];
		const double Cross = A.X * B.Y - A.Y * B.X;
		Twice += Cross;
		SumX += Cross * (A.X + B.X);
		SumY += Cross * (A.Y + B.Y);
	}
	if (std::fabs(Twice) < 1e-6)
	{
		return 0;
	}
	X = Shape[0].X + SumX / (3 * Twice);
	Y = Shape[0].Y + SumY / (3 * Twice);
	return std::fabs(Twice) / 2;
}

Fit Judge(const Footing& Where, double Z, double Slope, const Body& Who)
{
	if (!Where.bStands)
	{
		return Fit::Blocked;
	}
	// On steep stairs the capsule rests on the edge of the second step ahead.
	if (Where.Feet - Z > 2 * Who.StepHeight + 1)
	{
		return Fit::TooHigh;
	}
	return Slope > Who.MaxSlopeDegrees + 0.5 ? Fit::TooSteep : Fit::Stands;
}
}

bool IsUsable(const Vec& Point)
{
	return std::fabs(Point.X) <= FarthestCoordinate && std::fabs(Point.Y) <= FarthestCoordinate
		&& std::fabs(Point.Z) <= FarthestCoordinate;
}

Footing FindFooting(const WorldProbe& World, const Vec& OnFloor, double Radius, double Height, double StepHeight,
	Geometry Shapes)
{
	const auto Raised = [&](double Lift) { return OnFloor + Vec{0, 0, Lift}; };
	Contact Touch = World.Sweep(Raised(Skin + 1), Raised(Skin), Radius, Height, Shapes);
	if (!Touch.bHit)
	{
		return {true, OnFloor.Z, OnFloor.Z, -1};
	}
	// On stairs and slopes the capsule rests on an edge beside it, so lower it from above. Try less
	// height when a ceiling is in the way.
	for (const double Lift : {2.5, 1.5, 1.0, 0.5, 0.25})
	{
		if (Lift * StepHeight <= 1)
		{
			break;
		}
		Touch = World.Sweep(Raised(Skin + Lift * StepHeight), Raised(Skin), Radius, Height, Shapes);
		if (!Touch.bStartsInside)
		{
			return Touch.bHit ? Footing{true, Touch.Feet, Touch.Point.Z, Touch.Object, Length2D(Touch.Point - OnFloor) > 3}
							  : Footing{true, OnFloor.Z, OnFloor.Z, -1};
		}
	}
	return {false, 0, 0, Touch.Object};
}

bool NearestFloor(const WorldProbe& World, double X, double Y, double Z, double Tolerance, Floor& Found)
{
	std::vector<Floor> All;
	World.FindFloors(X, Y, Z - Tolerance, Z + Tolerance, All);
	bool bFound = false;
	for (const Floor& One : All)
	{
		if (std::fabs(One.Z - Z) <= Tolerance && (!bFound || std::fabs(One.Z - Z) < std::fabs(Found.Z - Z)))
		{
			Found = One;
			bFound = true;
		}
	}
	return bFound;
}

Vec MapSamples::CellCenter(std::int32_t Column) const
{
	return {(MinX + Column % Width + 0.5) * Cell, (MinY + Column / Width + 0.5) * Cell, 0};
}

Vec MapSamples::SpotOf(const Sample& Spot) const
{
	const Vec Center = CellCenter(Spot.Column);
	return {Center.X + Spot.ShiftX, Center.Y + Spot.ShiftY, Spot.Z};
}

Vec MapSamples::Position(std::int32_t Index) const
{
	return SpotOf((*this)[Index]);
}

bool MapSamples::Build(const WorldProbe& InWorld, const MapInput& InInput, const Settings& InOptions,
	std::vector<std::string>& Notes)
{
	World = &InWorld;
	Input = &InInput;
	Character = InInput.Character;
	NavAgent = InInput.NavAgent;
	if (!IsUsableBody(Character) || !IsUsableBody(NavAgent))
	{
		Notes.push_back("The size of the character or of the navmesh agent is not usable.");
		return false;
	}
	Character.Height = std::max(Character.Height, 2 * Character.Radius);
	Roomy = Character;
	Roomy.Radius += Margin / 2;
	Roomy.Height = std::max(Roomy.Height, 2 * Roomy.Radius);
	Cell = std::isfinite(InOptions.CellSize) ? InOptions.CellSize : 25;
	Cell = std::clamp(Cell, 5.0, std::max(5.0, Character.Radius * 0.75));
	Reach = std::isfinite(InOptions.Reach) ? std::clamp(InOptions.Reach, 150.0, 5000.0) : 400;
	MaxRise = std::max(2.2 * Character.StepHeight, NavAgent.StepHeight + 10);
	if (!RasterizeNav(Notes) || !SampleColumns(std::max(InOptions.MaxSamples, 1), Notes))
	{
		return false;
	}
	Widen();
	Connect();
	ConnectJumps();
	return true;
}

/** Cuts every polygon into the cells it covers. */
bool MapSamples::RasterizeNav(std::vector<std::string>& Notes)
{
	Vec Low{1e30, 1e30, 1e30}, High{-1e30, -1e30, -1e30};
	std::vector<std::uint8_t> bUse(Input->Nav.size(), 0);
	std::int32_t Bad = 0;
	for (std::size_t I = 0; I < Input->Nav.size(); ++I)
	{
		const std::vector<Vec>& Corners = Input->Nav[I].Corners;
		if (Corners.size() < 2 || Corners.size() > 64 || !std::all_of(Corners.begin(), Corners.end(), IsUsable))
		{
			++Bad;
			continue;
		}
		bUse[I] = Corners.size() > 2;
		for (const Vec& Corner : Corners)
		{
			if (bUse[I])
			{
				Low = {std::min(Low.X, Corner.X), std::min(Low.Y, Corner.Y), std::min(Low.Z, Corner.Z)};
				High = {std::max(High.X, Corner.X), std::max(High.Y, Corner.Y), std::max(High.Z, Corner.Z)};
			}
		}
	}
	if (Bad)
	{
		Notes.push_back(std::to_string(Bad) + " navmesh polygons had unusable corners and were left out.");
	}
	if (Low.X > High.X)
	{
		Notes.push_back("There is no navmesh for this character. Put a NavMeshBoundsVolume around the floor, build paths and save the map.");
		return false;
	}
	MinX = static_cast<std::int32_t>(std::floor((Low.X - Reach) / Cell)) - 1;
	MinY = static_cast<std::int32_t>(std::floor((Low.Y - Reach) / Cell)) - 1;
	Width = static_cast<std::int32_t>(std::floor((High.X + Reach) / Cell)) + 2 - MinX;
	Depth = static_cast<std::int32_t>(std::floor((High.Y + Reach) / Cell)) + 2 - MinY;
	Bottom = Low.Z - 300;
	Top = High.Z + 300;
	if (static_cast<std::int64_t>(Width) * Depth > MaxColumns)
	{
		char Text[200];
		std::snprintf(Text, sizeof(Text), "The navmesh spans %.0f x %.0f m, too much for samples %.0f cm apart. Look for a stray piece of "
			"navmesh far away, or examine the map in parts.", (High.X - Low.X) / 100, (High.Y - Low.Y) / 100, Cell);
		Notes.push_back(Text);
		return false;
	}

	std::vector<Vec> Strip, Piece, Scratch;
	for (std::size_t I = 0; I < Input->Nav.size(); ++I)
	{
		if (!bUse[I])
		{
			continue;
		}
		const std::vector<Vec>& Shape = Input->Nav[I].Corners;
		Vec Normal, PolyLow = Shape[0], PolyHigh = Shape[0];
		for (std::size_t C = 0; C < Shape.size(); ++C)
		{
			const Vec A = Shape[C] - Shape[0], B = Shape[(C + 1) % Shape.size()] - Shape[0];
			Normal = Normal + Vec{(A.Y - B.Y) * (A.Z + B.Z), (A.Z - B.Z) * (A.X + B.X), (A.X - B.X) * (A.Y + B.Y)};
			PolyLow = {std::min(PolyLow.X, Shape[C].X), std::min(PolyLow.Y, Shape[C].Y), std::min(PolyLow.Z, Shape[C].Z)};
			PolyHigh = {std::max(PolyHigh.X, Shape[C].X), std::max(PolyHigh.Y, Shape[C].Y), std::max(PolyHigh.Z, Shape[C].Z)};
		}
		if (std::fabs(Normal.Z) < 1e-3)
		{
			continue;
		}
		const auto ToCell = [this](double Value) { return static_cast<std::int32_t>(std::floor(Value / Cell)); };
		for (std::int32_t X = ToCell(PolyLow.X); X <= ToCell(PolyHigh.X); ++X)
		{
			const auto AxisX = [](const Vec& P) { return P.X; };
			const auto AxisY = [](const Vec& P) { return P.Y; };
			Clip(Shape, Scratch, AxisX, X * Cell, -1);
			Clip(Scratch, Strip, AxisX, (X + 1) * Cell, 1);
			if (Strip.size() < 3)
			{
				continue;
			}
			double StripLow = 1e30, StripHigh = -1e30;
			for (const Vec& P : Strip)
			{
				StripLow = std::min(StripLow, P.Y);
				StripHigh = std::max(StripHigh, P.Y);
			}
			for (std::int32_t Y = ToCell(StripLow); Y <= ToCell(StripHigh); ++Y)
			{
				Clip(Strip, Scratch, AxisY, Y * Cell, -1);
				Clip(Scratch, Piece, AxisY, (Y + 1) * Cell, 1);
				double CenterX = 0, CenterY = 0;
				const double Area = AreaAndCenter(Piece, CenterX, CenterY);
				if (Area < 1)
				{
					continue;
				}
				const double OnPlane = Shape[0].Z - ((CenterX - Shape[0].X) * Normal.X + (CenterY - Shape[0].Y) * Normal.Y) / Normal.Z;
				const Vec Flat{CenterX, CenterY, std::clamp(OnPlane, PolyLow.Z, PolyHigh.Z)};
				const double Exact = World->NavHeight(static_cast<std::int32_t>(I), Flat), Z = IsUsable({0, 0, Exact}) ? Exact : Flat.Z;
				const std::int32_t Column = (Y - MinY) * Width + X - MinX;
				const Vec Middle = CellCenter(Column);
				NavCells.push_back({Column, static_cast<std::int32_t>(I), static_cast<float>(CenterX - Middle.X),
					static_cast<float>(CenterY - Middle.Y), static_cast<float>(Z),
					static_cast<float>(Area)});
			}
		}
	}
	// The largest piece of a cell speaks for it, whatever order the polygons came in.
	std::sort(NavCells.begin(), NavCells.end(), [](const NavCell& A, const NavCell& B) {
		if (A.Column != B.Column) { return A.Column < B.Column; }
		if (std::fabs(A.Area - B.Area) > 0.01f) { return A.Area > B.Area; }
		if (A.Z != B.Z) { return A.Z > B.Z; }
		if (A.X != B.X) { return A.X < B.X; }
		return A.Y < B.Y;
	});

	// Look for floor in every column within Reach of the navmesh.
	const auto Columns = static_cast<std::size_t>(Width) * static_cast<std::size_t>(Depth);
	Mask.assign(Columns, 0);
	for (const NavCell& One : NavCells)
	{
		Mask[static_cast<std::size_t>(One.Column)] = 1;
	}
	const auto Spread = static_cast<std::int32_t>(std::ceil(Reach / Cell));
	const auto Dilate = [this, Spread](std::int32_t Lines, std::int32_t Length, std::int32_t LineStep, std::int32_t Step) {
		std::vector<std::uint8_t> Line(static_cast<std::size_t>(Length));
		for (std::int32_t L = 0; L < Lines; ++L)
		{
			const auto At = [&](std::int32_t I) { return static_cast<std::size_t>(L * LineStep + I * Step); };
			for (std::int32_t Pass = 0, Left = 0; Pass < 2; ++Pass, Left = 0)
			{
				for (std::int32_t I = 0; I < Length; ++I)
				{
					const std::int32_t Spot = Pass ? Length - 1 - I : I;
					Left = Mask[At(Spot)] ? Spread + 1 : Left;
					auto& Keep = Line[static_cast<std::size_t>(Spot)];
					Keep = static_cast<std::uint8_t>((Pass ? Keep : 0) | (Left > 0));
					--Left;
				}
			}
			for (std::int32_t I = 0; I < Length; ++I)
			{
				Mask[At(I)] = Line[static_cast<std::size_t>(I)];
			}
		}
	};
	Dilate(Depth, Width, Width, 1);
	Dilate(Width, Depth, 1, Width);
	return true;
}

/** Puts navmesh on the floors of one column. */
void MapSamples::AddNavmesh(std::int32_t FirstSample, const NavCell* Begin, const NavCell* End)
{
	const double Tolerance = std::max(NavAgent.StepHeight, 40.0) + 10;
	const Vec Center = CellCenter(Begin->Column);
	for (const NavCell* One = Begin; One != End; ++One)
	{
		Sample* Same = nullptr;
		for (std::size_t I = static_cast<std::size_t>(FirstSample); I < Samples.size(); ++I)
		{
			const float Gap = std::fabs(Samples[I].Z - One->Z);
			if (Gap <= Tolerance && (!Same || Gap < std::fabs(Same->Z - One->Z)))
			{
				Same = &Samples[I];
			}
		}
		if (Same && Same->OnNav())
		{
			Same->NavArea += One->Area;
			continue;
		}
		// The navmesh may cover only a corner of the cell, over a different step than its middle.
		Sample Spot = Same ? *Same : Sample{};
		Floor Under;
		const bool bCenter = Same && std::hypot(One->X, One->Y) < 1;
		if (!bCenter && NearestFloor(*World, Center.X + One->X, Center.Y + One->Y, One->Z, Tolerance, Under))
		{
			Spot.Object = Under.Object;
			Spot.Z = static_cast<float>(Under.Z);
			Spot.Slope = static_cast<float>(Under.SlopeDegrees);
			Spot.ShiftX = One->X;
			Spot.ShiftY = One->Y;
			Spot.Body = Fit::Blocked;
		}
		else if (!Same)
		{
			Spot.Z = One->Z;
			Spot.ShiftX = One->X;
			Spot.ShiftY = One->Y;
		}
		Spot.Column = One->Column;
		Spot.Poly = One->Poly;
		Spot.NavArea = One->Area;
		if (Same && std::fabs(Spot.Z - Same->Z) <= std::max(Character.StepHeight, SharpRise))
		{
			*Same = Spot;
		}
		else
		{
			Samples.push_back(Spot);
		}
	}
}

/** Moves a sample to X,Y if the capsule stands there. */
bool MapSamples::TryFit(Sample& Spot, double X, double Y, Geometry Shapes, const Body& Who) const
{
	Floor Under;
	if (!NearestFloor(*World, X, Y, Spot.Z, std::max(Character.StepHeight, SharpRise), Under))
	{
		return false;
	}
	const Footing Where = FindFooting(*World, {X, Y, Under.Z}, Who.Radius, Who.Height, Who.StepHeight, Shapes);
	const Fit Verdict = Judge(Where, Under.Z, Under.SlopeDegrees, Who);
	if (Verdict != Fit::Stands && (Verdict != Fit::TooHigh || Shapes == Geometry::Collision))
	{
		return false;
	}
	if (Shapes == Geometry::Visible && Where.Feet - Under.Z > Who.StepHeight + 1)
	{
		// Stairs look like a way up even if their steps turn out too high. The ground inside them does not.
		if (!Where.bOnEdge)
		{
			return false;
		}
		std::vector<Floor> Above;
		World->FindFloors(X, Y, Under.Z + 1, Where.Feet + 1, Above);
		if (!Above.empty())
		{
			return false;
		}
	}
	const Vec Center = CellCenter(Spot.Column);
	Spot.ShiftX = static_cast<float>(X - Center.X);
	Spot.ShiftY = static_cast<float>(Y - Center.Y);
	if (Shapes == Geometry::Visible)
	{
		Spot.bSight = true;
		return true;
	}
	Spot.Z = static_cast<float>(Under.Z);
	Spot.Slope = static_cast<float>(Under.SlopeDegrees);
	Spot.Feet = static_cast<float>(Where.Feet);
	Spot.Contact = static_cast<float>(Where.Contact);
	Spot.Object = Where.Object >= 0 ? Where.Object : Under.Object;
	Spot.Body = Fit::Stands;
	return true;
}

/** Moves a sample if the capsule stands there, but not from low ground to the edge of something high. */
bool MapSamples::TryBetter(Sample& Spot, const Vec& Where, const Body& Who) const
{
	Sample Moved = Spot;
	if (!TryFit(Moved, Where.X, Where.Y, Geometry::Collision, Who) || (Spot.Fits() && Moved.IsPerched(Character.StepHeight)))
	{
		return false;
	}
	Spot = Moved;
	return true;
}

bool MapSamples::IsNarrowLedge(std::int32_t Index) const
{
	constexpr double Stride = 6, Pi = 3.14159265358979323846;
	const double Drop = std::max(Character.StepHeight, SharpRise) + 1;
	const Vec Here = Position(Index);
	std::vector<Floor> Floors;
	const double Wide = 1.5 * Character.Radius;
	const auto ToDrop = [&](double Angle) {
		double Z = Here.Z;
		for (double Away = Stride; Away <= Wide; Away += Stride)
		{
			// The next step of a stair is no drop, however high it is.
			Floors.clear();
			World->FindFloors(Here.X + std::cos(Angle) * Away, Here.Y + std::sin(Angle) * Away, Z - Drop, Z + MaxRise, Floors);
			if (Floors.empty())
			{
				return Away - Stride / 2;
			}
			Z = std::min_element(Floors.begin(), Floors.end(), [Z](const Floor& A, const Floor& B) { return std::fabs(A.Z - Z) < std::fabs(B.Z - Z); })->Z;
		}
		return Wide;
	};
	for (int Turn = 0; Turn < 8; ++Turn)
	{
		if (ToDrop(Turn * Pi / 8) + ToDrop(Turn * Pi / 8 + Pi) < Wide)
		{
			return true;
		}
	}
	return false;
}

bool MapSamples::OtherFits(std::int32_t Index, const Body& Who, Vec& Where) const
{
	Sample Spot = (*this)[Index];
	const Vec Start = SpotOf(Spot), Center = CellCenter(Spot.Column);
	bool bFits = Spot.Fits() || TryFit(Spot, Start.X, Start.Y, Geometry::Collision, Who);
	for (int Way = 0; Way < 9 && !bFits; ++Way)
	{
		bFits = TryFit(Spot, Center.X + (Way % 3 - 1) * 0.4 * Cell, Center.Y + (Way / 3 - 1) * 0.4 * Cell, Geometry::Collision, Who);
	}
	Where = SpotOf(Spot);
	return bFits;
}

bool MapSamples::SampleColumns(std::int32_t MaxSamples, std::vector<std::string>& Notes)
{
	const auto Columns = static_cast<std::size_t>(Width) * static_cast<std::size_t>(Depth);
	ColumnStart.assign(Columns + 1, 0);
	std::vector<Floor> Floors;
	std::vector<Vec> Offsets;
	for (int Y = -2; Y <= 2; ++Y)
	{
		for (int X = -2; X <= 2; ++X)
		{
			Offsets.push_back({X * Cell / 5, Y * Cell / 5, 0});
		}
	}
	std::stable_sort(Offsets.begin(), Offsets.end(), [](const Vec& A, const Vec& B) { return Length2D(A) + 1e-6 < Length2D(B); });

	std::size_t NextNav = 0;
	for (std::size_t Column = 0; Column < Columns; ++Column)
	{
		ColumnStart[Column] = Num();
		if (!Mask[Column])
		{
			continue;
		}
		const auto Id = static_cast<std::int32_t>(Column);
		const Vec Center = CellCenter(Id);
		Floors.clear();
		World->FindFloors(Center.X, Center.Y, Bottom, Top, Floors);
		std::sort(Floors.begin(), Floors.end(), [](const Floor& A, const Floor& B) { return A.Z > B.Z; });
		for (std::size_t I = 0; I < Floors.size(); ++I)
		{
			const Floor& One = Floors[I];
			if (!std::isfinite(One.Z) || One.SlopeDegrees > 80 || (I && Floors[I - 1].Z - One.Z < 1))
			{
				continue;
			}
			Sample Spot;
			Spot.Column = Id;
			Spot.Object = One.Object;
			Spot.Z = static_cast<float>(One.Z);
			Spot.Slope = static_cast<float>(One.SlopeDegrees);
			Spot.Body = Fit::Blocked;
			Samples.push_back(Spot);
		}
		std::size_t EndNav = NextNav;
		while (EndNav < NavCells.size() && NavCells[EndNav].Column == Id)
		{
			++EndNav;
		}
		if (EndNav > NextNav)
		{
			AddNavmesh(ColumnStart[Column], NavCells.data() + NextNav, NavCells.data() + EndNav);
			NextNav = EndNav;
		}
		for (auto I = static_cast<std::size_t>(ColumnStart[Column]); I < Samples.size(); ++I)
		{
			Sample& Spot = Samples[I];
			if (Spot.Body == Fit::NoFloor)
			{
				continue;
			}
			const Vec At = SpotOf(Spot);
			const Footing Where = FindFooting(*World, At, Roomy.Radius, Roomy.Height, Roomy.StepHeight, Geometry::Collision);
			Spot.Body = Judge(Where, Spot.Z, Spot.Slope, Character);
			Spot.Feet = static_cast<float>(Where.Feet);
			Spot.Contact = static_cast<float>(Where.Contact);
			Spot.Object = Where.Object >= 0 ? Where.Object : Spot.Object;
			// The navmesh says this is walkable, so do not contradict it before trying the whole cell. A
			// place on the cell's own floor is better than one on the edge of something higher, even if
			// that leaves no margin.
			const auto IsBad = [&] { return !Spot.Fits() || Spot.IsPerched(Character.StepHeight); };
			for (std::size_t O = 0; Spot.OnNav() && IsBad() && O < Offsets.size(); ++O)
			{
				TryBetter(Spot, Center + Offsets[O], Roomy);
			}
			for (std::size_t O = 0; Spot.OnNav() && Spot.IsPerched(Character.StepHeight) && O <= Offsets.size(); ++O)
			{
				TryBetter(Spot, O ? Center + Offsets[O - 1] : At, Character);
			}
		}
		if (Num() > MaxSamples)
		{
			Notes.push_back("The map needs more than " + std::to_string(MaxSamples) + " samples. Examine it in parts.");
			return false;
		}
	}
	ColumnStart[Columns] = Num();
	return true;
}

/** Starting from open floor, looks for places in partly blocked cells where the capsule fits, and for
 *  places where it would fit if collision matched what is visible. */
void MapSamples::Widen()
{
	std::vector<std::int32_t> Open;
	std::vector<std::uint8_t> bSeen(Samples.size(), 0);
	const auto PushNeighbors = [&](std::int32_t Index) {
		const Sample& From = (*this)[Index];
		for (std::int32_t D = 0; D < 9; ++D)
		{
			ForColumn(From.Column, D % 3 - 1, D / 3 - 1, [&](std::int32_t I) {
				const Sample& To = (*this)[I];
				if (!bSeen[static_cast<std::size_t>(I)] && (!To.Fits() || To.IsPerched(Character.StepHeight)) && To.Body != Fit::NoFloor
					&& std::fabs(To.Z - From.Z) <= MaxRise)
				{
					bSeen[static_cast<std::size_t>(I)] = 1;
					Open.push_back(I);
				}
			});
		}
	};
	for (std::int32_t I = 0; I < Num(); ++I)
	{
		if ((*this)[I].Fits())
		{
			PushNeighbors(I);
		}
	}
	for (std::size_t Next = 0; Next < Open.size(); ++Next)
	{
		Sample& Spot = Samples[static_cast<std::size_t>(Open[Next])];
		if (Spot.Body == Fit::TooSteep)
		{
			continue;
		}
		const Vec Start = SpotOf(Spot), Center = CellCenter(Spot.Column);
		const auto TryAround = [&](Geometry Shapes) {
			for (const int Way : {1, 3, 5, 7, 0, 2, 6, 8})
			{
				const Vec There = Center + Vec{(Way % 3 - 1) * 0.4 * Cell, (Way / 3 - 1) * 0.4 * Cell, 0};
				if (Shapes == Geometry::Collision ? TryBetter(Spot, There, Roomy) : TryFit(Spot, There.X, There.Y, Shapes, Roomy))
				{
					return true;
				}
			}
			return false;
		};
		if ((!Spot.OnNav() && TryAround(Geometry::Collision)) || TryFit(Spot, Start.X, Start.Y, Geometry::Visible, Roomy)
			|| TryAround(Geometry::Visible))
		{
			PushNeighbors(Open[Next]);
		}
	}
}

/** Neighbouring cells are joined on the navmesh if their polygons are, possibly through slivers. */
bool MapSamples::PolysTouch(std::int32_t A, std::int32_t B, const Vec& Spot) const
{
	const std::vector<NavPoly>& Nav = Input->Nav;
	const auto Leads = [&Nav](std::int32_t From, std::int32_t To) {
		const std::vector<std::int32_t>& All = Nav[static_cast<std::size_t>(From)].Neighbors;
		return std::find(All.begin(), All.end(), To) != All.end();
	};
	if (A == B || Leads(A, B) || Leads(B, A))
	{
		return true;
	}
	std::array<std::int32_t, 64> Open{A};
	std::size_t Count = 1;
	for (std::size_t Next = 0; Next < Count; ++Next)
	{
		for (const std::int32_t Via : Nav[static_cast<std::size_t>(Open[Next])].Neighbors)
		{
			if (Via < 0 || static_cast<std::size_t>(Via) >= Nav.size() || Count == Open.size()
				|| std::find(Open.begin(), Open.begin() + Count, Via) != Open.begin() + Count)
			{
				continue;
			}
			const std::vector<Vec>& Shape = Nav[static_cast<std::size_t>(Via)].Corners;
			Vec Low{1e30, 1e30, 0}, High{-1e30, -1e30, 0};
			for (const Vec& P : Shape)
			{
				Low = {std::min(Low.X, P.X), std::min(Low.Y, P.Y), 0};
				High = {std::max(High.X, P.X), std::max(High.Y, P.Y), 0};
			}
			if (Shape.size() < 3 || Spot.X < Low.X - Cell || Spot.X > High.X + Cell || Spot.Y < Low.Y - Cell || Spot.Y > High.Y + Cell)
			{
				continue;
			}
			if (Leads(Via, B) || Leads(B, Via))
			{
				return true;
			}
			Open[Count++] = Via;
		}
	}
	return false;
}

/** Whether the character can walk between two neighbouring spots: up means towards B. */
std::uint8_t MapSamples::BodyFlags(const Sample& A, const Sample& B) const
{
	const double Limit = Character.StepHeight + 1;
	const auto Flags = [](bool bThere, bool bBack) {
		return static_cast<std::uint8_t>((bThere ? LinkBody : 0) | (bBack ? LinkBodyBack : 0));
	};
	if (B.Contact - A.Feet <= Limit && A.Contact - B.Feet <= Limit)
	{
		return LinkBodyBoth;
	}
	// A cell can span two steps of steep stairs, so look closer before calling it too high.
	const Vec From = SpotOf(A), To = SpotOf(B);
	const double Low = std::min(From.Z, To.Z) - 10, High = std::max(From.Z, To.Z) + 10;
	bool bUp = true, bDown = true;
	double Feet = A.Feet, Edge = A.Contact;
	std::vector<Floor> Floors;
	constexpr int Parts = 10;
	for (int I = 1; I <= Parts && (bUp || bDown); ++I)
	{
		Footing Next{true, B.Feet, B.Contact, B.Object};
		if (I < Parts)
		{
			const Vec Between = From + (To - From) * (static_cast<double>(I) / Parts);
			Floors.clear();
			World->FindFloors(Between.X, Between.Y, Low, High, Floors);
			double Z = -1e30;
			for (const Floor& One : Floors)
			{
				Z = One.Z <= High ? std::max(Z, One.Z) : Z;
			}
			if (Z < Low)
			{
				return 0;
			}
			Next = FindFooting(*World, {Between.X, Between.Y, Z}, Character.Radius, Character.Height, Character.StepHeight, Geometry::Collision);
			if (!Next.bStands)
			{
				return 0;
			}
		}
		bUp = bUp && Next.Contact - Feet <= Limit;
		bDown = bDown && Edge - Next.Feet <= Limit;
		Feet = Next.Feet;
		Edge = Next.Contact;
	}
	return Flags(bUp, bDown);
}

/** A rise that is followed by a similar one in the same direction is a flight of stairs. */
bool MapSamples::IsStairEdge(const Sample& From, const Sample& To) const
{
	const std::int32_t DX = To.Column % Width - From.Column % Width, DY = To.Column / Width - From.Column / Width;
	if (From.Slope > 10 || To.Slope > 10 || std::fabs(To.Z - From.Z) > 1.5 * Character.StepHeight)
	{
		return false;
	}
	const double Up = To.Z > From.Z ? 1 : -1, First = std::fabs(To.Z - From.Z);
	const auto Strides = static_cast<std::int32_t>(std::ceil(60 / Cell));
	const auto Continues = [&](const Sample& Start, std::int32_t Way) {
		const Sample* At = &Start;
		for (std::int32_t I = 0; I < Strides; ++I)
		{
			const Sample* Next = nullptr;
			ForColumn(At->Column, DX * Way, DY * Way, [&](std::int32_t Index) {
				const Sample& One = (*this)[Index];
				const double Rise = (One.Z - At->Z) * Up * Way;
				if (Rise > -SharpRise && Rise <= MaxRise && One.Slope <= 10 && (!Next || One.Z * Up * Way < Next->Z * Up * Way))
				{
					Next = &One;
				}
			});
			if (!Next)
			{
				return false;
			}
			const double Second = std::fabs(Next->Z - At->Z);
			if (Second > SharpRise)
			{
				return Second >= 0.4 * First && First >= 0.4 * Second;
			}
			At = Next;
		}
		return false;
	};
	return Continues(To, 1) || Continues(From, -1);
}

void MapSamples::Connect()
{
	struct Pair
	{
		std::int32_t A, B;
		std::uint8_t Flags;
	};
	const auto Reversed = [](std::uint8_t Flags) {
		return static_cast<std::uint8_t>((Flags & ~LinkBodyBoth) | ((Flags & LinkBody) ? LinkBodyBack : 0)
			| ((Flags & LinkBodyBack) ? LinkBody : 0));
	};
	const auto Store = [&](const std::vector<Pair>& Pairs) {
		LinkStart.assign(Samples.size() + 2, 0);
		for (const Pair& One : Pairs)
		{
			++LinkStart[static_cast<std::size_t>(One.A) + 2];
			++LinkStart[static_cast<std::size_t>(One.B) + 2];
		}
		for (std::size_t I = 2; I < LinkStart.size(); ++I)
		{
			LinkStart[I] += LinkStart[I - 1];
		}
		Links.resize(Pairs.size() * 2);
		for (const Pair& One : Pairs)
		{
			Links[static_cast<std::size_t>(LinkStart[static_cast<std::size_t>(One.A) + 1]++)] = {One.B, One.Flags};
			Links[static_cast<std::size_t>(LinkStart[static_cast<std::size_t>(One.B) + 1]++)] = {One.A, Reversed(One.Flags)};
		}
		LinkStart.pop_back();
	};

	std::vector<Pair> Pairs;
	Pairs.reserve(Samples.size() * 4);
	const auto IsAlive = [](const Sample& Spot) { return Spot.OnNav() || Spot.Fits() || Spot.bSight; };
	for (std::int32_t I = 0; I < Num(); ++I)
	{
		const Sample& A = (*this)[I];
		if (!IsAlive(A))
		{
			continue;
		}
		for (int Axis = 0; Axis < 2; ++Axis)
		{
			ForColumn(A.Column, 1 - Axis, Axis, [&](std::int32_t J) {
				const Sample& B = (*this)[J];
				const double Rise = std::fabs(B.Z - A.Z);
				if (!IsAlive(B) || Rise > MaxRise)
				{
					return;
				}
				std::uint8_t Flags = A.Fits() && B.Fits() ? BodyFlags(A, B) : std::uint8_t{0};
				if (A.OnNav() && B.OnNav() && PolysTouch(A.Poly, B.Poly, (SpotOf(A) + SpotOf(B)) * 0.5))
				{
					Flags |= LinkNav;
				}
				if ((A.Fits() || A.bSight) && (B.Fits() || B.bSight)
					&& (Rise <= Character.StepHeight + 1 || (Flags & LinkBodyBoth) == LinkBodyBoth || IsStairEdge(A, B)))
				{
					Flags |= LinkSight;
				}
				if (Flags)
				{
					Pairs.push_back({I, J, Flags});
				}
			});
		}
	}
	Store(Pairs);
	DropPerched();
	Pairs.clear();
	for (std::int32_t I = 0; I < Num(); ++I)
	{
		for (const Link* L = LinksBegin(I); L != LinksEnd(I); ++L)
		{
			if (L->To > I)
			{
				Pairs.push_back({I, L->To, L->Flags});
			}
		}
	}

	// A diagonal is passable if one of the two ways round its corner is.
	const std::size_t Straight = Pairs.size();
	for (std::int32_t I = 0; I < Num(); ++I)
	{
		const std::int32_t Column = (*this)[I].Column;
		const std::size_t First = Pairs.size();
		for (const Link* A = LinksBegin(I); A != LinksEnd(I); ++A)
		{
			const std::int32_t Middle = (*this)[A->To].Column;
			for (const Link* B = LinksBegin(A->To); B != LinksEnd(A->To); ++B)
			{
				const std::int32_t Step = (*this)[B->To].Column - Column;
				const auto Flags = static_cast<std::uint8_t>(A->Flags & B->Flags);
				if (!Flags || Middle == Column || (Step != Width + 1 && Step != Width - 1))
				{
					continue;
				}
				const auto Same = std::find_if(Pairs.begin() + static_cast<std::ptrdiff_t>(First), Pairs.end(),
					[&](const Pair& One) { return One.B == B->To; });
				if (Same != Pairs.end())
				{
					Same->Flags |= Flags;
				}
				else
				{
					Pairs.push_back({I, B->To, static_cast<std::uint8_t>(Flags | LinkDiagonal)});
				}
			}
		}
	}
	if (Pairs.size() > Straight)
	{
		Store(Pairs);
	}
}

/** A capsule can rest on the edge of a ledge beside it without being able to get there from the floor
 *  below. Keep such spots only where a chain of steps leads up to them. */
void MapSamples::DropPerched()
{
	std::vector<std::uint8_t> bGood(Samples.size(), 0);
	std::vector<std::int32_t> Open;
	for (std::int32_t I = 0; I < Num(); ++I)
	{
		if ((*this)[I].Fits() && !(*this)[I].IsPerched(Character.StepHeight))
		{
			bGood[static_cast<std::size_t>(I)] = 1;
			Open.push_back(I);
		}
	}
	for (std::size_t Next = 0; Next < Open.size(); ++Next)
	{
		const std::int32_t I = Open[Next];
		for (const Link* L = LinksBegin(I); L != LinksEnd(I); ++L)
		{
			auto& bThere = bGood[static_cast<std::size_t>(L->To)];
			if (!bThere && L->Has(LinkBodyBoth) && (*this)[I].Z <= (*this)[L->To].Z + SharpRise)
			{
				bThere = 1;
				Open.push_back(L->To);
			}
		}
	}
	for (std::int32_t I = 0; I < Num(); ++I)
	{
		Sample& Spot = Samples[static_cast<std::size_t>(I)];
		if (Spot.Fits() && !bGood[static_cast<std::size_t>(I)])
		{
			Spot.Body = Fit::TooHigh;
		}
	}
	for (std::int32_t I = 0; I < Num(); ++I)
	{
		for (std::int32_t L = LinkStart[static_cast<std::size_t>(I)]; L < LinkStart[static_cast<std::size_t>(I) + 1]; ++L)
		{
			Link& One = Links[static_cast<std::size_t>(L)];
			const Sample& A = (*this)[I];
			const Sample& B = (*this)[One.To];
			if (One.Has(LinkBodyBoth) && (!A.Fits() || !B.Fits()))
			{
				const bool bClimbable = std::fabs(A.Z - B.Z) <= Character.StepHeight + 1 || IsStairEdge(A, B);
				One.Flags &= static_cast<std::uint8_t>(bClimbable ? ~LinkBodyBoth : ~(LinkBodyBoth | LinkSight));
			}
		}
	}
}

/** Turns nav links into jumps between the samples at their ends. */
void MapSamples::ConnectJumps()
{
	const std::vector<NavPoly>& Nav = Input->Nav;
	const auto IsLink = [&Nav](std::int32_t Poly) {
		return Poly >= 0 && static_cast<std::size_t>(Poly) < Nav.size() && Nav[static_cast<std::size_t>(Poly)].Corners.size() == 2
			&& IsUsable(Nav[static_cast<std::size_t>(Poly)].Corners[0]) && IsUsable(Nav[static_cast<std::size_t>(Poly)].Corners[1]);
	};
	const auto CloserEnd = [&Nav](std::int32_t LinkPoly, std::int32_t Ground) {
		const std::vector<Vec>& Shape = Nav[static_cast<std::size_t>(Ground)].Corners;
		double Gaps[2] = {}, CenterX = Shape[0].X, CenterY = Shape[0].Y;
		AreaAndCenter(Shape, CenterX, CenterY);
		for (std::size_t E = 0; E < 2; ++E)
		{
			const Vec& End = Nav[static_cast<std::size_t>(LinkPoly)].Corners[E];
			double Low = 1e30, High = -1e30;
			for (std::size_t C = 0; C < Shape.size(); ++C)
			{
				const Vec Along = Shape[(C + 1) % Shape.size()] - Shape[C];
				Vec Outward{Along.Y, -Along.X, 0};
				if (Outward.X * (CenterX - Shape[C].X) + Outward.Y * (CenterY - Shape[C].Y) > 0)
				{
					Outward = Outward * -1;
				}
				const double Beyond = (Outward.X * (End.X - Shape[C].X) + Outward.Y * (End.Y - Shape[C].Y)) / std::max(Length2D(Outward), 1e-6);
				Gaps[E] = std::max(Gaps[E], Beyond);
				Low = std::min(Low, Shape[C].Z);
				High = std::max(High, Shape[C].Z);
			}
			Gaps[E] += std::fabs(End.Z - std::clamp(End.Z, Low, High));
		}
		return Gaps[1] < Gaps[0] ? 1 : 0;
	};
	std::vector<std::array<bool, 4>> Use(Nav.size(), {false, false, false, false}); // enter at end 0, 1, leave at end 0, 1
	for (std::size_t I = 0; I < Nav.size(); ++I)
	{
		const auto Poly = static_cast<std::int32_t>(I);
		for (const std::int32_t Next : Nav[I].Neighbors)
		{
			const bool bFromLink = IsLink(Poly), bToLink = IsLink(Next);
			if (bToLink && !bFromLink && Nav[I].Corners.size() > 2)
			{
				Use[static_cast<std::size_t>(Next)][static_cast<std::size_t>(CloserEnd(Next, Poly))] = true;
			}
			else if (bFromLink && !bToLink && Next >= 0 && static_cast<std::size_t>(Next) < Nav.size())
			{
				Use[I][static_cast<std::size_t>(2 + CloserEnd(Poly, Next))] = true;
			}
		}
	}
	for (std::size_t I = 0; I < Nav.size(); ++I)
	{
		if (!IsLink(static_cast<std::int32_t>(I)))
		{
			continue;
		}
		const std::vector<Vec>& Ends = Nav[I].Corners;
		const auto OnNav = [this](std::int32_t Index) { return (*this)[Index].OnNav(); };
		const std::int32_t A = Nearest(Ends[0], 150, 150, OnNav), B = Nearest(Ends[1], 150, 150, OnNav);
		if (A < 0 || B < 0 || A == B)
		{
			continue;
		}
		const std::int32_t Cost = std::clamp(CmToCost(Distance(Ends[0], Ends[1])), CostStraight, 1000);
		if (Use[I][0] && Use[I][3])
		{
			JumpsFrom.push_back({A, B, Cost});
		}
		if (Use[I][1] && Use[I][2])
		{
			JumpsFrom.push_back({B, A, Cost});
		}
	}
	JumpsTo = JumpsFrom;
	std::sort(JumpsFrom.begin(), JumpsFrom.end(), [](const Jump& A, const Jump& B) { return A.From != B.From ? A.From < B.From : A.To < B.To; });
	std::sort(JumpsTo.begin(), JumpsTo.end(), [](const Jump& A, const Jump& B) { return A.To != B.To ? A.To < B.To : A.From < B.From; });
	for (const Jump& One : JumpsFrom)
	{
		Samples[static_cast<std::size_t>(One.From)].bHasJump = true;
		Samples[static_cast<std::size_t>(One.To)].bHasJump = true;
	}
}
}
