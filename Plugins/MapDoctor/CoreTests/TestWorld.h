// A small collision world and navmesh builder that answer the core's questions the way Unreal would.
#pragma once

#include "Core/MapDoctorCore.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <string>
#include <vector>

namespace testworld
{
using namespace reuse::mapdoctor;

/** A triangle of a landscape or of a mesh whose collision is its triangles. It has no inside. */
struct Facet
{
	Vec A, B, C;
	/** Height above X,Y of the plane it lies in. */
	double Height(double X, double Y) const
	{
		const Vec U{B.X - A.X, B.Y - A.Y, B.Z - A.Z}, V{C.X - A.X, C.Y - A.Y, C.Z - A.Z};
		return A.Z - ((U.Y * V.Z - U.Z * V.Y) * (X - A.X) + (U.Z * V.X - U.X * V.Z) * (Y - A.Y)) / (U.X * V.Y - U.Y * V.X);
	}
	double Slope() const { return std::atan(std::hypot(Height(1, 0) - Height(0, 0), Height(0, 1) - Height(0, 0))) * 57.29577951308232; }
	bool Covers(double X, double Y) const
	{
		const auto Side = [&](const Vec& P, const Vec& Q) { return (Q.X - P.X) * (Y - P.Y) - (Q.Y - P.Y) * (X - P.X); };
		const double D = Side(A, B), E = Side(B, C), F = Side(C, A);
		return (D >= 0 && E >= 0 && F >= 0) || (D <= 0 && E <= 0 && F <= 0);
	}
};

/** A box that can be turned about its centre and whose top may slope along its X or Y, or a set of facets. */
struct Solid
{
	double X0, Y0, Z0, X1, Y1, TopLow, TopHigh;
	std::string Name;
	bool bAlongY = false;
	bool bCollides = true; // stops characters
	bool bLooks = true;    // has visible geometry
	bool bHidden = false;  // belongs to an object that is hidden in game
	bool bNav = true;      // was there when the navmesh was built
	bool bNavFloor = true; // and counted as floor
	bool bMovable = false; // belongs to a door
	double Yaw = 0;
	std::vector<Facet> Facets{};

	/** Into the frame in which its sides are straight, and back. */
	Vec Turned(double X, double Y, double Way = -1) const
	{
		if (Yaw == 0)
		{
			return {X, Y, 0};
		}
		const double CX = (X0 + X1) / 2, CY = (Y0 + Y1) / 2, C = std::cos(Yaw), S = Way * std::sin(Yaw);
		return {CX + (X - CX) * C - (Y - CY) * S, CY + (X - CX) * S + (Y - CY) * C, 0};
	}
	/** Half the size of the upright box around it. */
	double ReachX() const { return (std::fabs(std::cos(Yaw)) * (X1 - X0) + std::fabs(std::sin(Yaw)) * (Y1 - Y0)) / 2; }
	double ReachY() const { return (std::fabs(std::sin(Yaw)) * (X1 - X0) + std::fabs(std::cos(Yaw)) * (Y1 - Y0)) / 2; }
	double LowX() const { return (X0 + X1) / 2 - ReachX(); }
	double LowY() const { return (Y0 + Y1) / 2 - ReachY(); }
	double HighX() const { return (X0 + X1) / 2 + ReachX(); }
	double HighY() const { return (Y0 + Y1) / 2 + ReachY(); }

	/** Calls Visit(Height, SlopeDegrees) for every surface above a point. */
	template <class F>
	void ForSurfaces(double X, double Y, F Visit) const
	{
		for (const Facet& One : Facets)
		{
			if (One.Covers(X, Y))
			{
				Visit(One.Height(X, Y), One.Slope());
			}
		}
		const Vec P = Turned(X, Y);
		if (Facets.empty() && Covers(P.X, P.Y))
		{
			Visit(Top(P.X, P.Y), Slope());
		}
	}

	double Top(double X, double Y) const
	{
		const double T = bAlongY ? (Y - Y0) / (Y1 - Y0) : (X - X0) / (X1 - X0);
		return TopLow + (TopHigh - TopLow) * std::clamp(T, 0.0, 1.0);
	}
	double Slope() const { return std::atan2(std::fabs(TopHigh - TopLow), bAlongY ? Y1 - Y0 : X1 - X0) * 57.29577951308232; }
	bool Covers(double X, double Y) const { return X >= X0 && X <= X1 && Y >= Y0 && Y <= Y1; }
};

class World : public WorldProbe
{
public:
	/** Everything is built in local coordinates and seen turned and moved, to prove that the grid does not matter. */
	double Angle = 0;
	Vec Offset;
	std::vector<Solid> Solids;
	mutable long long Queries = 0;

