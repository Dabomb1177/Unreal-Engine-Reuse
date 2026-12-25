#include "Core/Planner.h"
#include "Core/Random.h"
#include "Arena.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <queue>
#include <unordered_map>

using namespace arena;

namespace
{
/** Tries everything a single player can do, with nothing but the rules of the game. Slow and simple. */
struct BruteForce
{
	struct Edge { int To; PlanStep Step; };

	BruteForce(const Rules& InRules, std::int32_t LastRound, std::size_t MostStates) : R(InRules)
	{
		World W = R.Start();
		W.Players = 1;
		W.Buyers.push_back(R.NewBuyer());
		W.Buyers[0].bActive = true;
		Add(W);
		for (std::size_t N = 0; N < Worlds.size() && !bTooLarge; ++N)
		{
			const World Here = Worlds[N];
			std::vector<Edge> Out;
			const auto Go = [&](const World& Next, const PlanStep& Step) { Out.push_back({Add(Next), Step}); };
			for (std::int32_t O = 0; O < std::int32_t(R.Offers.size()); ++O)
			{
				Buy(Here, O, Go);
			}
			World Later = Here;
			R.StartRound(Later, std::min(Here.Round + 1, LastRound));
			Go(Later, {-1, -1, -1, -1, Later.Round, 0});
			for (std::size_t V = 0; V < Here.Variables.size(); ++V)
			{
				if (Here.VariableUntil[V] > 0)
				{
					World Next = Here;
					R.SetVariable(Next, std::int32_t(V), R.Source().Variables[V].Start, 0, Ignored);
					Go(Next, {-1, -1, -1, std::int32_t(V), Next.Round, 0});
				}
			}
			Edges.push_back(std::move(Out));
			bTooLarge = Worlds.size() > MostStates;
		}
	}

	template <class TGo> void Buy(const World& Here, std::int32_t O, TGo&& Go)
	{
		const std::vector<std::int32_t>& Zones = R.Offers[std::size_t(O)].Zones;
		if (!Zones.empty() && std::none_of(Zones.begin(), Zones.end(), [&](std::int32_t Z) { return Here.Reached[std::size_t(Z)] != 0; }))
		{
			return;
		}
		const std::int32_t Me = 0, NumItems = std::int32_t(R.Items.size());
		const auto Hold = [&](World& W, std::int32_t I)
		{
			W.Buyers[0].Held = I;
			return I < 0 || W.Buyers[0].Items[std::size_t(I)].Count > 0;
		};
		for (std::int32_t Held = -1; Held < NumItems; ++Held)
		{
			World Next = Here;
			if (!Hold(Next, Held))
			{
				continue;
			}
			const Points Price = R.Price(Next, Me, O);
			if (Price < 0 || Price > R.Source().Settings.MostPoints || R.Allows(Next, Me, O) != Refusal::None ||
				R.Apply(Next, {&Me, 1}, O, 0, Ignored) != Refusal::None)
			{
				continue;
			}
			const std::int32_t Box = R.Offers[std::size_t(O)].Box;
			if (Box < 0)
			{
				Go(Next, {O, -1, Held, -1, Next.Round, Price});
				continue;
			}
			std::vector<std::uint64_t> Weights;
			if (R.BoxWeights(Next, Me, Box, 0, Weights) == 0)
			{
				continue;
			}
			Go(Next, {O, -1, Held, -1, Next.Round, Price}); // the item can be left in the box
			double Total = 0;
			for (const BoxEntryDef& E : R.Source().Boxes[std::size_t(Box)].Entries)
			{
				Total += E.Weight;
			}
			for (std::size_t E = 0; E < Weights.size(); ++E)
			{
				for (std::int32_t GivenUp = -1; GivenUp < NumItems && Weights[E] > 0; ++GivenUp)
				{
					World Got = Next;
					if (Hold(Got, GivenUp) && R.Give(Got, Me, R.Boxes[std::size_t(Box)].Items[E], 1, Ignored) == Refusal::None)
					{
						Go(Got, {O, R.Boxes[std::size_t(Box)].Items[E], GivenUp, -1, Next.Round, Points(std::ceil(double(Price) * (Total / double(R.Source().Boxes[std::size_t(Box)].Entries[E].Weight)) - 1e-6))});
					}
				}
			}
		}
	}

