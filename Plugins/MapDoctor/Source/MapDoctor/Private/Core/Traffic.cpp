#include "Core/Examiner.h"

namespace reuse::mapdoctor
{
double Throughput(double Width, double Radius, double Speed)
{
	const double Diameter = 2 * Radius;
	if (!(Radius > 0) || !(Speed > 0) || !(Width >= Diameter) || !std::isfinite(Width + Radius + Speed))
	{
		return 0;
	}
	// Fits a simulated crowd that pushes through an opening, a little on the low side.
	return Speed / Diameter * (Width / Diameter - 0.4);
}

/**
 * Splits the navmesh into rooms joined by doors: a watershed on the distance to the nearest wall.
 * Two rooms stay apart if the way between them is much narrower than both.
 */
void Examiner::FindRooms()
{
	const auto OnNav = [](std::int32_t, const Link& L) { return L.Has(LinkNav); };
	std::vector<std::int32_t> Edge;
	for (std::int32_t I = 0; I < Map.Num(); ++I)
	{
		int Straight = 0;
		for (const Link* L = Map.LinksBegin(I); L != Map.LinksEnd(I); ++L)
		{
			Straight += L->Has(LinkNav) && !L->Has(LinkDiagonal);
		}
		if (Map[I].OnNav() && Straight < 4)
		{
			Edge.push_back(I);
		}
	}
	Search Wall(Map);
	Wall.Run(Edge, INT32_MAX, Search::Jumps::None, OnNav, [](std::int32_t) { return false; });
	std::vector<std::int32_t> Order = Wall.Order();
	FreeRadius.assign(static_cast<std::size_t>(Map.Num()), 0);
	for (const std::int32_t I : Order)
	{
		FreeRadius[static_cast<std::size_t>(I)] = static_cast<float>(Map.CostToCm(Wall.Cost(I)) + Map.Cell / 2);
	}
	const auto Free = [this](std::int32_t I) { return static_cast<double>(FreeRadius[static_cast<std::size_t>(I)]); };
	std::sort(Order.begin(), Order.end(), [&](std::int32_t A, std::int32_t B) {
		return Wall.Cost(A) != Wall.Cost(B) ? Wall.Cost(A) > Wall.Cost(B) : A < B;
	});

	RoomOf.assign(static_cast<std::size_t>(Map.Num()), -1);
	DoorOf.assign(static_cast<std::size_t>(Map.Num()), -1);
	std::vector<std::int32_t> Peaks;
	Groups Basins(static_cast<std::int32_t>(Order.size()));
	const auto PeakOf = [&](std::int32_t Basin) { return Free(Peaks[static_cast<std::size_t>(Basin)]); };
	for (const std::int32_t I : Order)
	{
		std::int32_t Best = -1;
		for (int Pass = 0; Pass < 2; ++Pass)
		{
			for (const Link* L = Map.LinksBegin(I); L != Map.LinksEnd(I); ++L)
			{
				if (!L->Has(LinkNav) || RoomOf[static_cast<std::size_t>(L->To)] < 0)
				{
					continue;
				}
				const std::int32_t Other = Basins.Find(RoomOf[static_cast<std::size_t>(L->To)]);
				if (Pass == 0)
				{
					Best = Best < 0 || PeakOf(Other) > PeakOf(Best) || (PeakOf(Other) == PeakOf(Best) && Other < Best) ? Other : Best;
				}
				else if (Other != Best && std::min(PeakOf(Other), PeakOf(Best)) <= 1.5 * Free(I) + Map.Cell)
				{
					const std::int32_t Peak = PeakOf(Other) > PeakOf(Best) ? Peaks[static_cast<std::size_t>(Other)] : Peaks[static_cast<std::size_t>(Best)];
					Basins.Join(Other, Best);
					Best = Basins.Find(Best);
					Peaks[static_cast<std::size_t>(Best)] = Peak;
				}
			}
		}
		if (Best < 0)
		{
			Best = static_cast<std::int32_t>(Peaks.size());
			Peaks.push_back(I);
		}
		RoomOf[static_cast<std::size_t>(I)] = Best;
	}
	std::vector<std::int32_t> RoomIndex(Peaks.size(), -1);
	for (const std::int32_t I : Order)
	{
		std::int32_t& Mine = RoomOf[static_cast<std::size_t>(I)];
		const std::int32_t Root = Basins.Find(Mine);
		std::int32_t& Index = RoomIndex[static_cast<std::size_t>(Root)];
		if (Index < 0)
		{
			Index = static_cast<std::int32_t>(Rooms.size());
			Rooms.push_back({Peaks[static_cast<std::size_t>(Root)], 0});
		}
		Mine = Index;
		Rooms[static_cast<std::size_t>(Mine)].Area += Map[I].NavArea / 1e4;
	}

	// A door is a connected stretch of the border between two rooms.
	const auto Meets = [&](std::int32_t I, std::int32_t Other) {
		return std::any_of(Map.LinksBegin(I), Map.LinksEnd(I), [&](const Link& L) { return L.Has(LinkNav) && RoomOf[static_cast<std::size_t>(L.To)] == Other; });
	};
	for (std::int32_t I = 0; I < Map.Num(); ++I)
	{
		const std::int32_t Mine = RoomOf[static_cast<std::size_t>(I)];
		if (Mine < 0 || DoorOf[static_cast<std::size_t>(I)] >= 0)
		{
			continue;
		}
		for (const Link* L = Map.LinksBegin(I); L != Map.LinksEnd(I); ++L)
		{
			const std::int32_t Theirs = L->Has(LinkNav) ? RoomOf[static_cast<std::size_t>(L->To)] : Mine;
			if (Theirs == Mine)
			{
				continue;
			}
			std::vector<std::int32_t> Border{I};
			DoorOf[static_cast<std::size_t>(I)] = static_cast<std::int32_t>(Doors.size());
			Door One;
			One.Center = I;
			One.RoomA = Mine;
			One.RoomB = Theirs;
			for (std::size_t Next = 0; Next < Border.size(); ++Next)
			{
				for (const Link* M = Map.LinksBegin(Border[Next]); M != Map.LinksEnd(Border[Next]); ++M)
				{
					const std::int32_t Side = RoomOf[static_cast<std::size_t>(M->To)];
					if (M->Has(LinkNav) && DoorOf[static_cast<std::size_t>(M->To)] < 0
						&& ((Side == Mine && Meets(M->To, Theirs)) || (Side == Theirs && Meets(M->To, Mine))))
					{
						DoorOf[static_cast<std::size_t>(M->To)] = static_cast<std::int32_t>(Doors.size());
						Border.push_back(M->To);
					}
				}
			}
			Doors.push_back(One);
			break;
		}
	}
}

/** Walks from every spawn to a goal in every large room and counts what each route passes. */
void Examiner::MeasureTraffic()
{
	constexpr std::size_t MaxSpawns = 128, MaxGoals = 32;
	std::vector<std::int32_t> Goals, Starts;
	for (const std::int32_t I : StartGround)
	{
		if (I >= 0 && Goals.size() < MaxGoals / 2)
		{
			Goals.push_back(I);
		}
	}
	std::vector<std::int32_t> BySize;
	for (std::size_t R = 0; R < Rooms.size(); ++R)
	{
		if (Rooms[R].Area >= 2 && bMatters[static_cast<std::size_t>(Rooms[R].Peak)])
		{
			BySize.push_back(static_cast<std::int32_t>(R));
		}
	}
	std::sort(BySize.begin(), BySize.end(), [this](std::int32_t A, std::int32_t B) {
		const double Difference = Rooms[static_cast<std::size_t>(A)].Area - Rooms[static_cast<std::size_t>(B)].Area;
		return Difference != 0 ? Difference > 0 : A < B;
	});
	for (const std::int32_t R : BySize)
	{
		if (Goals.size() < MaxGoals)
		{
			Goals.push_back(Rooms[static_cast<std::size_t>(R)].Peak);
		}
	}
	if (Rooms.size() > MaxGoals)
	{
		Result.Notes.push_back(Format("Traffic is estimated from routes to the %d largest of %d areas.", static_cast<int>(Goals.size()), static_cast<int>(Rooms.size())));
	}
	std::vector<std::int32_t> SpawnIds;
	for (std::size_t S = 0; S < SpawnGround.size(); S += SpawnGround.size() / MaxSpawns + 1)
	{
		if (SpawnGround[S] >= 0)
		{
			SpawnIds.push_back(static_cast<std::int32_t>(S));
			Starts.push_back(SpawnGround[S]);
		}
	}
	if (Starts.empty())
	{
		Starts = Home;
		Starts.resize(std::min(Starts.size(), MaxSpawns));
		SpawnIds.assign(Starts.size(), -1);
	}
	const double Pairs = std::max<double>(1, static_cast<double>(Starts.size() * Goals.size()));

	const auto OnNav = [](std::int32_t, const Link& L) { return L.Has(LinkNav); };
	const auto Never = [](std::int32_t) { return false; };
	const auto RoomAt = [this](std::int32_t I) { return RoomOf[static_cast<std::size_t>(I)]; };
	std::vector<int> DoorTrips(Doors.size(), 0), LeadTrips(Leads.size(), 0);
	std::vector<std::vector<std::int32_t>> Costs(Goals.size(), std::vector<std::int32_t>(Starts.size(), -1));
	Search Walk(Map);
	const auto Stride = static_cast<std::size_t>(150 / Map.Cell);
	const auto DoorBase = static_cast<std::int32_t>(Rooms.size()), LeadBase = DoorBase + static_cast<std::int32_t>(Doors.size());
	for (std::size_t G = 0; G < Goals.size(); ++G)
	{
		Walk.Run({Goals[G]}, INT32_MAX, Search::Jumps::Backward, OnNav, Never);
		for (std::size_t S = 0; S < Starts.size(); ++S)
		{
			if (Starts[S] == Goals[G] || !Walk.Reached(Starts[S]))
			{
				continue;
			}
			Costs[G][S] = Walk.Cost(Starts[S]);
			Trip One{SpawnIds[S], Starts[S], Goals[G], Costs[G][S], {}};
			const auto Pass = [&One](std::int32_t What) {
				if (std::find(One.Passes.begin(), One.Passes.end(), What) == One.Passes.end())
				{
					One.Passes.push_back(What);
				}
			};
			std::vector<std::int32_t> Way{Starts[S]};
			while (Way.back() != Goals[G])
			{
				Way.push_back(Walk.Previous(Way.back()));
			}
			for (std::size_t W = 0; W + 1 < Way.size(); ++W)
			{
				const std::int32_t At = Way[W], Next = Way[W + 1];
				Pass(RoomAt(At));
				if (RoomAt(At) != RoomAt(Next) && DoorOf[static_cast<std::size_t>(At)] >= 0)
				{
					Door& Through = Doors[static_cast<std::size_t>(DoorOf[static_cast<std::size_t>(At)])];
					for (std::size_t N = W - std::min(W, Stride); Through.Share == 0 && N < std::min(W + 1 + Stride, Way.size()); ++N)
					{
						Through.Line.push_back(Way[N]);
					}
					Through.Share = 1;
					Pass(DoorBase + DoorOf[static_cast<std::size_t>(At)]);
				}
				const std::int32_t Block = std::max(Blocker[static_cast<std::size_t>(At)], Blocker[static_cast<std::size_t>(Next)]);
				if (Block >= 0)
				{
					const Link* Step = std::find_if(Map.LinksBegin(At), Map.LinksEnd(At), [Next](const Link& L) { return L.To == Next; });
					if (Step != Map.LinksEnd(At) && !Step->Has(LinkBody))
					{
						Pass(LeadBase + Block);
					}
				}
			}
			Pass(RoomAt(Goals[G]));
			for (const std::int32_t What : One.Passes)
			{
				if (What >= LeadBase)
				{
					++LeadTrips[static_cast<std::size_t>(What - LeadBase)];
				}
				else if (What >= DoorBase)
				{
					++DoorTrips[static_cast<std::size_t>(What - DoorBase)];
				}
			}
			Trips.push_back(std::move(One));
		}
	}
	for (std::size_t D = 0; D < Doors.size(); ++D)
	{
		Door& One = Doors[D];
		One.Share = DoorTrips[D] / Pairs;
		if (One.Line.empty())
		{
			continue;
		}
		// Rooms may meet anywhere along a passage. Its middle is halfway between its narrowest places.
		const auto IsNarrower = [this](std::int32_t A, std::int32_t B) { return FreeRadius[static_cast<std::size_t>(A)] < FreeRadius[static_cast<std::size_t>(B)]; };
		const auto First = std::min_element(One.Line.begin(), One.Line.end(), IsNarrower);
		const auto Last = std::min_element(One.Line.rbegin(), One.Line.rend(), IsNarrower);
		One.Center = One.Line[static_cast<std::size_t>((First - One.Line.begin()) + (One.Line.rend() - Last - 1)) / 2];
		One.Narrowest = Map.Position(One.Center);
		One.NavWidth = 2 * FreeRadius[static_cast<std::size_t>(One.Center)];
		// The grid only knows the width of the navmesh to within a cell, so a measurement beats it.
		const double Rough = One.NavWidth + 2 * Map.NavAgent.Radius;
		One.Width = Rough;
		if (Rough < 600)
		{
			One.Width = std::min(NarrowestAlong(World, LineOf(One.Line), Map.Character, One.Narrowest), Rough + 2 * Map.Cell);
		}
		One.Rate = Throughput(One.Width, Map.Character.Radius, Map.Character.Speed);
	}

	// A missing connection affects the routes that need it or that it would shorten.
	int Measured = 0;
	for (std::size_t N = 0; N < Leads.size(); ++N)
	{
		Lead& One = Leads[N];
		const auto PieceAt = [this](std::int32_t I) { return Piece[static_cast<std::size_t>(I)]; };
		int Affected = LeadTrips[N];
		if (One.Is == Lead::Kind::Missing)
		{
			const bool bApart = PieceAt(One.U) != PieceAt(One.V);
			const bool bDetour = !bApart && Measured++ < 40;
			Search FromU(Map), FromV(Map);
			if (bDetour)
			{
				FromU.Run({One.U}, INT32_MAX, Search::Jumps::Forward, OnNav, Never);
				FromV.Run({One.V}, INT32_MAX, Search::Jumps::Forward, OnNav, Never);
			}
			for (std::size_t G = 0; G < Goals.size(); ++G)
			{
				for (std::size_t S = 0; S < Starts.size(); ++S)
				{
					const std::int32_t From = Starts[S], To = Goals[G];
					if (bApart)
					{
						const auto Beside = [&](std::int32_t I) { return PieceAt(I) == PieceAt(One.U) || PieceAt(I) == PieceAt(One.V); };
						Affected += PieceAt(From) != PieceAt(To) && Beside(From) + Beside(To) > 0;
					}
					else if (bDetour && FromU.Reached(From) && FromV.Reached(From) && FromU.Reached(To) && FromV.Reached(To))
					{
						const std::int32_t Across = One.Cost + std::min(FromU.Cost(From) + FromV.Cost(To), FromV.Cost(From) + FromU.Cost(To));
						Affected += Costs[G][S] < 0 || Costs[G][S] - Across > Map.CmToCost(300);
					}
				}
			}
		}
		else if (One.Found.Why == Cause::NavmeshIsland)
		{
			const std::int32_t Island = One.U;
			for (std::size_t G = 0; Island >= 0 && G < Goals.size(); ++G)
			{
				for (std::size_t S = 0; S < Starts.size(); ++S)
				{
					Affected += Costs[G][S] < 0 && (PieceAt(Starts[S]) == PieceAt(Island)) != (PieceAt(Goals[G]) == PieceAt(Island));
				}
			}
		}
		One.Found.RouteShare = std::min(1.0, Affected / Pairs);
	}
}

/** Whether there is no way round a door. */
bool Examiner::IsOnlyWay(std::size_t Which) const
{
	Groups Joined(static_cast<std::int32_t>(Rooms.size()));
	for (std::size_t D = 0; D < Doors.size(); ++D)
	{
		if (D != Which)
		{
			Joined.Join(Doors[D].RoomA, Doors[D].RoomB);
		}
	}
	for (const Jump& One : Map.JumpsFrom)
	{
		Joined.Join(RoomOf[static_cast<std::size_t>(One.From)], RoomOf[static_cast<std::size_t>(One.To)]);
	}
	return Joined.Find(Doors[Which].RoomA) != Joined.Find(Doors[Which].RoomB);
}

/** The direction in which the floor stays level the longest: along the tread of a stair. */
Vec Examiner::AlongTread(const Vec& OnFloor) const
{
	constexpr int Turns = 36;
	constexpr double Stride = 8, Farthest = 300;
	Vec Best;
	double Longest = -1;
	for (int Turn = 0; Turn < Turns; ++Turn)
	{
		const double Angle = Turn * 3.14159265358979 / Turns;
		const Vec Side{std::cos(Angle), std::sin(Angle), 0};
		double Length = 0;
		for (const double Way : {1.0, -1.0})
		{
			Floor Under;
			for (double Away = Stride; Away <= Farthest && NearestFloor(World, OnFloor.X + Side.X * Way * Away, OnFloor.Y + Side.Y * Way * Away, OnFloor.Z, 3, Under); Away += Stride)
			{
				Length += Stride;
			}
		}
		if (Length > Longest)
		{
			Longest = Length;
			Best = Side;
		}
	}
	return Best;
}

/** How far one can go sideways on level floor over points that satisfy Holds, plus the reach of a body
 *  that stands at either end. 0 if one can step off to the side, as from the lowest steps of a stair. */
template <class F>
double Examiner::WidthAcross(const Vec& Center, const Vec& Sideways, double Radius, F Holds) const
{
	constexpr double Stride = 8;
	double Width = 0;
	for (const double Way : {Stride, -Stride})
	{
		const Vec Side = Sideways * Way;
		Vec At = Center;
		Floor Under;
		const auto IsLevel = [&](const Vec& Point) { return NearestFloor(World, Point.X, Point.Y, Center.Z, 3, Under); };
		for (; Width < 2000 && IsLevel(At + Side) && Holds(At + Side); At = At + Side)
		{
			Width += Stride;
		}
		if (const Vec Beside = At + Side; !IsLevel(Beside) && NearestFloor(World, Beside.X, Beside.Y, At.Z, Map.Character.StepHeight + 1, Under))
		{
			return 0;
		}
		for (double Beyond = Stride; Beyond <= Radius && IsLevel(At + Side * (Beyond / Stride)); Beyond += Stride)
		{
			Width += Stride;
		}
	}
	return Width;
}

void Examiner::FindChokePoints()
{
	constexpr double JamWidth = 1.5;
	std::vector<std::size_t> Busiest;
	for (std::size_t D = 0; D < Doors.size(); ++D)
	{
		if (Doors[D].Share > 0)
		{
			Busiest.push_back(D);
		}
	}
	std::sort(Busiest.begin(), Busiest.end(), [this](std::size_t A, std::size_t B) {
		return Doors[A].Share != Doors[B].Share ? Doors[A].Share > Doors[B].Share : A < B;
	});
	const double Needed = std::max(Options.HordeSize, 1) / std::max(Options.MaxHordeSeconds, 0.1);
	for (std::size_t Rank = 0; Rank < Busiest.size(); ++Rank)
	{
		Door& One = Doors[Busiest[Rank]];
		const double Seconds = One.Rate > 0 ? Options.HordeSize / One.Rate : 0;
		const bool bBusy = One.Share >= 0.25 && One.Rate < Needed;
		// The navmesh may be a thin strip on wide stairs, because of a railing or coarse voxels.
		double Strip = 0, Walkable = 0;
		const bool bUneven = std::any_of(Map.LinksBegin(One.Center), Map.LinksEnd(One.Center),
			[&](const Link& L) { return std::fabs(Map[L.To].Z - Map[One.Center].Z) > 6 && Map[L.To].Slope < 10; });
		if (bUneven && One.NavWidth < 200)
		{
			const Vec Middle = Map.Position(One.Center), Side = AlongTread(Middle), Up{-Side.Y, Side.X, 0};
			const auto RiseTo = [&](double Away) {
				const Vec At = Middle + Up * Away;
				Floor Found;
				return NearestFloor(World, At.X, At.Y, Middle.Z, Map.MaxRise, Found) ? Found.Z - Middle.Z : 0;
			};
			// On a stair the floor rises on one side and falls on the other, not so between two stairs that face each other.
			if (RiseTo(50) * RiseTo(-50) < 0 && CountSteps(World, {Middle, Middle - Up * 100}, Map.MaxRise).Count > 0
				&& CountSteps(World, {Middle, Middle + Up * 100}, Map.MaxRise).Count > 0)
			{
				const Body& Who = Map.Character;
				Strip = WidthAcross(Middle, Side, Map.NavAgent.Radius, [this](const Vec& At) {
					return Map.Nearest(At, 0.75 * Map.Cell, 60, [this](std::int32_t I) { return Map[I].OnNav(); }) >= 0;
				});
				Walkable = WidthAcross(Middle, Side, Who.Radius, [&](const Vec& At) {
					return FindFooting(World, At, Who.Radius, Who.Height, Who.StepHeight, Geometry::Collision).bStands;
				});
			}
		}
		const bool bPinched = Strip < 0.65 * Walkable;
		const Vec At = bPinched ? Map.Position(One.Center) : One.Narrowest;
		if (Rank < 20 || bBusy)
		{
			One.bOnlyWay = IsOnlyWay(Busiest[Rank]);
		}
		if (Rank < 20)
		{
			Result.Passages.push_back({At, One.Width, One.Rate, One.Share, One.bOnlyWay});
		}
		const bool bBlocked = std::any_of(Leads.begin(), Leads.end(), [&](const Lead& Other) {
			return Other.Is == Lead::Kind::Blocks && std::any_of(Other.Found.Spots.begin(), Other.Found.Spots.end(), [&](const Vec& Spot) { return Distance(Spot, At) < 200; });
		});
		if ((!bBusy && !bPinched) || bBlocked)
		{
			continue;
		}
		Finding& Found = AddLead(bPinched ? Cause::StairsNavmeshPinched : Cause::ChokePoint, At, {One.Center}).Found;
		Found.RouteShare = One.Share;
		const std::string Rate = One.Rate > 0 ? Format("About %.1f characters per second pass, so %d need %.0f seconds.", One.Rate, Options.HordeSize, Seconds)
			: std::string("That is no wider than the character, so hardly any get through.");
		if (bPinched)
		{
			Found.Unit = "cm";
			Found.Measured = Strip;
			Found.Required = Walkable;
			Found.Object = NameOf(Map[One.Center].Object);
			Found.Evidence.push_back(Format("The stairs are %.0f cm wide but the navmesh uses only about %.0f cm of that.", Walkable, Strip));
			Found.Fix = Format("Look for a railing or trim whose collision is wider than it looks and simplify it. If there is none, lower the Cell Size of the map's "
				"RecastNavMesh actor to %.0f cm. Then build paths again.", std::max(5.0, std::floor(Map.Character.Radius / 4)));
			Found.Evidence.push_back(Rate);
		}
		else
		{
			const double Diameter = 2 * Map.Character.Radius;
			double Wanted = std::max(One.Width, JamWidth * Diameter);
			while (Throughput(Wanted, Map.Character.Radius, Map.Character.Speed) < Needed && Wanted < 2000)
			{
				Wanted += 5;
			}
			Found.Unit = "characters/s";
			Found.Measured = One.Rate;
			Found.Required = Needed;
			Found.Evidence.push_back(Format("%.0f%% of all routes pass an opening of %.0f cm, room for %d at a time.", 100 * One.Share, One.Width,
				std::max(1, static_cast<int>(One.Width / Diameter))));
			Found.Evidence.push_back(Rate);
			if (One.Width < JamWidth * Diameter)
			{
				Found.Evidence.push_back("Two characters that arrive together can wedge in an opening this narrow.");
			}
			Found.Fix = Format("Widen it to %.0f cm%s.", Wanted, One.bOnlyWay ? ", or open a second way: there is none round it" : ", or make the ways round it shorter");
		}
		Found.Level = One.Share >= 0.5 && One.Rate < Needed / 2 ? Severity::Major : Severity::Minor;
	}
}

/** Chooses few routes that together pass every room, door and blocked way that AI can get to. */
void Examiner::PlanRoutes()
{
	const std::size_t Limit = static_cast<std::size_t>(std::max(Options.MaxRoutes, 0));
	std::vector<std::uint8_t> bCovered(Rooms.size() + Doors.size() + Leads.size(), 0), bChosen(Trips.size(), 0);
	std::vector<std::uint8_t> bStarted(Input.Spawns.size(), 0);
	const auto Choose = [&](std::size_t Best) {
		const Trip& One = Trips[Best];
		bChosen[Best] = 1;
		for (const std::int32_t What : One.Passes)
		{
			bCovered[static_cast<std::size_t>(What)] = 1;
		}
		if (One.Spawn >= 0)
		{
			bStarted[static_cast<std::size_t>(One.Spawn)] = 1;
		}
		Result.Routes.push_back({One.Spawn, Map.Position(One.From), Map.Position(One.Goal), Map.CostToCm(One.Cost)});
	};
	// What a trip adds only shrinks, so an old count that is too small needs no recount.
	std::vector<std::size_t> Adds(Trips.size(), SIZE_MAX);
	while (Result.Routes.size() < Limit)
	{
		std::size_t Best = Trips.size(), Most = 0;
		for (std::size_t T = 0; T < Trips.size(); ++T)
		{
			if (bChosen[T] || Adds[T] <= Most)
			{
				continue;
			}
			Adds[T] = static_cast<std::size_t>(std::count_if(Trips[T].Passes.begin(), Trips[T].Passes.end(),
				[&](std::int32_t What) { return !bCovered[static_cast<std::size_t>(What)]; }));
			if (Adds[T] > Most)
			{
				Best = T;
				Most = Adds[T];
			}
		}
		if (Best == Trips.size())
		{
			break;
		}
		Choose(Best);
	}
	// Every spawn deserves a walker, even if its way is covered.
	for (std::size_t T = 0; T < Trips.size() && Result.Routes.size() < Limit; ++T)
	{
		if (Trips[T].Spawn >= 0 && !bStarted[static_cast<std::size_t>(Trips[T].Spawn)])
		{
			Choose(T);
		}
	}
}
}