	Solid& Box(double X0, double Y0, double Z0, double X1, double Y1, double Z1, const std::string& Name)
	{
		Solids.push_back({std::min(X0, X1), std::min(Y0, Y1), Z0, std::max(X0, X1), std::max(Y0, Y1), Z1, Z1, Name});
		return Solids.back();
	}
	/** Triangles over a grid of points whose heights a function gives, like a landscape. */
	template <class F>
	Solid& Surface(double X0, double Y0, double X1, double Y1, double Quad, const std::string& Name, F Height)
	{
		Solids.push_back({X0, Y0, 0, X1, Y1, 0, 0, Name});
		for (double Y = Y0; Y < Y1 - 1; Y += Quad)
		{
			for (double X = X0; X < X1 - 1; X += Quad)
			{
				const auto At = [&](double PX, double PY) { return Vec{std::min(PX, X1), std::min(PY, Y1), Height(std::min(PX, X1), std::min(PY, Y1))}; };
				const Vec A = At(X, Y), B = At(X + Quad, Y), C = At(X + Quad, Y + Quad), D = At(X, Y + Quad);
				Solids.back().Facets.push_back({A, B, C});
				Solids.back().Facets.push_back({A, C, D});
			}
		}
		return Solids.back();
	}
	/** Steps up along +X from X at height Z, solid down to the ground at Base. */
	void Stairs(double X, double Y0, double Y1, double Z, int Count, double Rise, double Tread, double Base, const std::string& Name)
	{
		for (int I = 0; I < Count; ++I)
		{
			Box(X + I * Tread, Y0, Base, X + (I + 1) * Tread, Y1, Z + (I + 1) * Rise, Name);
		}
	}

	/** Call after the last change. */
	void Prepare()
	{
		for (const Solid& One : Solids)
		{
			Low.X = std::min(Low.X, One.LowX());
			Low.Y = std::min(Low.Y, One.LowY());
			High.X = std::max(High.X, One.HighX());
			High.Y = std::max(High.Y, One.HighY());
		}
		Wide = static_cast<int>((High.X - Low.X) / Tile) + 1;
		Deep = static_cast<int>((High.Y - Low.Y) / Tile) + 1;
		Tiles.assign(static_cast<std::size_t>(Wide * Deep), {});
		for (std::size_t I = 0; I < Solids.size(); ++I)
		{
			const Solid& S = Solids[I];
			for (std::size_t N = 0; N < S.Facets.size(); ++N)
			{
				const auto [Left, Right] = std::minmax({S.Facets[N].A.X, S.Facets[N].B.X, S.Facets[N].C.X});
				const auto [Near, Far] = std::minmax({S.Facets[N].A.Y, S.Facets[N].B.Y, S.Facets[N].C.Y});
				ForTiles(Left, Near, Right, Far, [&](std::size_t One) { Tiles[One].push_back({static_cast<int>(I), static_cast<int>(N)}); });
			}
			if (S.Facets.empty())
			{
				ForTiles(S.LowX(), S.LowY(), S.HighX(), S.HighY(), [&](std::size_t One) { Tiles[One].push_back({static_cast<int>(I), -1}); });
			}
		}
	}

	Vec ToWorld(const Vec& P) const
	{
		return {P.X * std::cos(Angle) - P.Y * std::sin(Angle) + Offset.X, P.X * std::sin(Angle) + P.Y * std::cos(Angle) + Offset.Y, P.Z + Offset.Z};
	}
	Vec ToLocal(const Vec& P) const
	{
		const double X = P.X - Offset.X, Y = P.Y - Offset.Y;
		return {X * std::cos(Angle) + Y * std::sin(Angle), -X * std::sin(Angle) + Y * std::cos(Angle), P.Z - Offset.Z};
	}