	int Add(World W)
	{
		// The order of purchases matters, but only the order. What is held can be changed at any time.
		std::vector<std::uint32_t> Orders;
		for (const Holding& H : W.Buyers[0].Items)
		{
			Orders.push_back(H.Count > 0 ? H.Order : 0);
		}
		std::sort(Orders.begin(), Orders.end());
		std::string Key;
		const auto Put = [&Key](double Value) { Key.append(reinterpret_cast<const char*>(&Value), sizeof(Value)); };
		Put(W.Round);
		for (std::size_t V = 0; V < W.Variables.size(); ++V)
		{
			Put(W.Variables[V]);
			Put(W.VariableUntil[V] > 0);
		}
		for (const std::uint8_t bOpen : W.Open)
		{
			Put(bOpen);
		}
		for (const Holding& H : W.Buyers[0].Items)
		{
			Put(H.Count);
			Put(H.Level);
			Put(H.Count > 0 ? double(std::lower_bound(Orders.begin(), Orders.end(), H.Order) - Orders.begin()) : -1);
		}
		for (std::size_t O = 0; O < R.Offers.size(); ++O)
		{
			// The random economies only ask whether an unlimited offer was bought, not how often.
			const OfferDef& Def = R.Source().Offers[O];
			const bool bCounts = Def.LimitPerPlayer > 0 || Def.LimitPerTeam > 0 || Def.Stock > 0;
			W.Buyers[0].Bought[O] = W.TeamBought[O] = bCounts ? W.TeamBought[O] : std::min(W.TeamBought[O], 1);
			Put(W.TeamBought[O]);
			Put(Def.Stock > 0 ? W.Stock[O] : 0);
		}
		const auto [Found, bNew] = Known.try_emplace(Key, int(Worlds.size()));
		if (bNew)
		{
			Worlds.push_back(std::move(W));
		}
		return Found->second;
	}

	bool IsMet(const Expression& Goal, int N) const
	{
		const double Value = R.Evaluate(Goal, Worlds[std::size_t(N)], 0);
		return Value != 0 && !std::isnan(Value);
	}

	/** The lowest cost, or -1. */
	double Cheapest(const Expression& Goal) const
	{
		std::vector<double> Costs(Worlds.size(), INFINITY);
		std::priority_queue<std::pair<double, int>, std::vector<std::pair<double, int>>, std::greater<>> Queue;
		Costs[0] = 0;
		Queue.push({0, 0});
		while (!Queue.empty())
		{
			const auto [Cost, N] = Queue.top();
			Queue.pop();
			if (Cost > Costs[std::size_t(N)])
			{
				continue;
			}
			if (IsMet(Goal, N))
			{
				return Cost;
			}
			for (const Edge& E : Edges[std::size_t(N)])
			{
				if (Cost + double(E.Step.Cost) < Costs[std::size_t(E.To)])
				{
					Costs[std::size_t(E.To)] = Cost + double(E.Step.Cost);
					Queue.push({Costs[std::size_t(E.To)], E.To});
				}
			}
		}
		return -1;
	}

	/** Marks every world that comes before the goal and leaves no way to it. None when the start has no way either. */
	std::vector<std::uint8_t> Traps(const Expression& Goal) const
	{
		std::vector<std::vector<int>> Before(Worlds.size());
		std::vector<std::uint8_t> bGood(Worlds.size()), bStuck(Worlds.size());
		std::vector<int> Waiting = {0}, Good;
		bStuck[0] = 1;
		while (!Waiting.empty())
		{
			const int N = Waiting.back();
			Waiting.pop_back();
			if (IsMet(Goal, N))
			{
				Good.push_back(N);
				continue;
			}
			for (const Edge& E : Edges[std::size_t(N)])
			{
				Before[std::size_t(E.To)].push_back(N);
				if (!bStuck[std::size_t(E.To)])
				{
					bStuck[std::size_t(E.To)] = 1;
					Waiting.push_back(E.To);
				}
			}
		}
		while (!Good.empty())
		{
			const int N = Good.back();
			Good.pop_back();
			if (!bGood[std::size_t(N)])
			{
				bGood[std::size_t(N)] = 1;
				bStuck[std::size_t(N)] = 0;
				Good.insert(Good.end(), Before[std::size_t(N)].begin(), Before[std::size_t(N)].end());
			}
		}
		return bGood[0] ? bStuck : std::vector<std::uint8_t>(Worlds.size());
	}

