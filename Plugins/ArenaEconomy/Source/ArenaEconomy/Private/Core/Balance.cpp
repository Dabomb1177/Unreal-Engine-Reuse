#include "Core/Balance.h"

#include "Core/Economy.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace reuse::arenaeconomy
{
namespace
{
constexpr std::int32_t ShoppingTrips = 4; // in each round

double PowerOf(const Rules& R, const Buyer& B)
{
	double Sum = 0;
	for (std::size_t N = 0; N < B.Items.size(); ++N)
	{
		Sum += R.Source().Items[N].Power * B.Items[N].Count * B.Items[N].Level;
	}
	return Sum;
}

/** The slot of the only item an offer gives, or -1. Only offers for the same slot compete. */
std::int32_t SlotOf(const Rules& R, std::int32_t Offer)
{
	const std::vector<Rules::Effect>& Effects = R.Offers[std::size_t(Offer)].Effects;
	return Effects.size() == 1 && Effects[0].Kind == EffectKind::GiveItem ? R.Items[std::size_t(Effects[0].Target)].Slot : -1;
}

/** What a purchase adds to the buyer's power, on average when a box decides. */
double GainOf(const Rules& R, World W, std::int32_t Who, std::int32_t Offer)
{
	Events Ignored;
	const Rules::Offer& O = R.Offers[std::size_t(Offer)];
	const double Before = PowerOf(R, W.Buyers[std::size_t(Who)]);
	if (R.Apply(W, {&Who, 1}, Offer, 0, Ignored) != Refusal::None)
	{
		return 0;
	}
	if (O.Box < 0)
	{
		return PowerOf(R, W.Buyers[std::size_t(Who)]) - Before;
	}
	std::vector<std::uint64_t> Weights;
	const std::uint64_t Total = R.BoxWeights(W, Who, O.Box, 0, Weights);
	double Sum = 0;
	for (std::size_t N = 0; N < Weights.size(); ++N)
	{
		if (Weights[N] > 0)
		{
			World Got = W;
			R.Give(Got, Who, R.Boxes[std::size_t(O.Box)].Items[N], 1, Ignored);
			Sum += (PowerOf(R, Got.Buyers[std::size_t(Who)]) - Before) * double(Weights[N]) / double(Total);
		}
	}
	return Sum;
}

/** One match with everyone following the same strategy. */
class Match
{
public:
	Match(const Definition& Def, const BalanceSettings& InSettings, const Strategy& InPlan, const std::vector<std::vector<std::int32_t>>& InRoutes, std::uint64_t Seed)
		: Settings(InSettings), Plan(InPlan), Routes(InRoutes), E(Seed)
	{
		std::vector<std::string> Problems; // the caller compiled the same definition before
		E.Configure(Def, Problems);
		Dice.State = Seed ^ 0x5EED;
		std::string Problem;
		E.GetRules().CompileFormula(Settings.EnemiesPerRound, Enemies, Problem);
		for (std::size_t N = 0; N < Settings.Players.size(); ++N)
		{
			E.AddPlayer("player " + std::to_string(N), 0);
		}
		const std::vector<EarnDef>& Earnings = E.GetRules().Source().Earnings;
		const auto Manual = std::find_if(Earnings.begin(), Earnings.end(), [](const EarnDef& D) { return D.When == Trigger::Manual; });
		Repair = Manual == Earnings.end() ? -1 : std::int32_t(Manual - Earnings.begin());
		Skip.resize(E.GetRules().Offers.size());
		for (const std::string& Name : Plan.Wants)
		{
			Wants.push_back(E.GetRules().Find(Reading::Bought, Name));
		}
	}

	void Run(BalanceReport::Played& Sum)
	{
		const std::int32_t People = std::int32_t(Settings.Players.size());
		const std::size_t Offers = E.GetRules().Offers.size();
		std::vector<std::uint8_t> bSeen(Offers, 0);
		for (std::int32_t Round = 1; Round <= Settings.Rounds; ++Round)
		{
			E.StartRound(Round, Now);
			std::fill(Skip.begin(), Skip.end(), std::uint8_t(0));
			Income = 0;
			const double Count = E.GetRules().Evaluate(Enemies, E.GetState(), 0);
			const std::int32_t Alive = std::isfinite(Count) ? std::int32_t(std::clamp(Count, 0.0, 5000.0)) : 0;
			for (std::int32_t Trip = 0; Trip < ShoppingTrips; ++Trip)
			{
				const std::int32_t Spawned = Alive * (Trip + 1) / ShoppingTrips - Alive * Trip / ShoppingTrips;
				for (std::int32_t N = 0; N < Spawned; ++N)
				{
					Now += Settings.SecondsPerRound / Alive;
					Fight();
				}
				for (std::int32_t Who = 0; Who < People; ++Who)
				{
					const double Repairs = Settings.Players[std::size_t(Who)].RepairsPerRound;
					for (std::int32_t N = 0; Repair >= 0 && N < std::int32_t(Repairs * (Trip + 1) / ShoppingTrips) - std::int32_t(Repairs * Trip / ShoppingTrips); ++N)
					{
						Income += double(E.Earn(Who, Repair, 0, Now));
						Now += E.GetRules().Source().Earnings[std::size_t(Repair)].MinSeconds;
					}
					Shop(Who);
				}
			}
			double Unspent = 0, Power = 0;
			for (std::int32_t Who = 0; Who < People; ++Who)
			{
				Unspent += double(E.GetLedger().Balance(Who));
				Power += PowerOf(E.GetRules(), E.GetBuyer(Who));
			}
			const std::size_t Index = std::size_t(Round) - 1;
			Sum.Income[Index] += Income / People;
			Sum.Unspent[Index] += Unspent / People;
			Sum.Power[Index] += Power / People;
			for (std::size_t N = 0; N < Offers; ++N)
			{
				if (!bSeen[N] && E.GetState().TeamBought[N] > 0)
				{
					bSeen[N] = 1;
					Sum.BoughtShare[N] += 1;
					Sum.BoughtRound[N] += Round;
				}
			}
			E.TakeEvents(Ignored);
		}
	}

private:
	bool Happens(double Chance) { return double(Dice.Below(1'000'000)) < Chance * 1e6; }

	/** One enemy, from the first hit to the kill. */
	void Fight()
	{
		double Shares = 0;
		for (const PlayerModel& P : Settings.Players)
		{
			Shares += std::max(P.KillShare, 0.0);
		}
		std::size_t Killer = 0;
		for (double Drawn = double(Dice.Below(1'000'000)) * 1e-6 * Shares; Killer + 1 < Settings.Players.size(); ++Killer)
		{
			Drawn -= std::max(Settings.Players[Killer].KillShare, 0.0);
			if (Drawn < 0)
			{
				break;
			}
		}
		const PlayerModel& Model = Settings.Players[Killer];
		const std::int32_t Hits = std::max(std::int32_t(std::clamp(Model.HitsPerKill, 1.0, 1000.0) + double(Dice.Below(1000)) * 1e-3), 1);
		++Target;
		for (std::size_t Who = 0; Who < Settings.Players.size(); ++Who)
		{
			const bool bHelps = Who != Killer && Happens(Settings.Players[Who].HelpShare);
			const std::int32_t Mine = Who == Killer ? Hits : bHelps ? std::max(Hits / 3, 1) : 0;
			for (std::int32_t N = 0; N < Mine; ++N)
			{
				Income += double(E.ReportHit(std::int32_t(Who), Target, 1, Happens(Settings.Players[Who].HeadshotShare) ? "headshot" : "", Now));
			}
		}
		const Points Before = Total();
		E.ReportKill(std::int32_t(Killer), Target, Happens(Model.HeadshotShare) ? "headshot" : "", Now);
		Income += double(Total() - Before);
	}

	Points Total() const { return E.GetLedger().Created() - E.GetLedger().Destroyed(); }

	/** The next purchase on the way to an offer, and what everything on that way still costs. */
	std::int32_t NextTowards(std::int32_t Who, std::int32_t Offer, double& Cost) const
	{
		std::int32_t Next = -1;
		Cost = 0;
		for (const std::int32_t Step : Routes[std::size_t(Offer)])
		{
			if (Step != Offer && E.GetState().TeamBought[std::size_t(Step)] > 0)
			{
				continue;
			}
			Next = Next < 0 ? Step : Next;
			Cost += double(std::max<Points>(E.GetRules().Price(E.GetState(), Who, Step), 0));
		}
		return Next;
	}

	std::int32_t Choose(std::int32_t Who) const
	{
		std::int32_t Best = -1;
		double BestScore = 0;
		for (std::int32_t N = 0; N < std::int32_t(Routes.size()); ++N)
		{
			double Cost = 0;
			if (Skip[std::size_t(N)] || Routes[std::size_t(N)].empty() || Plan.How == Habit::SaveUp ||
				(Plan.How == Habit::Box && E.GetRules().Offers[std::size_t(N)].Box < 0) || NextTowards(Who, N, Cost) < 0)
			{
				continue;
			}
			double Score = 0;
			if (Plan.How == Habit::InOrder)
			{
				const auto Place = std::find(Wants.begin(), Wants.end(), N);
				Score = Place == Wants.end() || E.GetBuyer(Who).Bought[std::size_t(N)] > 0 ? 0 : 1 / (1 + double(Place - Wants.begin()));
			}
			else if (const double Gain = GainOf(E.GetRules(), E.GetState(), Who, N); Gain > 0)
			{
				Score = Plan.How == Habit::Cheapest || Plan.How == Habit::Box ? 1 / (1 + Cost) :
					Plan.How == Habit::Strongest ? Gain + 1 / (2 + Cost) * 1e-3 : Gain / (1 + Cost);
			}
			if (Score > BestScore)
			{
				Best = N;
				BestScore = Score;
			}
		}
		return Best;
	}

	void Shop(std::int32_t Who)
	{
		for (std::int32_t Purchases = 0; Purchases < 50; ++Purchases)
		{
			const std::int32_t Wanted = Choose(Who);
			if (Wanted < 0)
			{
				return;
			}
			double Cost = 0;
			const std::int32_t Next = NextTowards(Who, Wanted, Cost);
			const Outcome Result = E.Purchase(Who, Next, 0, 0, Now);
			if (Result.Why == Refusal::NotEnoughPoints)
			{
				return;
			}
			if (Result.Why != Refusal::None)
			{
				Skip[std::size_t(Wanted)] = 1; // not now, perhaps next round
				continue;
			}
			if (const std::int32_t Box = E.GetRules().Offers[std::size_t(Next)].Box; Box >= 0)
			{
				const BoxDef& Def = E.GetRules().Source().Boxes[std::size_t(Box)];
				Now += Result.bBoxLeft ? Def.MoveSeconds : Def.SpinSeconds;
				E.PickUp(Who, Box, 0, Now);
			}
		}
	}

	const BalanceSettings& Settings;
	const Strategy& Plan;
	const std::vector<std::vector<std::int32_t>>& Routes;
	Economy E;
	Random Dice;
	Expression Enemies;
	std::vector<std::uint8_t> Skip;
	std::vector<std::int32_t> Wants;
	Events Ignored;
	std::int32_t Repair = -1;
	std::uint64_t Target = 0;
	double Now = 0;
	double Income = 0;
};

BalanceReport::Played Play(const Definition& Def, const BalanceSettings& Settings, const Strategy& Plan, const std::vector<std::vector<std::int32_t>>& Routes)
{
	BalanceReport::Played Result;
	Result.Name = Plan.Name;
	const std::size_t Rounds = std::size_t(Settings.Rounds);
	Result.Income.resize(Rounds);
	Result.Unspent.resize(Rounds);
	Result.Power.resize(Rounds);
	Result.BoughtShare.resize(Routes.size());
	Result.BoughtRound.resize(Routes.size());
	for (std::int32_t Run = 0; Run < Settings.Runs; ++Run)
	{
		Match(Def, Settings, Plan, Routes, Settings.Seed + std::uint64_t(Run) * 7919).Run(Result);
	}
	for (std::size_t N = 0; N < Routes.size(); ++N)
	{
		Result.BoughtRound[N] = Result.BoughtShare[N] > 0 ? Result.BoughtRound[N] / Result.BoughtShare[N] : 0;
		Result.BoughtShare[N] /= Settings.Runs;
	}
	for (std::vector<double>* Values : {&Result.Income, &Result.Unspent, &Result.Power})
	{
		std::for_each(Values->begin(), Values->end(), [&](double& Value) { Value /= Settings.Runs; });
	}
	return Result;
}

std::string Shown(const char* Format, double Value)
{
	char Text[64];
	std::snprintf(Text, sizeof(Text), Format, Value);
	return Text;
}
}

bool Simulate(const Definition& Def, const BalanceSettings& Settings, BalanceReport& Report, std::vector<std::string>& Problems)
{
	Report = {};
	Rules R;
	Expression Enemies;
	std::string Problem;
	if (!R.Compile(Def, Problems))
	{
		return false;
	}
	if (!R.CompileFormula(Settings.EnemiesPerRound, Enemies, Problem))
	{
		Problems.push_back("EnemiesPerRound: " + Problem);
		return false;
	}
	if (Settings.Rounds < 1 || Settings.Rounds > 1000 || Settings.Runs < 1 || Settings.Players.empty() || Settings.Players.size() > 64 ||
		!std::isfinite(Settings.SecondsPerRound) || Settings.SecondsPerRound <= 0)
	{
		Problems.push_back("the simulation needs 1 to 1000 rounds, at least one run and 1 to 64 players");
		return false;
	}
	for (const Strategy& S : Settings.Strategies)
	{
		for (const std::string& Name : S.Wants)
		{
			if (R.Find(Reading::Bought, Name) < 0)
			{
				Problems.push_back("strategy '" + S.Name + "' wants '" + Name + "', which is not an offer");
				return false;
			}
		}
	}

	const std::size_t NumOffers = R.Offers.size();
	const std::int32_t People = std::int32_t(Settings.Players.size());
	PlannerSettings Planning;
	Planning.Players = People;
	Planning.LastRound = Settings.Rounds;
	Planning.MostStates = 5000;
	Planner Routes(R, Planning);
	World Fresh = R.Start();
	Fresh.Players = People;
	Fresh.Buyers.push_back(R.NewBuyer());
	Fresh.Buyers[0].bActive = true;

	std::vector<std::vector<std::int32_t>> StepsTo(NumOffers);
	for (std::size_t N = 0; N < NumOffers; ++N)
	{
		const std::string& Id = R.Source().Offers[N].Id;
		Expression Goal;
		R.CompileFormula("team_bought('" + Id + "') > 0", Goal, Problem);
		const Route Found = Routes.FindRoute(Goal);
		BalanceReport::OfferLine Line;
		Line.Id = Id;
		Line.Reachable = Found.Possible;
		Line.RouteCost = Found.Cost;
		Line.bCheapest = Found.bCheapest;
		if (Found.Possible == Verdict::No)
		{
			Report.Findings.push_back("'" + Id + "' cannot be reached");
		}
		else if (Found.Possible == Verdict::Unknown)
		{
			Report.Findings.push_back(Found.Why == Doubt::LaterRounds ? "'" + Id + "' cannot be bought in " + std::to_string(Settings.Rounds) + " rounds" :
				Found.Why == Doubt::SeveralPlayers ? "'" + Id + "' cannot be reached by one player alone" : "it is not known whether '" + Id + "' can be reached: there are too many possibilities");
		}
		World Ready = Fresh;
		for (const PlanStep& S : Found.Steps)
		{
			if (S.Offer < 0)
			{
				continue;
			}
			StepsTo[N].push_back(S.Offer);
			Ready.Buyers[0].Held = S.Held >= 0 ? S.Held : Ready.Buyers[0].Held;
			if (S.Offer == std::int32_t(N))
			{
				Line.Power = GainOf(R, Ready, 0, S.Offer);
			}
			World Next = Ready;
			Events Ignored;
			const std::int32_t Me = 0;
			if (R.Apply(Next, {&Me, 1}, S.Offer, 0, Ignored) == Refusal::None)
			{
				Ready = std::move(Next);
			}
		}
		Report.Offers.push_back(std::move(Line));
	}

	const BalanceReport::Played Saving = Play(Def, Settings, {"save up", Habit::SaveUp, {}}, StepsTo);
	Report.Income = Saving.Income;
	for (const Strategy& S : Settings.Strategies)
	{
		Report.Strategies.push_back(Play(Def, Settings, S, StepsTo));
	}

	// What each offer and its way costs in every round, and how far the savings go.
	std::vector<std::vector<double>> CostIn(NumOffers, std::vector<double>(std::size_t(Settings.Rounds)));
	double Saved = double(R.Source().Settings.StartingPoints), FirstPrices = 0;
	for (std::int32_t Round = 1; Round <= Settings.Rounds; ++Round)
	{
		Fresh.Round = Round;
		Saved += Saving.Income[std::size_t(Round) - 1];
		double Prices = 0;
		for (std::size_t N = 0; N < NumOffers; ++N)
		{
			double& Cost = CostIn[N][std::size_t(Round) - 1];
			for (const std::int32_t Step : StepsTo[N])
			{
				Cost += double(std::max<Points>(R.Price(Fresh, 0, Step), 0));
			}
			BalanceReport::OfferLine& Line = Report.Offers[N];
			if (Line.Reachable == Verdict::Yes && Line.AffordableRound == 0 && Saved >= Cost)
			{
				Line.AffordableRound = Round;
			}
			Prices += double(std::max<Points>(R.Price(Fresh, 0, std::int32_t(N)), 0));
		}
		FirstPrices = Round == 1 ? Prices : FirstPrices;
		Report.PriceLevel.push_back(FirstPrices > 0 ? Prices / FirstPrices : 1);
	}

	for (std::size_t A = 0; A < NumOffers; ++A)
	{
		BalanceReport::OfferLine& Line = Report.Offers[A];
		for (std::size_t B = 0; B < NumOffers && Line.Power > 0 && Line.WorseThan.empty(); ++B)
		{
			const BalanceReport::OfferLine& Other = Report.Offers[B];
			const std::int32_t Slot = SlotOf(R, std::int32_t(A));
			bool bNeverDearer = A != B && Slot >= 0 && Slot == SlotOf(R, std::int32_t(B)) && Line.Reachable == Verdict::Yes && Other.Reachable == Verdict::Yes && Other.Power >= Line.Power;
			bool bBetter = Other.Power > Line.Power;
			for (std::size_t N = 0; N < CostIn[A].size() && bNeverDearer; ++N)
			{
				bNeverDearer = CostIn[B][N] <= CostIn[A][N];
				bBetter |= CostIn[B][N] < CostIn[A][N];
			}
			Line.WorseThan = bNeverDearer && bBetter ? Other.Id : "";
		}
		if (Line.Reachable == Verdict::Yes && Line.AffordableRound == 0)
		{
			Report.Findings.push_back("'" + Line.Id + "' is not affordable within " + std::to_string(Settings.Rounds) + " rounds");
		}
		if (!Line.WorseThan.empty())
		{
			Report.Findings.push_back("'" + Line.Id + "' is never the better buy: '" + Line.WorseThan + "' is at least as strong and never costs more");
		}
	}

	const auto Overall = [](const BalanceReport::Played& P)
	{
		double Sum = 0;
		for (const double Value : P.Power) { Sum += Value; }
		return Sum;
	};
	for (std::size_t A = 0; A < Report.Strategies.size() && Report.Strategies.size() > 1; ++A)
	{
		const BalanceReport::Played& Mine = Report.Strategies[A];
		bool bDominant = true;
		for (std::size_t B = 0; B < Report.Strategies.size() && bDominant; ++B)
		{
			const BalanceReport::Played& Other = Report.Strategies[B];
			bDominant = A == B || Overall(Mine) > 1.05 * Overall(Other);
			for (std::size_t N = 0; N < Mine.Power.size() && bDominant; ++N)
			{
				bDominant = Mine.Power[N] >= 0.99 * Other.Power[N];
			}
		}
		if (bDominant)
		{
			Report.Dominant = std::int32_t(A);
			Report.Findings.push_back("'" + Mine.Name + "' is the best way to spend in every round, so there is little to decide");
		}
	}
	const double Growth = Report.Income.front() > 0 ? Report.Income.back() / Report.Income.front() : 1;
	if (Growth > 3 * Report.PriceLevel.back())
	{
		Report.Findings.push_back("income grows " + Shown("%.1f", Growth) + " times and prices " + Shown("%.1f", Report.PriceLevel.back()) + " times by round " +
			std::to_string(Settings.Rounds) + ", so prices stop mattering");
	}
	for (const BalanceReport::Played& P : Report.Strategies)
	{
		if (P.Income.back() > 0 && P.Unspent.back() > 3 * P.Income.back())
		{
			Report.Findings.push_back("'" + P.Name + "' ends with " + Shown("%.1f", P.Unspent.back() / P.Income.back()) + " rounds of income and nothing to spend it on");
		}
	}
	return true;
}

std::string ToText(const BalanceReport& Report)
{
	std::string Text = "FINDINGS\n";
	for (const std::string& Finding : Report.Findings)
	{
		Text += "  " + Finding + "\n";
	}
	Text += Report.Findings.empty() ? "  none\n" : "";
	Text += "\nOFFERS (name, cost with everything needed first, first affordable round, power";
	for (const BalanceReport::Played& P : Report.Strategies)
	{
		Text += ", round bought by '" + P.Name + "'";
	}
	Text += ")\n";
	for (std::size_t N = 0; N < Report.Offers.size(); ++N)
	{
		const BalanceReport::OfferLine& Line = Report.Offers[N];
		Text += "  " + Line.Id + "\t" + (Line.Reachable != Verdict::Yes ? "?" : (Line.bCheapest ? "" : "at most ") + std::to_string(Line.RouteCost)) + "\t" +
			(Line.AffordableRound > 0 ? std::to_string(Line.AffordableRound) : Line.Reachable == Verdict::Unknown ? "?" : "never") + "\t" + Shown("%.1f", Line.Power);
		for (const BalanceReport::Played& P : Report.Strategies)
		{
			Text += "\t" + (P.BoughtShare[N] > 0 ? Shown("%.1f", P.BoughtRound[N]) : std::string("-"));
		}
		Text += "\n";
	}
	Text += "\nROUNDS (round, income, price level";
	for (const BalanceReport::Played& P : Report.Strategies)
	{
		Text += ", power and unspent of '" + P.Name + "'";
	}
	Text += ")\n";
	for (std::size_t N = 0; N < Report.Income.size(); ++N)
	{
		Text += "  " + std::to_string(N + 1) + "\t" + Shown("%.0f", Report.Income[N]) + "\t" + Shown("%.2f", Report.PriceLevel[N]);
		for (const BalanceReport::Played& P : Report.Strategies)
		{
			Text += "\t" + Shown("%.1f", P.Power[N]) + "\t" + Shown("%.0f", P.Unspent[N]);
		}
		Text += "\n";
	}
	return Text;
}
}