	void FindFloors(double X, double Y, double Bottom, double Top, std::vector<Floor>& Floors) const override
	{
		++Queries;
		Floors.clear();
		const Vec P = ToLocal({X, Y, 0});
		ForTiles(P.X, P.Y, P.X, P.Y, [&](std::size_t One) {
			for (const Part& It : Tiles[One])
			{
				const Solid& S = Solids[static_cast<std::size_t>(It.Solid)];
				const auto Add = [&](double Local, double Slope) {
					const double Z = Local + Offset.Z;
					if (S.bCollides && Z >= Bottom && Z <= Top)
					{
						Floors.push_back({Z, Slope, It.Solid});
					}
				};
				if (It.Facet < 0)
				{
					S.ForSurfaces(P.X, P.Y, Add);
				}
				else if (const Facet& F = S.Facets[static_cast<std::size_t>(It.Facet)]; F.Covers(P.X, P.Y))
				{
					Add(F.Height(P.X, P.Y), F.Slope());
				}
			}
		});
	}

	Contact Sweep(const Vec& WorldFrom, const Vec& WorldTo, double Radius, double Height, Geometry Shapes) const override
	{
		++Queries;
		const Vec From = ToLocal(WorldFrom), To = ToLocal(WorldTo);
		const Vec Move{To.X - From.X, To.Y - From.Y, To.Z - From.Z};
		const double Length = std::sqrt(Move.X * Move.X + Move.Y * Move.Y + Move.Z * Move.Z);
		Contact Hit;
		double First = 2;
		ForTiles(std::min(From.X, To.X) - Radius, std::min(From.Y, To.Y) - Radius, std::max(From.X, To.X) + Radius,
			std::max(From.Y, To.Y) + Radius, [&](std::size_t One) {
			for (const Part& It : Tiles[One])
			{
				const Solid& S = Solids[static_cast<std::size_t>(It.Solid)];
				if (Shapes == Geometry::Collision ? !S.bCollides : (!S.bLooks || S.bHidden))
				{
					continue;
				}
				for (double T = 0; T <= 1 && T < First;)
				{
					Vec Touched;
					const Vec At{From.X + Move.X * T, From.Y + Move.Y * T, From.Z + Move.Z * T};
					const double Gap = It.Facet < 0 ? Separation(S, At, Radius, Height, Touched)
						: Separation(S.Facets[static_cast<std::size_t>(It.Facet)], At, Radius, Height, Touched);
					if (Gap <= 0)
					{
						First = T;
						Hit = {true, T == 0, At.Z + Offset.Z, ToWorld(Touched), It.Solid};
						break;
					}
					if (Length <= 0 || T == 1)
					{
						break;
					}
					T = std::min(1.0, T + std::max(Gap, 0.2) / Length);
				}
			}
		});
		return Hit;
	}

	/** Set when the polygons of the navmesh do not follow the floor closely. */
	std::function<double(std::int32_t, const Vec&)> HeightOnNav;
	double NavHeight(std::int32_t Poly, const Vec& OnPlane) const override { return HeightOnNav ? HeightOnNav(Poly, OnPlane) : OnPlane.Z; }

	Object Describe(std::int32_t Id) const override
	{
		const Solid& One = Solids[static_cast<std::size_t>(Id)];
		return {One.Name, One.bHidden, One.bMovable};
	}

private:
	static constexpr double Tile = 200;
	Vec Low{1e30, 1e30, 0}, High{-1e30, -1e30, 0};
	int Wide = 0, Deep = 0;
	struct Part
	{
		int Solid, Facet;
	};
	std::vector<std::vector<Part>> Tiles;

	template <class F>
	void ForTiles(double X0, double Y0, double X1, double Y1, F Visit) const
	{
		const auto Column = [&](double X) { return static_cast<int>(std::floor((X - Low.X) / Tile)); };
		const auto Row = [&](double Y) { return static_cast<int>(std::floor((Y - Low.Y) / Tile)); };
		for (int Y = std::max(Row(Y0), 0); Y <= std::min(Row(Y1), Deep - 1); ++Y)
		{
			for (int X = std::max(Column(X0), 0); X <= std::min(Column(X1), Wide - 1); ++X)
			{
				Visit(static_cast<std::size_t>(Y * Wide + X));
			}
		}
	}