	/** Every world in which the steps of the planner can end. A step leaves open what makes no difference to the goal. */
	std::vector<int> Follow(const std::vector<PlanStep>& Steps) const
	{
		std::vector<int> At = {0};
		for (std::size_t Step = 0; Step < Steps.size(); ++Step)
		{
			PlanStep S = Steps[Step];
			std::vector<int> Next;
			if (S.Offer < 0 && S.Ends < 0 && !At.empty() && Worlds[std::size_t(At[0])].Round + 1 < S.Round)
			{
				S.Round = Worlds[std::size_t(At[0])].Round + 1; // one round at a time
				--Step;
			}
			for (const int N : At)
			{
				for (const Edge& E : Edges[std::size_t(N)])
				{
					if (E.Step.Offer == S.Offer && E.Step.BoxItem == S.BoxItem && E.Step.Ends == S.Ends && E.Step.Cost == S.Cost && E.Step.Round == S.Round && (S.Held < 0 || E.Step.Held == S.Held))
					{
						Next.push_back(E.To);
					}
				}
			}
			std::sort(Next.begin(), Next.end());
			Next.erase(std::unique(Next.begin(), Next.end()), Next.end());
			At = std::move(Next);
		}
		return At;
	}

	const Rules& R;
	std::vector<World> Worlds;
	std::vector<std::vector<Edge>> Edges;
	std::unordered_map<std::string, int> Known;
	Events Ignored;
	bool bTooLarge = false;
};

template <std::size_t N> std::string Any(Random& Dice, const char* const (&Texts)[N]) { return Texts[Dice.Below(N)]; }

/** Small economies in which everything can depend on everything. */
Definition Small(Random& Dice)
{
	static const char* const Things[] = {"key", "gem", "gun", "bow", "charm"};
	static const char* const Doors[] = {"d0", "d1", "d2"};
	static const char* const Conditions[] = {"owned(key)", "!owned(gem)", "open(d0)", "!open(d1)", "v > 1", "v == 0", "round >= 2", "round % 2 == 1",
		"level(gun) > 1", "bought(o1) > 0", "bought(o2) == 0", "held_level > 1", "stat(room) > 1", "reachable(z2) || owned(gun)", "u", "!u && owned(bow)"};
	static const char* const Prices[] = {"100", "250", "round * 50", "300 / round", "owned(key) ? 50 : 400", "500 - 200 * v", "v * 100", "held_level * 100",
		"level(gun) * 70", "1 / (round - 1)", "open(d0) ? 100 : 600", "bought(o1) ? 900 : 90", "u ? 10 : 500", "120000 - 60000 * v"};
	Definition D;
	D.Settings.MostPoints = 100'000;
	D.Variables = {{"v", double(Dice.Below(2)), -1, 3}, {"u", 0, 0, 1}};
	D.Zones = {{"z0", true}, {"z1", false}, {"z2", false}};
	D.Doors = {{"d0", "z0", "z1", Dice.Below(4) == 0, false}, {"d1", "z1", "z2", false, false}, {"d2", "z0", "z2", Dice.Below(2) == 0, false}};
	D.Stats = {{"room", 1, 0, 3}};
	SlotDef& Hands = Slot(D, "hands", 1 + int(Dice.Below(2)), Dice.Below(2) == 0);
	Hands.PlacesStat = Dice.Below(3) == 0 ? "room" : "";
	for (const char* Name : Things)
	{
		ItemDef& I = Item(D, Name, Dice.Below(3) ? "hands" : "", 1 + int(Dice.Below(2)));
		I.HighestLevel = 1 + int(Dice.Below(3));
		I.bRefill = Dice.Below(3) == 0;
	}
	D.Items[Dice.Below(4)].StartCount = Dice.Below(3) == 0;
	D.Items[4].Slot = "";
	D.Items[4].Modifiers = {{"room", Stacking::Add, Dice.Below(4) == 0 ? -1.0 : 1.0, 0, ""}};
	const std::uint64_t Offers = 4 + Dice.Below(4);
	for (std::uint64_t N = 0; N < Offers; ++N)
	{
		std::vector<EffectDef> Effects;
		for (std::uint64_t E = 1 + Dice.Below(2); E > 0; --E)
		{
			switch (Dice.Below(9))
			{
			case 0:
			case 1: Effects.push_back(Give(Any(Dice, Things))); break;
			case 2: Effects.push_back(Take(Any(Dice, Things))); break;
			case 3:
			case 4: Effects.push_back(Open(Any(Dice, Doors))); break;
			case 5: Effects.push_back(Set("v", double(Dice.Below(3)), Dice.Below(3) == 0 ? 10 : 0)); break;
			case 6: Effects.push_back(Add("v", Dice.Below(2) ? 1 : -1)); break;
			case 7: Effects.push_back(Upgrade(Dice.Below(2) ? "hands" : "")); break;
			case 8: Effects.push_back(Set("u", double(Dice.Below(2)), Dice.Below(2) ? 10 : 0)); break;
			}
		}
		OfferDef& O = Offer(D, "o" + std::to_string(N), Any(Dice, Prices), Effects);
		O.Condition = Dice.Below(2) ? Any(Dice, Conditions) : "";
		O.Zones = Dice.Below(3) == 0 ? std::vector<std::string>{"z" + std::to_string(Dice.Below(3))} : std::vector<std::string>();
		O.LimitPerPlayer = Dice.Below(2) ? 1 + int(Dice.Below(2)) : 0;
		O.Stock = Dice.Below(5) == 0 ? 1 + int(Dice.Below(2)) : 0;
		O.bRestockEachRound = O.Stock > 0 && Dice.Below(2) == 0;
	}
	if (Dice.Below(3) == 0)
	{
		BoxDef Box;
		Box.Id = "box";
		Box.Entries = {{"gun", 3, "", false}, {"gem", 2, "round >= 2", false}, {"bow", 1, "", true}};
		D.Boxes.push_back(Box);
		Offer(D, "roll", "100", {RollBox("box")});
	}
	return D;
}
}

