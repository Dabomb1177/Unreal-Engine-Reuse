#include "Core/LivingWorldInternal.h"

#include <queue>

namespace reuse::livingworld
{
namespace
{
constexpr const char* kPlaceStart[] = {"Ash", "Black", "Cold", "Dust", "Elm", "Fair", "Grey", "Hollow", "Iron", "Kings", "Lone",
	"Marsh", "North", "Old", "Pine", "Raven", "Salt", "Stone", "Thorn", "West", "White", "Wolf", "Red", "Mill"};
constexpr const char* kPlaceEnd[] = {"ford", "gate", "haven", "reach", "field", "bridge", "well", "watch", "wick", "crest", "moor",
	"fall", "port", "hollow", "stead", "cross", "barrow", "mouth", "ridge", "end"};
constexpr const char* kPowerStart[] = {"Free", "Iron", "Silent", "Red", "Broken", "Last", "Northern", "Golden", "Grey", "Sworn",
	"Burning", "Hidden", "First", "Pale", "River", "Bitter"};
constexpr const char* kPowerEnd[] = {"Compact", "Hand", "Company", "League", "Watch", "Covenant", "Union", "Banner", "Circle",
	"Guard", "Assembly", "Brotherhood", "Chain", "Order", "Lanterns", "Wardens"};
constexpr const char* kFirst[] = {"Ada", "Bram", "Cora", "Dov", "Edda", "Finn", "Greta", "Hale", "Ines", "Joss", "Kira", "Lev",
	"Mara", "Nils", "Orla", "Pike", "Quinn", "Rhea", "Sten", "Tamsin", "Ulric", "Vera", "Wren", "Yara", "Zane", "Iver", "Odile", "Tobin",
	"Anselm", "Brea", "Caleb", "Dagny", "Emrik", "Freya", "Gideon", "Hester", "Isak", "Juno", "Konrad", "Liesl", "Milo", "Noor", "Oswin", "Petra",
	"Rasmus", "Sunniva", "Theo", "Willa"};
constexpr const char* kLast[] = {"Ashdown", "Barrow", "Crane", "Dask", "Ember", "Falk", "Garrick", "Holt", "Ilves", "Kane",
	"Lorne", "Marrow", "Nettle", "Osgood", "Pell", "Rook", "Sable", "Thorne", "Varga", "Wick", "Yates", "Calder", "Doyle", "Stroud",
	"Alder", "Birch", "Copper", "Drake", "Eller", "Finch", "Grange", "Hawke", "Irons", "Jarrow", "Kestrel", "Lund", "Moss", "North", "Oakes", "Pryce",
	"Quill", "Reed", "Slate", "Tanner", "Underhill", "Vance", "Weller", "York", "Aldous", "Brand", "Corrie", "Dunmore", "Esker", "Fallow", "Gale", "Harrow",
	"Inch", "Joyce", "Kerr", "Lomax", "Mercer", "Nash", "Orme", "Poole"};

struct Terrain
{
	i32 Yield[kGoods];
	i32 Wildness;
};
constexpr Terrain kTerrains[] = {
	{{8000, 200, 1500, 300, 800}, 180},  // plains
	{{8000, 250, 1200, 250, 900}, 150},  // more plains, as they feed the rest
	{{4000, 250, 5000, 800, 600}, 330},  // hills
	{{5000, 750, 3500, 300, 700}, 390},  // woods
	{{6500, 250, 1200, 300, 2200}, 210}, // coast
	{{3000, 500, 1300, 1600, 2600}, 120}, // town
};

template <size_t N>
const char* Pick(const char* const (&From)[N], i32 Index) { return From[size_t(Index) % N]; }
}

std::string World::NewName(i32 Which)
{
	const auto Taken = [&](const std::string& Name)
	{
		const auto Same = [&Name](const auto& Item) { return Item.Name == Name; };
		return Which == 0 ? std::any_of(S.Regions.begin(), S.Regions.end(), Same)
			: Which == 1  ? std::any_of(S.Factions.begin(), S.Factions.end(), Same)
						  : std::any_of(S.People.begin(), S.People.end(), Same);
	};
	// Two factions should not share a word either, nor two living strangers a family name, while there are enough of them.
	const auto TooClose = [&](const std::string& Name)
	{
		const std::string First = Name.substr(0, Name.rfind(' ')), Last = Name.substr(Name.rfind(' ') + 1);
		if (Which == 2)
		{
			return std::any_of(S.People.begin(), S.People.end(), [&Last](const Person& P) { return !P.Dead && P.Name.ends_with(" " + Last); });
		}
		return Which == 1 && std::any_of(S.Factions.begin(), S.Factions.end(),
			[&](const Faction& F) { return F.Name.rfind(First + " ", 0) == 0 || (F.Name.size() > Last.size() && F.Name.ends_with(" " + Last)); });
	};
	std::string Name;
	for (i32 Try = 0; Try < 200; ++Try)
	{
		const i32 One = Between(0, 1 << 20), Two = Between(0, 1 << 20);
		Name = Which == 0 ? std::string(Pick(kPlaceStart, One)) + Pick(kPlaceEnd, Two)
			: Which == 1  ? "the " + std::string(Pick(kPowerStart, One)) + " " + Pick(kPowerEnd, Two)
						  : std::string(Pick(kFirst, One)) + " " + Pick(kLast, Two);
		if (Try > 60)
		{
			Name += " " + std::to_string(Try / 10 - 4 + i32(S.NextId % 90));
		}
		if (!Taken(Name) && (Try > 40 || !TooClose(Name)))
		{
			break;
		}
	}
	return Name;
}

World::World() { S.Phase = i32(Work::Count); }

void World::Reset(const Setup& InSetup)
{
	Begin(InSetup);
	Run(0);
}

void World::Begin(const Setup& InSetup)
{
	S = {};
	S.Random = Mix(InSetup.Seed + 0x51ed270b);
	S.Phase = i32(Work::Count);

	const auto Factor = [](double Value) { return std::isfinite(Value) ? std::clamp(Value, 0.0, 4.0) : 1.0; };
	Rules& T = S.Tuning = InSetup.Tuning;
	for (double* Value : {&T.Aggression, &T.Trade, &T.Calamities, &T.Resistance, &T.RumourSpeed, &T.RumourError})
	{
		*Value = Factor(*Value);
	}
	T.DaysPerYear = std::clamp(T.DaysPerYear, 4, 400);
	T.CouncilDays = std::clamp(T.CouncilDays, 1, 30);
	T.MaxFactions = std::clamp(T.MaxFactions, 4, kMaxFactions);
	T.MaxEvents = std::clamp(T.MaxEvents, 200, 20000);

	BuildMap(InSetup);
	BuildDerived();
	BuildFactions(InSetup);
	CountAll(S.Book.StartGoods, S.Book.StartPeople);
	AddHours(i64(std::clamp(InSetup.HistoryDays, 0, 5000)) * kHoursPerDay);
}

void World::BuildMap(const Setup& InSetup)
{
	const std::vector<RegionSetup>& Given = InSetup.Regions;
	const i32 Wished = i32(std::min<size_t>(Given.size(), size_t(kMaxRegions)));
	const i32 Count = std::clamp(Given.empty() ? InSetup.RegionCount : Wished + std::clamp(InSetup.MoreRegions, 0, kMaxRegions), 2, kMaxRegions);
	S.Regions.resize(size_t(Count));

	// Positions: the given ones, if they are all different, and evenly scattered ones for the rest.
	const auto Apart = [this](size_t A, double X, double Y)
	{
		const double DX = S.Regions[A].X - X, DY = S.Regions[A].Y - Y;
		return DX * DX + DY * DY;
	};
	const auto GapAt = [&](size_t Self, size_t Among, double X, double Y)
	{
		double Nearest = 1e18;
		for (size_t Other = 0; Other < Among; ++Other)
		{
			Nearest = Other == Self ? Nearest : std::min(Nearest, Apart(Other, X, Y));
		}
		return Nearest;
	};
	const auto SpacingOf = [&](size_t Among)
	{
		double Sum = 0;
		for (size_t R = 0; R < Among; ++R)
		{
			Sum += std::sqrt(GapAt(R, Among, S.Regions[R].X, S.Regions[R].Y)) / double(Among);
		}
		return Sum;
	};
	bool bPlaced = Wished > 0;
	double MidX = 0, MidY = 0;
	for (size_t R = 0; bPlaced && R < size_t(Wished); ++R)
	{
		S.Regions[R].X = std::clamp(Given[R].X, -100'000'000, 100'000'000);
		S.Regions[R].Y = std::clamp(Given[R].Y, -100'000'000, 100'000'000);
		for (size_t Other = 0; Other < R; ++Other)
		{
			bPlaced &= Apart(Other, S.Regions[R].X, S.Regions[R].Y) > 0;
		}
		MidX += double(S.Regions[R].X) / Wished;
		MidY += double(S.Regions[R].Y) / Wished;
	}
	const double Spread = bPlaced && Wished > 1 ? SpacingOf(size_t(Wished)) : 1000;
	const i32 Side = i32(std::min(1e8, Spread * std::sqrt(double(Count))));
	const i32 Left = bPlaced ? i32(MidX) - Side / 2 : 0, Low = bPlaced ? i32(MidY) - Side / 2 : 0;
	for (size_t R = bPlaced ? size_t(Wished) : 0; R < size_t(Count); ++R)
	{
		double Best = -1;
		i32 BestX = 0, BestY = 0;
		for (i32 Try = 0; Try < 12; ++Try)
		{
			const i32 X = Left + Between(0, Side), Y = Low + Between(0, Side);
			const double Nearest = GapAt(R, R, X, Y);
			if (Nearest > Best)
			{
				Best = Nearest;
				BestX = X;
				BestY = Y;
			}
		}
		S.Regions[R].X = BestX;
		S.Regions[R].Y = BestY;
	}

	const i64 Crowd = std::clamp(InSetup.PeoplePerRegion, 50, 100'000);
	for (size_t R = 0; R < size_t(Count); ++R)
	{
		Region& Place = S.Regions[R];
		const RegionSetup* Wish = R < Given.size() ? &Given[R] : nullptr;
		Place.Name = Wish && !Wish->Name.empty() ? Shorten(Wish->Name, 64) : NewName(0);
		const Terrain& Kind = kTerrains[Between(0, i32(std::size(kTerrains)) - 1)];
		const bool bGivenYield = Wish && std::any_of(Wish->Yield.begin(), Wish->Yield.end(), [](i32 Y) { return Y > 0; });
		for (size_t G = 0; G < size_t(kGoods); ++G)
		{
			Place.Yield[G] = bGivenYield ? std::clamp(Wish->Yield[G], 0, 100'000) : i32(Kind.Yield[G] * (0.75 + 0.5 * Unit()));
			Place.Labour[G] = 1000 / kGoods;
		}
		Place.Wildness = Clamp1000(Kind.Wildness * (0.5 + Unit()));
		Place.Danger = Place.Wildness;
		Place.People = Wish && Wish->People > 0 ? std::min<i64>(Wish->People, 10'000'000) : i64(double(Crowd) * (0.55 + 0.9 * Unit()));
		Place.Land = i32(std::clamp<i64>(Place.People, 40, 10'000'000) * 3 / 8);
		for (i32 G = 0; G < kGoods; ++G)
		{
			Place.Goods[size_t(G)] = i64(DailyNeed(Place, G) * (12 + 18 * Unit()));
		}
	}

	// Roads: the given ones; if there are none, join any two places with nothing between them.
	const auto Join = [this](i32 A, i32 B, i32 Time)
	{
		const auto Same = [&](const Road& R) { return R.A == A && R.B == B; };
		if (A > B)
		{
			std::swap(A, B);
		}
		if (A != B && std::none_of(S.Roads.begin(), S.Roads.end(), Same))
		{
			S.Roads.push_back({A, B, std::clamp(Time, 2, 240)});
		}
	};
	const double Spacing = SpacingOf(size_t(Count));
	const auto TimeBetween = [&](i32 A, i32 B)
	{
		const Region& To = S.Regions[size_t(B)];
		return i32(12 * std::sqrt(Apart(size_t(A), To.X, To.Y)) / std::max(Spacing, 1.0));
	};
	for (const Road& R : InSetup.Roads)
	{
		if (R.A >= 0 && R.B >= 0 && R.A < Count && R.B < Count && S.Roads.size() < 4096)
		{
			Join(R.A, R.B, R.Hours > 0 ? R.Hours : TimeBetween(R.A, R.B));
		}
	}
	const bool bGenerate = S.Roads.empty();
	for (i32 A = 0; bGenerate && A < Count; ++A)
	{
		for (i32 B = A + 1; B < Count; ++B)
		{
			const Region& One = S.Regions[size_t(A)];
			const Region& Two = S.Regions[size_t(B)];
			const double Gap = Apart(size_t(A), Two.X, Two.Y);
			bool bClear = true;
			for (size_t C = 0; bClear && C < size_t(Count); ++C)
			{
				bClear = C == size_t(A) || C == size_t(B) || Apart(C, One.X, One.Y) + Apart(C, Two.X, Two.Y) > Gap;
			}
			if (bClear)
			{
				Join(A, B, TimeBetween(A, B));
			}
		}
	}

	// Given roads can leave parts of the map cut off. Join the closest pair until everything hangs together.
	std::vector<i32> Part(static_cast<size_t>(Count));
	for (;;)
	{
		for (i32 R = 0; R < Count; ++R)
		{
			Part[size_t(R)] = R;
		}
		for (bool bChanged = true; bChanged;)
		{
			bChanged = false;
			for (const Road& R : S.Roads)
			{
				i32& One = Part[size_t(R.A)];
				i32& Two = Part[size_t(R.B)];
				bChanged |= One != Two;
				One = Two = std::min(One, Two);
			}
		}
		i32 BestA = kNone, BestB = kNone;
		double Best = 1e19;
		for (i32 A = 0; A < Count; ++A)
		{
			for (i32 B = A + 1; B < Count; ++B)
			{
				const double Gap = Apart(size_t(A), S.Regions[size_t(B)].X, S.Regions[size_t(B)].Y);
				if (Part[size_t(A)] != Part[size_t(B)] && Gap < Best)
				{
					Best = Gap;
					BestA = A;
					BestB = B;
				}
			}
		}
		if (BestA == kNone)
		{
			return;
		}
		Join(BestA, BestB, TimeBetween(BestA, BestB));
	}
}

void World::BuildDerived()
{
	const auto N = S.Regions.size();
	LinkStart.assign(N + 1, 0);
	for (const Road& R : S.Roads)
	{
		++LinkStart[size_t(R.A) + 1];
		++LinkStart[size_t(R.B) + 1];
	}
	for (size_t R = 0; R < N; ++R)
	{
		LinkStart[R + 1] += LinkStart[R];
	}
	Links.assign(size_t(LinkStart[N]), 0);
	LinkHours.assign(Links.size(), 0);
	std::vector<i32> Fill(LinkStart.begin(), LinkStart.end() - 1);
	for (const Road& R : S.Roads)
	{
		for (const auto& [From, To] : {std::pair(R.A, R.B), std::pair(R.B, R.A)})
		{
			const auto Slot = size_t(Fill[size_t(From)]++);
			Links[Slot] = To;
			LinkHours[Slot] = R.Hours;
		}
	}

	constexpr i32 kFarOff = 1 << 29;
	Shortest.assign(N * N, kFarOff);
	Towards.assign(N * N, -1);
	for (size_t Goal = 0; Goal < N; ++Goal)
	{
		using Entry = std::pair<i32, i32>;
		std::priority_queue<Entry, std::vector<Entry>, std::greater<>> Open;
		Shortest[Goal * N + Goal] = 0;
		Open.push({0, i32(Goal)});
		while (!Open.empty())
		{
			const auto [Time, At] = Open.top();
			Open.pop();
			if (Time > Shortest[size_t(At) * N + Goal])
			{
				continue;
			}
			for (auto L = size_t(LinkStart[size_t(At)]); L < size_t(LinkStart[size_t(At) + 1]); ++L)
			{
				const size_t Slot = size_t(Links[L]) * N + Goal;
				if (Time + LinkHours[L] < Shortest[Slot])
				{
					Shortest[Slot] = Time + LinkHours[L];
					Towards[Slot] = std::int16_t(At);
					Open.push({Shortest[Slot], Links[L]});
				}
			}
		}
	}
}

void World::BuildFactions(const Setup& InSetup)
{
	const std::vector<FactionSetup>& Given = InSetup.Factions;
	const i32 Most = std::min(RegionCount(), S.Tuning.MaxFactions);
	const i32 Count = std::clamp(Given.empty() ? InSetup.FactionCount : i32(std::min<size_t>(Given.size(), size_t(kMaxFactions))), 1, Most);
	const auto Free = [this](i32 R) { return R >= 0 && R < RegionCount() && S.Regions[size_t(R)].Owner == kNone; };
	const auto Claim = [this](i32 R, i32 F)
	{
		Region& Place = S.Regions[size_t(R)];
		Place.Owner = Place.Homeland = F;
		const i64 Guards = Place.People / 20;
		Place.People -= Guards;
		Place.Soldiers = Guards;
	};
	for (i32 F = 0; F < Count; ++F)
	{
		const FactionSetup* Wish = size_t(F) < Given.size() ? &Given[size_t(F)] : nullptr;
		i32 Capital = Wish && Free(Wish->Capital) ? Wish->Capital : kNone;
		// Otherwise the free place furthest from all other capitals.
		i64 Best = -1;
		for (i32 R = 0; !(Wish && Free(Wish->Capital)) && R < RegionCount(); ++R)
		{
			i64 Nearest = 1 << 20;
			for (i32 Other = 0; Other < F; ++Other)
			{
				Nearest = std::min<i64>(Nearest, TravelHours(R, S.Factions[size_t(Other)].Capital));
			}
			Nearest = Nearest * 1000 + Between(0, 999);
			if (Free(R) && Nearest > Best)
			{
				Best = Nearest;
				Capital = R;
			}
		}
		if (Capital == kNone)
		{
			break;
		}
		Faction New;
		New.Name = Wish && !Wish->Name.empty() ? Shorten(Wish->Name, 64) : NewName(1);
		New.Alive = true;
		New.Capital = Capital;
		New.Restless = Between(0, 400);
		S.Factions.push_back(std::move(New));
		Claim(Capital, F);
	}
	for (Faction& F : S.Factions)
	{
		F.Views.resize(S.Factions.size());
		F.Pacts.resize(S.Factions.size());
	}
	for (i32 R = 0; R < RegionCount() && size_t(R) < InSetup.Regions.size(); ++R)
	{
		const i32 Owner = InSetup.Regions[size_t(R)].Owner;
		if (Free(R) && Owner >= 0 && Owner < FactionCount())
		{
			Claim(R, Owner);
		}
	}
	// The factions grow in turn until two thirds of the map is taken, if the setup named no owners.
	const bool bGrow = std::none_of(InSetup.Regions.begin(), InSetup.Regions.end(), [](const RegionSetup& R) { return R.Owner != kNone; });
	for (i32 Turn = 0, Left = RegionCount() * 2 / 3 - FactionCount(); bGrow && Left > 0 && Turn < RegionCount() * FactionCount(); ++Turn)
	{
		const i32 F = Turn % FactionCount();
		i32 Closest = kNone;
		for (i32 R = 0; R < RegionCount(); ++R)
		{
			const auto Next = Neighbours(R);
			if (Free(R) && std::any_of(Next.begin(), Next.end(), [&](i32 N) { return S.Regions[size_t(N)].Owner == F; }) &&
				(Closest == kNone || TravelHours(R, S.Factions[size_t(F)].Capital) < TravelHours(Closest, S.Factions[size_t(F)].Capital)))
			{
				Closest = R;
			}
		}
		if (Closest != kNone)
		{
			Claim(Closest, F);
			--Left;
		}
	}
	// Some of the wild places are empty, waiting for settlers.
	for (size_t R = InSetup.Regions.size(); bGrow && R < S.Regions.size(); ++R)
	{
		Region& Place = S.Regions[R];
		if (Place.Owner == kNone && Chance(0.4))
		{
			Place.People /= 25;
			std::for_each(Place.Goods.begin(), Place.Goods.end(), [](i64& Held) { Held /= 25; });
		}
	}
	for (i32 F = 0; F < FactionCount(); ++F)
	{
		Faction& Power = S.Factions[size_t(F)];
		Power.Regions = Power.PeakRegions = i32(std::count_if(S.Regions.begin(), S.Regions.end(), [F](const Region& R) { return R.Owner == F; }));
		const Id Leader = AddPerson(F, Power.Capital, Role::Leader, Between(30, 55)).Self;
		S.Factions[size_t(F)].Leader = Leader;
		if (size_t(F) < Given.size())
		{
			Person& Chief = *PersonRef(Leader);
			if (!Given[size_t(F)].LeaderName.empty())
			{
				Chief.Name = Shorten(Given[size_t(F)].LeaderName, 64);
			}
			if (!Given[size_t(F)].RandomNature)
			{
				const auto Within = [](i32 Value) { return std::clamp(Value, -100, 100); };
				const Traits& N = Given[size_t(F)].Nature;
				Chief.Nature = {Within(N.Aggression), Within(N.Greed), Within(N.Honour), Within(N.Caution), Within(N.Kindness)};
			}
		}
		for (const Role Job : {Role::Commander, Role::Envoy, Role::Steward})
		{
			AddPerson(F, Power.Capital, Job, Between(20, 50));
		}
		S.Factions[size_t(F)].Origin = Record(EventKind::Founded, Power.Capital, Actor::OfFaction(F), {}, 0, 0, 0, Leader);
	}
	for (Region& Place : S.Regions)
	{
		Place.Unrest = Between(50, 200);
		Place.Seen.fill(LookAt(Place));
	}
}
}