	/** Free space between a capsule and a triangle, and the triangle's nearest point. */
	static double Separation(const Facet& F, const Vec& Feet, double Radius, double Height, Vec& Touched)
	{
		const double Low = Feet.Z + Radius, High = std::max(Low, Feet.Z + Height - Radius);
		const auto Minus = [](const Vec& P, const Vec& Q) { return Vec{P.X - Q.X, P.Y - Q.Y, P.Z - Q.Z}; };
		const auto Dot = [](const Vec& P, const Vec& Q) { return P.X * Q.X + P.Y * Q.Y + P.Z * Q.Z; };
		if (F.Covers(Feet.X, Feet.Y))
		{
			const double Z = F.Height(Feet.X, Feet.Y);
			if (Z >= Low && Z <= High)
			{
				Touched = {Feet.X, Feet.Y, Z};
				return -Radius;
			}
		}
		double Best = 1e30;
		const auto Consider = [&](const Vec& On, const Vec& Axis) {
			const Vec Away = Minus(On, Axis);
			if (const double D = Dot(Away, Away); D < Best)
			{
				Best = D;
				Touched = On;
			}
		};
		// The inside of the triangle against the ends of the capsule's axis.
		const Vec U = Minus(F.B, F.A), V = Minus(F.C, F.A);
		const Vec N{U.Y * V.Z - U.Z * V.Y, U.Z * V.X - U.X * V.Z, U.X * V.Y - U.Y * V.X};
		for (const double End : {Low, High})
		{
			const Vec Axis{Feet.X, Feet.Y, End};
			const double T = Dot(Minus(Axis, F.A), N) / Dot(N, N);
			const Vec On{Axis.X - N.X * T, Axis.Y - N.Y * T, Axis.Z - N.Z * T};
			if (F.Covers(On.X, On.Y))
			{
				Consider(On, Axis);
			}
		}
		// Its edges against the whole axis.
		const Vec Corners[3] = {F.A, F.B, F.C};
		for (int E = 0; E < 3; ++E)
		{
			const Vec& P = Corners[E];
			const Vec D = Minus(Corners[(E + 1) % 3], P);
			const auto At = [&](double T) { T = std::clamp(T, 0.0, 1.0); return Vec{P.X + D.X * T, P.Y + D.Y * T, P.Z + D.Z * T}; };
			const double Flat = D.X * D.X + D.Y * D.Y;
			const Vec Side = At(Flat > 0 ? ((Feet.X - P.X) * D.X + (Feet.Y - P.Y) * D.Y) / Flat : 0);
			Consider(Side, {Feet.X, Feet.Y, std::clamp(Side.Z, Low, High)});
			for (const double End : {Low, High})
			{
				const Vec Axis{Feet.X, Feet.Y, End}, On = At(Dot(Minus(Axis, P), D) / Dot(D, D));
				Consider(On, {Feet.X, Feet.Y, std::clamp(On.Z, Low, High)});
			}
		}
		return std::sqrt(Best) - Radius;
	}