namespace
{
void Print(const Definition& D)
{
	for (const DoorDef& X : D.Doors) { std::printf("  door %s %s-%s%s\n", X.Id.c_str(), X.From.c_str(), X.To.c_str(), X.bOpen ? " open" : ""); }
	std::printf("  v starts at %g, hands %d%s%s\n", D.Variables[0].Start, D.Slots[0].Places, D.Slots[0].bReplace ? " replace" : "", D.Slots[0].PlacesStat.empty() ? "" : " from room");
	for (const ItemDef& I : D.Items)
	{
		std::printf("  item %s '%s' most %d levels %d%s%s", I.Id.c_str(), I.Slot.c_str(), I.MostPerPlayer, I.HighestLevel, I.bRefill ? " refill" : "", I.StartCount ? " start" : "");
		std::printf("%s\n", I.Modifiers.empty() ? "" : I.Modifiers[0].Value > 0 ? " room+1" : " room-1");
	}
	for (const OfferDef& O : D.Offers)
	{
		std::printf("  offer %s: %s | %s | %s | limit %d stock %d%s |", O.Id.c_str(), O.Price.c_str(), O.Condition.c_str(), O.Zones.empty() ? "" : O.Zones[0].c_str(), O.LimitPerPlayer, O.Stock, O.bRestockEachRound ? " each round" : "");
		for (const EffectDef& E : O.Effects)
		{
			static const char* const Kinds[] = {"give", "team", "take", "upgrade", "open", "set", "add", "roll"};
			std::printf(" %s %s %g %g;", Kinds[int(E.Kind)], E.Target.c_str(), E.Amount, E.Seconds);
		}
		std::printf("\n");
	}
}
}

TEST(ThePlannerAgreesWithTryingEverything)
{
	static const char* const Goals[] = {"reachable(z2)", "reachable(z1) && owned(key)", "owned(gun) && owned(gem)", "owned(gun) && !owned(key)", "level(gun) >= 2", "reachable(z1)", "owned(key)", "owned(bow)", "open(d1)", "team_bought(o1) > 0", "v >= 1", "u",
		"v >= 2", "u && owned(bow)", "team_bought(o3) > 0", "bought(o2) && bought(o1)", "open(d1) && !open(d0)", "owned(charm) && owned(gun) && owned(bow)", "round >= 3 && v == 0"};
	Random Dice{99};
	int Asked = 0, TooLarge = 0, Impossible = 0, Trapped = 0, UnknownRoutes = 0, UnknownTraps = 0, NotCheapest = 0;
	std::size_t Worlds = 0;
	for (int N = 0; N < 25 * Heavy; ++N)
	{
		const Definition D = Small(Dice);
		Rules R;
		std::vector<std::string> Problems;
		REQUIRE(R.Compile(D, Problems));
		BruteForce Truth(R, 3, 1500);
		if (Truth.bTooLarge)
		{
			++TooLarge;
			continue;
		}
		Worlds += Truth.Worlds.size();
		PlannerSettings Settings;
		Settings.LastRound = 3;
		Planner Fast(R, Settings);
		Settings.bUseShortcuts = false;
		Planner Plain(R, Settings);
		for (int G = 0; G < 8; ++G)
		{
			const std::string Text = Any(Dice, Goals);
			Expression Goal;
			std::string Problem;
			REQUIRE(R.CompileFormula(Text, Goal, Problem));
			const double Cost = Truth.Cheapest(Goal);
			if (Cost < 0 && Dice.Below(4) > 0)
			{
				continue; // most goals of such small economies are impossible, which soon proves little
			}
			++Asked;
			const std::vector<std::uint8_t> Traps = Truth.Traps(Goal);
			const bool bTrap = std::find(Traps.begin(), Traps.end(), 1) != Traps.end();
			Impossible += Cost < 0;
			Trapped += bTrap;

			const Route Found = Fast.FindRoute(Goal);
			bool bWrong = Found.Possible == Verdict::Unknown ? false : (Found.Possible == Verdict::Yes) != (Cost >= 0);
			UnknownRoutes += Found.Possible == Verdict::Unknown;
			if (Found.Possible == Verdict::Yes && !bWrong)
			{
				const std::vector<int> Ends = Truth.Follow(Found.Steps);
				Points Paid = 0;
				for (const PlanStep& S : Found.Steps)
				{
					Paid += S.Cost;
				}
				bWrong = std::none_of(Ends.begin(), Ends.end(), [&](int End) { return Truth.IsMet(Goal, End); }) || Paid != Found.Cost ||
					double(Found.Cost) < Cost || double(Found.AtLeast) > Cost || (Found.bCheapest && double(Found.Cost) != Cost);
				NotCheapest += !Found.bCheapest;
			}
			for (Planner* Each : {&Fast, &Plain})
			{
				const Trap Answer = Each->FindTrap(Goal);
				UnknownTraps += Answer.Exists == Verdict::Unknown;
				bWrong |= Answer.Exists != Verdict::Unknown && (Answer.Exists == Verdict::Yes) != bTrap;
				if (Answer.Exists == Verdict::Yes)
				{
					const std::vector<int> Ends = Truth.Follow(Answer.Steps);
					bWrong |= std::none_of(Ends.begin(), Ends.end(), [&](int End) { return Traps[std::size_t(End)] != 0; });
				}
			}
			if (bWrong)
			{
				Print(D);
				coretest::Fail(__FILE__, __LINE__, "economy " + std::to_string(N) + ", goal " + Text + ": really costs " + std::to_string(Cost) + (bTrap ? " with" : " without") +
					" a trap, found " + std::to_string(int(Found.Possible)) + " " + std::to_string(Found.Cost) + " by " + ToText(R, Found.Steps) + "; traps " +
					std::to_string(int(Fast.FindTrap(Goal).Exists)) + std::to_string(int(Plain.FindTrap(Goal).Exists)) + " by " + ToText(R, Fast.FindTrap(Goal).Steps) + " or " + ToText(R, Plain.FindTrap(Goal).Steps));
			}
		}
	}
	std::printf("%d questions about %zu worlds (%d economies were too large to try everything): %d impossible, %d with a trap; undecided: %d routes, %d of %d traps; %d routes not proven cheapest\n", Asked, Worlds,
		TooLarge, Impossible, Trapped, UnknownRoutes, UnknownTraps, 2 * Asked, NotCheapest);
	EXPECT(Impossible > Asked / 20 && Trapped > Asked / 20);
	EXPECT(UnknownRoutes < Asked / 20 && UnknownTraps < 2 * Asked / 10);
}