	/** Free space between a capsule and a solid, and the solid's nearest point. */
	static double Separation(const Solid& S, const Vec& At, double Radius, double Height, Vec& Touched)
	{
		if (S.Yaw != 0)
		{
			Solid Straight = {S.X0, S.Y0, S.Z0, S.X1, S.Y1, S.TopLow, S.TopHigh, {}};
			Straight.bAlongY = S.bAlongY;
			const Vec Local = S.Turned(At.X, At.Y);
			const double Gap = Separation(Straight, {Local.X, Local.Y, At.Z}, Radius, Height, Touched);
			const Vec Back = S.Turned(Touched.X, Touched.Y, 1);
			Touched = {Back.X, Back.Y, Touched.Z};
			return Gap;
		}
		const Vec& Feet = At;
		const double Low = Feet.Z + Radius, High = std::max(Low, Feet.Z + Height - Radius);
		Touched = {std::clamp(Feet.X, S.X0, S.X1), std::clamp(Feet.Y, S.Y0, S.Y1), 0};
		if (S.TopLow == S.TopHigh)
		{
			Touched.Z = Low > S.TopLow ? S.TopLow : High < S.Z0 ? S.Z0 : std::max(Low, S.Z0);
			const double Up = std::max({0.0, Low - S.TopLow, S.Z0 - High});
			return std::sqrt((Feet.X - Touched.X) * (Feet.X - Touched.X) + (Feet.Y - Touched.Y) * (Feet.Y - Touched.Y) + Up * Up) - Radius;
		}
		// Sloped: solve in the plane of the slope, the other axis is independent.
		const double Along = S.bAlongY ? Feet.Y : Feet.X, A = S.bAlongY ? S.Y0 : S.X0, B = S.bAlongY ? S.Y1 : S.X1;
		const double Aside = S.bAlongY ? Feet.X - Touched.X : Feet.Y - Touched.Y;
		const double Here = S.Top(Feet.X, Feet.Y);
		if (Along >= A && Along <= B && Low <= Here && High >= S.Z0)
		{
			Touched.Z = Here;
			return std::fabs(Aside) - Radius;
		}
		double Best = 1e30;
		const double Px[4] = {A, B, B, A}, Pz[4] = {S.Z0, S.Z0, S.TopHigh, S.TopLow};
		const auto Consider = [&](double QX, double QZ, double RX, double RZ) { // Q on the capsule, R on the solid
			const double D = std::hypot(QX - RX, QZ - RZ);
			if (D < Best)
			{
				Best = D;
				(S.bAlongY ? Touched.Y : Touched.X) = RX;
				Touched.Z = RZ;
			}
		};
		for (int E = 0; E < 4; ++E)
		{
			const double DX = Px[(E + 1) % 4] - Px[E], DZ = Pz[(E + 1) % 4] - Pz[E], Square = DX * DX + DZ * DZ;
			for (const double End : {Low, High})
			{
				const double T = Square > 0 ? std::clamp(((Along - Px[E]) * DX + (End - Pz[E]) * DZ) / Square, 0.0, 1.0) : 0;
				Consider(Along, End, Px[E] + DX * T, Pz[E] + DZ * T);
			}
			Consider(Along, std::clamp(Pz[E], Low, High), Px[E], Pz[E]);
		}
		return std::sqrt(Best * Best + Aside * Aside) - Radius;
	}
};

/** Voxelises, erodes by the agent's radius and merges cells into rectangles, as Recast does in outline. */
inline std::vector<NavPoly> BuildNav(const World& From, const Body& Agent, double Voxel)
{
	double X0 = 1e30, Y0 = 1e30, X1 = -1e30, Y1 = -1e30;
	for (const Solid& One : From.Solids)
	{
		X0 = std::min(X0, One.X0);
		Y0 = std::min(Y0, One.Y0);
		X1 = std::max(X1, One.X1);
		Y1 = std::max(Y1, One.Y1);
	}
	const int Wide = static_cast<int>((X1 - X0) / Voxel), Deep = static_cast<int>((Y1 - Y0) / Voxel);
	struct Span
	{
		int X, Y;
		double Z;
		int Solid;
		int Next[4] = {-1, -1, -1, -1};
		int Edge = 0, Poly = -1;
	};
	std::vector<Span> Spans;
	std::vector<std::vector<int>> Columns(static_cast<std::size_t>(Wide * Deep)), Over(static_cast<std::size_t>(Wide * Deep));
	for (std::size_t I = 0; I < From.Solids.size(); ++I)
	{
		const Solid& S = From.Solids[I];
		for (int Y = std::max(0, static_cast<int>((S.Y0 - Y0) / Voxel - 0.5)); S.bNav && Y < Deep && Y0 + (Y + 0.5) * Voxel <= S.Y1; ++Y)
		{
			for (int X = std::max(0, static_cast<int>((S.X0 - X0) / Voxel - 0.5)); X < Wide && X0 + (X + 0.5) * Voxel <= S.X1; ++X)
			{
				if (S.Covers(X0 + (X + 0.5) * Voxel, Y0 + (Y + 0.5) * Voxel))
				{
					Over[static_cast<std::size_t>(Y * Wide + X)].push_back(static_cast<int>(I));
				}
			}
		}
	}
	for (int Y = 0; Y < Deep; ++Y)
	{
		for (int X = 0; X < Wide; ++X)
		{
			const double PX = X0 + (X + 0.5) * Voxel, PY = Y0 + (Y + 0.5) * Voxel;
			const std::vector<int>& Here = Over[static_cast<std::size_t>(Y * Wide + X)];
			for (const int I : Here)
			{
				const Solid& S = From.Solids[static_cast<std::size_t>(I)];
				const double Z = S.Top(PX, PY);
				const bool bFree = std::none_of(Here.begin(), Here.end(), [&](int J) {
					const Solid& Other = From.Solids[static_cast<std::size_t>(J)];
					return J != I && Other.Z0 < Z + Agent.Height && (Other.Top(PX, PY) > Z + 0.5 || (Other.Top(PX, PY) > Z - 0.5 && J < I));
				});
				if (bFree && S.bNavFloor && S.Slope() <= Agent.MaxSlopeDegrees)
				{
					Columns[static_cast<std::size_t>(Y * Wide + X)].push_back(static_cast<int>(Spans.size()));
					Spans.push_back({X, Y, Z, I});
				}
			}
		}
	}
	const int DX[4] = {1, 0, -1, 0}, DY[4] = {0, 1, 0, -1};
	std::vector<int> Open;
	for (std::size_t I = 0; I < Spans.size(); ++I)
	{
		Span& One = Spans[I];
		bool bBorder = false;
		for (int D = 0; D < 4; ++D)
		{
			const int X = One.X + DX[D], Y = One.Y + DY[D];
			if (X >= 0 && Y >= 0 && X < Wide && Y < Deep)
			{
				for (const int J : Columns[static_cast<std::size_t>(Y * Wide + X)])
				{
					if (std::fabs(Spans[static_cast<std::size_t>(J)].Z - One.Z) <= Agent.StepHeight + 0.01)
					{
						One.Next[D] = J;
					}
				}
			}
			bBorder |= One.Next[D] < 0;
		}
		One.Edge = bBorder ? 0 : 1 << 20;
		if (bBorder)
		{
			Open.push_back(static_cast<int>(I));
		}
	}
	// Distance to the border with straight steps of 2 and diagonal steps of 3.
	for (std::size_t Next = 0; Next < Open.size(); ++Next)
	{
		const Span Here = Spans[static_cast<std::size_t>(Open[Next])];
		const auto Offer = [&](int To, int Edge) {
			if (To >= 0 && Spans[static_cast<std::size_t>(To)].Edge > Edge)
			{
				Spans[static_cast<std::size_t>(To)].Edge = Edge;
				Open.push_back(To);
			}
		};
		for (int D = 0; D < 4; ++D)
		{
			Offer(Here.Next[D], Here.Edge + 2);
			if (Here.Next[D] >= 0)
			{
				Offer(Spans[static_cast<std::size_t>(Here.Next[D])].Next[(D + 1) % 4], Here.Edge + 3);
			}
		}
	}
	const int Keep = 2 * static_cast<int>(std::ceil(Agent.Radius / Voxel - 1e-6));
	std::vector<NavPoly> Polys;
	const auto Usable = [&](int I) { return I >= 0 && Spans[static_cast<std::size_t>(I)].Edge >= Keep && Spans[static_cast<std::size_t>(I)].Poly < 0; };
	for (std::size_t I = 0; I < Spans.size(); ++I)
	{
		if (!Usable(static_cast<int>(I)))
		{
			continue;
		}
		const double Z = Spans[I].Z;
		const Solid& S = From.Solids[static_cast<std::size_t>(Spans[I].Solid)];
		const bool bFlat = S.TopLow == S.TopHigh;
		const auto Same = [&](int J) { return Usable(J) && bFlat && std::fabs(Spans[static_cast<std::size_t>(J)].Z - Z) < 0.1; };
		std::vector<int> Row{static_cast<int>(I)}, Cells;
		while (Same(Spans[static_cast<std::size_t>(Row.back())].Next[0]))
		{
			Row.push_back(Spans[static_cast<std::size_t>(Row.back())].Next[0]);
		}
		int Rows = 0;
		while (true)
		{
			++Rows;
			Cells.insert(Cells.end(), Row.begin(), Row.end());
			std::vector<int> Up;
			for (const int J : Row)
			{
				Up.push_back(Spans[static_cast<std::size_t>(J)].Next[1]);
			}
			if (!std::all_of(Up.begin(), Up.end(), Same))
			{
				break;
			}
			Row = Up;
		}
		for (const int J : Cells)
		{
			Spans[static_cast<std::size_t>(J)].Poly = static_cast<int>(Polys.size());
		}
		const double A = X0 + Spans[I].X * Voxel, B = Y0 + Spans[I].Y * Voxel, C = A + static_cast<double>(Row.size()) * Voxel, D = B + Rows * Voxel;
		NavPoly One;
		for (const Vec& P : {Vec{A, B, 0}, Vec{C, B, 0}, Vec{C, D, 0}, Vec{A, D, 0}})
		{
			One.Corners.push_back(From.ToWorld({P.X, P.Y, bFlat ? Z : S.Top(P.X, P.Y)}));
		}
		Polys.push_back(One);
	}
	for (const Span& One : Spans)
	{
		for (int D = 0; D < 4 && One.Poly >= 0; ++D)
		{
			const int Other = One.Next[D] < 0 ? -1 : Spans[static_cast<std::size_t>(One.Next[D])].Poly;
			std::vector<std::int32_t>& All = Polys[static_cast<std::size_t>(One.Poly)].Neighbors;
			if (Other >= 0 && Other != One.Poly && std::find(All.begin(), All.end(), Other) == All.end())
			{
				All.push_back(Other);
			}
		}
	}
	return Polys;
}
}