namespace
{
struct Checked
{
	explicit Checked(const Definition& D, const std::vector<std::string>& Goals = {}, PlannerSettings Settings = {})
	{
		std::vector<std::string> Problems;
		EXPECT(R.Compile(D, Problems));
		Findings = CheckMap(R, Settings, Goals, Problems);
		EXPECT(Problems.empty());
	}
	/** The steps that make a goal impossible, "never", or nothing when the goal is safe. */
	std::string On(const std::string& Goal) const
	{
		for (const MapFinding& F : Findings)
		{
			if (F.Goal == Goal)
			{
				return !F.bProven ? "not proven" : F.bNever ? "never" : ToText(R, F.Steps);
			}
		}
		return "";
	}
	Rules R;
	std::vector<MapFinding> Findings;
};
}

TEST(PlantedSoftLocksAreFound)
{
	// A key that the wrong door can use up.
	Definition D;
	D.Zones = {{"start", true}, {"shed", false}, {"lab", false}};
	Offer(D, "buy_key", "500", {Give("key")}).LimitPerTeam = 1;
	D.Doors = {{"shed_door", "start", "shed", false, false}, {"lab_door", "start", "lab", false, false}};
	Offer(D, "shed_door", "0", {Take("key"), Open("shed_door")});
	Offer(D, "lab_door", "0", {Take("key"), Open("lab_door")});
	const Checked Keys(D);
	EXPECT_EQ(Keys.Findings.size(), std::size_t(2));
	EXPECT_EQ(Keys.On("reachable('lab')"), "buy_key (500), shed_door (0)");
	EXPECT_EQ(Keys.On("reachable('shed')"), "buy_key (500), lab_door (0)");
	D.Offers[0].LimitPerTeam = 0;
	EXPECT(Checked(D).Findings.empty());

	// Four perk places, filled before the perk that opens the way.
	Definition Perks = Classic();
	Perks.Zones.push_back({"roof", false});
	Perks.Doors.push_back({"ladder", "lab", "roof", false, false});
	Offer(Perks, "ladder", "1000", {Open("ladder")}).Condition = "owned(revive)";
	const std::string Way = Checked(Perks).On("reachable('roof')");
	EXPECT(Way.find("perk_health") != std::string::npos && Way.find("perk_carry") != std::string::npos);
	EXPECT_EQ(Way.find("perk_revive"), std::string::npos);
	std::printf("roof is lost by: %s\n", Way.c_str());

	// Power behind the door that needs power, a price nobody can have, and a perk nobody sells.
	Definition Broken = Classic();
	Broken.Settings.MostPoints = 5000;
	Broken.Zones.push_back({"attic", false});
	for (OfferDef& O : Broken.Offers)
	{
		O.Condition = O.Id == "door_power" ? "power" : O.Condition;
		O.Price = O.Id == "door_stairs" ? "6000 + round" : O.Price;
	}
	const Checked Nowhere(Broken, {"owned(arc_gun) && power"});
	for (const char* Goal : {"reachable('power_room')", "reachable('cellar')", "reachable('lab')", "reachable('attic')", "team_bought('power_switch') > 0",
		"team_bought('perk_health') > 0", "team_bought('door_stairs') > 0", "owned(arc_gun) && power"})
	{
		EXPECT_EQ(Nowhere.On(Goal), "never");
	}
	EXPECT_EQ(Nowhere.On("reachable('upstairs')"), ""); // the long way round through the garage

	// Only sold in the first rounds.
	Definition Late;
	Late.Zones = {{"start", true}, {"end", false}};
	Door(Late, "exit", "start", "end", "100");
	Late.Offers[0].Condition = "round < 5";
	EXPECT_EQ(Checked(Late).On("reachable('end')"), "round 5");

	// A search that is too short says so.
	PlannerSettings Short;
	Short.MostStates = 3;
	EXPECT_EQ(Checked(Perks, {}, Short).On("reachable('roof')"), "not proven");
}

TEST(TheCheapestRouteIsFound)
{
	Definition D = Classic();
	Offer(D, "discount", "300", {Set("sale", 1)});
	D.Variables.push_back(Variable("sale"));
	for (OfferDef& O : D.Offers)
	{
		O.Price = O.Id == "door_cellar" || O.Id == "door_lab" ? "sale ? 750 : 3000" : O.Id == "door_yard" ? "max(200, 1000 - 200 * round)" : O.Price;
	}
	Rules R;
	std::vector<std::string> Problems;
	REQUIRE(R.Compile(D, Problems));
	PlannerSettings Settings;
	Settings.FirstRound = 2;
	Planner P(R, Settings);
	const auto Ask = [&](const char* Text)
	{
		Expression Goal;
		std::string Problem;
		EXPECT(R.CompileFormula(Text, Goal, Problem));
		return P.FindRoute(Goal);
	};
	const Route Lab = Ask("reachable(lab) && round < 4");
	EXPECT(Lab.Possible == Verdict::Yes && Lab.bCheapest);
	// The yard at round 3 costs 400, then garage, power room, cellar and lab, with the discount bought first.
	EXPECT_EQ(Lab.Cost, 400 + 1000 + 1250 + 300 + 750 + 750);
	const Route Gun = Ask("owned(ray_gun)");
	EXPECT(Gun.Possible == Verdict::Yes && Gun.bNeedsLuck && Gun.bCheapest);
	EXPECT_EQ(Gun.Cost, 750 + Points(std::ceil(950 * 109 / 3.0))); // behind the first door, 3 of 109 rolls
	const Route Top = Ask("level(rifle) >= 3 && owned(health) && owned(carry)");
	EXPECT(Top.Possible == Verdict::Yes && Top.bCheapest);
	EXPECT_EQ(Top.Cost, 200 + 1000 + 1250 + 2500 + 300 + 750 + 4000 + 1250 + 750 + 1800 + 5000 + 15'000);
	std::printf("lab: %s\ntop: %s (%zu states)\n", ToText(R, Lab.Steps).c_str(), ToText(R, Top.Steps).c_str(), Top.States);
	EXPECT(Ask("owned(health) && !power").Possible == Verdict::No);
}

/** Each of these once gave a wrong answer in a long comparison with trying everything. */
TEST(SubtleSoftLocksAreFound)
{
	const auto Ask = [](const Definition& D, const char* Text)
	{
		Rules R;
		std::vector<std::string> Problems;
		EXPECT(R.Compile(D, Problems));
		Expression Goal;
		std::string Problem;
		EXPECT(R.CompileFormula(Text, Goal, Problem));
		Planner P(R, {});
		const Route Found = P.FindRoute(Goal);
		const Trap Stuck = P.FindTrap(Goal);
		return (Found.Possible == Verdict::Yes ? ToText(R, Found.Steps) : Found.Possible == Verdict::No ? "never" : "unknown") + " | " +
			(Stuck.Exists == Verdict::Yes ? ToText(R, Stuck.Steps) : Stuck.Exists == Verdict::No ? "safe" : "unknown");
	};
	// The only upgrade can be wasted on another weapon.
	Definition Upgrades;
	Item(Upgrades, "gun").HighestLevel = 2;
	Item(Upgrades, "bow").HighestLevel = 2;
	Offer(Upgrades, "guns", "10", {Give("gun")});
	Offer(Upgrades, "bows", "10", {Give("bow")});
	Offer(Upgrades, "forge", "100", {Upgrade("")}).LimitPerTeam = 1;
	EXPECT_EQ(Ask(Upgrades, "level(gun) > 1"), "guns (10), forge holding gun (100) | bows (10), forge holding bow (100)");

	// Something permanent is undone by something that only lasts for a while.
	Definition Timed;
	Offer(Timed, "flood", "0", {Set("water", 1), Give("boat")});
	Offer(Timed, "pump", "50", {Set("water", 1, 10)});
	Offer(Timed, "cave", "0", {Give("gem")}).Condition = "!water && owned(boat)";
	EXPECT_EQ(Ask(Timed, "owned(gem)"), "flood (0), pump (50), wait for water, cave (0) | safe");

	// Bought by itself, or lost to a bundle that gives the same.
	Definition Bundle;
	Offer(Bundle, "alone", "50", {Give("boots")});
	Offer(Bundle, "bundle", "60", {Give("boots"), Give("hat")});
	EXPECT_EQ(Ask(Bundle, "bought(alone) > 0"), "alone (50) | bundle (60)");

	// An offer that upgrades what it gives.
	Definition Both;
	Item(Both, "gun", "hands").HighestLevel = 2;
	Slot(Both, "hands", 1, true);
	Offer(Both, "deluxe", "700", {Give("gun"), Upgrade("hands")});
	EXPECT_EQ(Ask(Both, "level(gun) > 1"), "deluxe (700) | safe");

	// Cheaper before the weapon is there, which another offer needs.
	Definition Early;
	Item(Early, "gun", "", 2).bRefill = true;
	Offer(Early, "gate", "level(gun) * 70", {Open("gate")});
	Offer(Early, "kit", "500", {Give("charm"), Give("gun")});
	Offer(Early, "ritual", "100", {Take("charm"), Set("done", 1)}).Condition = "open(gate)";
	EXPECT_EQ(Ask(Early, "done"), "gate (0), kit (500), ritual (100) | safe");

	// A discount that goes too far makes the price unusable, until it is partly undone.
	Definition Discount;
	Discount.Variables = {Variable("sale")};
	Offer(Discount, "sale", "10", {Add("sale", 3)}).LimitPerTeam = 1;
	Offer(Discount, "less", "10", {Add("sale", -1)});
	Offer(Discount, "crown", "20000 - 10000 * sale", {Give("crown")});
	EXPECT_EQ(Ask(Discount, "owned(crown)"), "sale (10), less (10), crown (0) | safe");

	// The item from the start is in the way, and is given up for the new one.
	Definition Starts;
	Starts.Stats = {{"room", 1, 0, 3}};
	Slot(Starts, "hands", 1, true).PlacesStat = "room";
	Item(Starts, "knife", "hands").StartCount = 1;
	Item(Starts, "gun", "hands").HighestLevel = 2;
	Item(Starts, "belt").HighestLevel = 2;
	Starts.Items[2].Modifiers = {{"room", Stacking::Add, 1, 0, ""}};
	Offer(Starts, "guns", "600", {Give("gun")});
	Offer(Starts, "forge", "100", {Upgrade("")});
	EXPECT_EQ(Ask(Starts, "level(gun) > 1"), "guns holding knife (600), forge holding gun (100) | safe");

	// Two keys, one sold in each round, for ever.
	Definition Slow;
	Item(Slow, "key", "", 2);
	OfferDef& Shop = Offer(Slow, "shop", "10", {Give("key")});
	Shop.Stock = 1;
	Shop.bRestockEachRound = true;
	Offer(Slow, "safe", "0", {Take("key", 2), Give("gold")});
	EXPECT_EQ(Ask(Slow, "owned(gold)"), "shop (10), round 2, shop (10), safe (0) | safe");
}

TEST(LargeMapsAreCheckedQuickly)
{
	auto Began = std::chrono::steady_clock::now();
	EXPECT(Checked(Classic()).Findings.empty());
	std::printf("the example arena: %.0f ms\n", Milliseconds(Began));

	// A grid of zones with many ways to each, where every tenth door needs power.
	Definition D = Classic();
	const int Side = Heavy == 10 ? 7 : 4;
	const auto Name = [](int X, int Y) { return "x" + std::to_string(X) + "y" + std::to_string(Y); };
	for (int X = 0; X < Side; ++X)
	{
		for (int Y = 0; Y < Side; ++Y)
		{
			const std::string From = X + Y == 0 ? std::string("spawn") : Name(X, Y);
			for (int Way = 0; Way < 2; ++Way)
			{
				if ((Way == 0 ? X : Y) + 1 < Side)
				{
					const std::string To = Way == 0 ? Name(X + 1, Y) : Name(X, Y + 1);
					Door(D, "door_" + To + (Way == 0 ? "h" : "v"), From, To, std::to_string(500 + 250 * ((X * 7 + Y * 3 + Way) % 5)));
					D.Offers.back().Condition = (X + Y) % 10 == 5 ? "power" : "";
				}
			}
		}
	}
	Began = std::chrono::steady_clock::now();
	const Checked Grid(D);
	EXPECT(Grid.Findings.empty());
	std::printf("a map of %zu zones, %zu doors and %zu offers: %.0f ms, %zu findings\n", Grid.R.Source().Zones.size(), Grid.R.Doors.size(), Grid.R.Offers.size(), Milliseconds(Began), Grid.Findings.size());
}
