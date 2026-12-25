#include "BlackBoxTestTools.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <set>

using namespace blackboxtest;

namespace
{
/** One event as the game knew it. */
struct Fact
{
	TimeUs Time = 0;
	EventId Id = 0;
	std::string Type;
	EntityId Entity = 0;
	double Amount = 0;
	std::string Weapon;
	EntityId By = 0;
	bool bCrit = false;
	std::int64_t Round = 0;
	double X = 0;
};

/** A made-up session, kept both as a recording and as a plain list. */
struct Session
{
	explicit Session(std::uint64_t Seed, int Events)
	{
		Random R{Seed};
		RecorderConfig Config;
		Config.ChunkEvents = std::uint32_t(20 + R.Below(300));
		Config.DetailMemory = Config.MainMemory = 1 << 28;
		Recorder Mine(Config);
		const TypeId Damage = Mine.Register({"damage", {{"amount", Kind::Float}, {"weapon", Kind::Text}, {"by", Kind::Entity}, {"crit", Kind::Bool}}});
		const TypeId Round = Mine.Register({"round", {{"number", Kind::Int}}, Lane::Main});
		const TypeId Position = Mine.Register({"position", {{"pos", Kind::Position}, {"amount", Kind::Float}}});
		for (EntityId E = 1; E <= 20; ++E)
		{
			Mine.DefineEntity(E, E <= 4 ? "Player" : "Zombie", "Name" + std::to_string(E));
		}
		const char* const Weapons[] = {"Knife", "axe", "gun", "bite"};
		TimeUs Time = 0;
		std::int64_t Number = 0;
		for (int I = 0; I < Events; ++I)
		{
			Time += R.Below(4) ? R.Below(20000) : 0;
			Fact F;
			F.Time = Time;
			F.Entity = EntityId(R.Below(21));
			const std::int64_t What = R.Below(20);
			if (What == 0)
			{
				F.Type = "round";
				F.Entity = 0;
				F.Round = ++Number;
				const Value V[] = {Value::OfInt(F.Round)};
				F.Id = Mine.Record(Round, Time, 0, V);
			}
			else if (What < 10)
			{
				F.Type = "damage";
				F.Amount = double(R.Below(1000)) / 8;
				F.Weapon = Weapons[R.Below(4)];
				F.By = EntityId(R.Below(21));
				F.bCrit = R.Chance(0.2);
				const Value V[] = {Value::OfFloat(F.Amount), Value::OfText(F.Weapon), Value::OfEntity(F.By), Value::OfBool(F.bCrit)};
				F.Id = Mine.Record(Damage, Time, F.Entity, V);
			}
			else
			{
				F.Type = "position";
				F.X = double(R.Below(10000) - 5000) / 10;
				F.Amount = double(R.Below(600));
				const Value V[] = {Value::OfPosition(F.X, 0, 0), Value::OfFloat(F.Amount)};
				F.Id = Mine.Record(Position, Time, F.Entity, V);
			}
			Facts.push_back(F);
			if (I % 50 == 0)
			{
				Mine.Drain(Time);
			}
		}
		End = Time;
		Read = Open({Mine.Snapshot(Time)});
		std::stable_sort(Facts.begin(), Facts.end(), [](const Fact& A, const Fact& B) { return A.Time != B.Time ? A.Time < B.Time : A.Id < B.Id; });
	}

	std::vector<Fact> Facts;
	std::shared_ptr<Recording> Read;
	TimeUs End = 0;
};

using Test = std::function<bool(const Fact&)>;
struct Condition
{
	std::string Text;
	Test Holds;
};

/** A random condition, as text for the query and as code for the naive evaluation. */
Condition AnyCondition(Random& R, int Depth)
{
	if (Depth > 0 && R.Chance(0.6))
	{
		const Condition A = AnyCondition(R, Depth - 1), B = AnyCondition(R, Depth - 1);
		switch (R.Below(3))
		{
		case 0: return {"(" + A.Text + " and " + B.Text + ")", [=](const Fact& F) { return A.Holds(F) && B.Holds(F); }};
		case 1: return {"(" + A.Text + " or " + B.Text + ")", [=](const Fact& F) { return A.Holds(F) || B.Holds(F); }};
		default: return {"not (" + A.Text + ")", [=](const Fact& F) { return !A.Holds(F); }};
		}
	}
	const auto HasAmount = [](const Fact& F) { return F.Type != "round"; };
	const auto IsDamage = [](const Fact& F) { return F.Type == "damage"; };
	const std::int64_t Limit = R.Below(125);
	const EntityId Who = EntityId(1 + R.Below(20));
	const std::string N = std::to_string(Limit), E = std::to_string(Who);
	switch (R.Below(14))
	{
	case 0: return {"amount > " + N, [=](const Fact& F) { return HasAmount(F) && F.Amount > double(Limit); }};
	case 1: return {"amount <= " + N + ".5", [=](const Fact& F) { return HasAmount(F) && F.Amount <= double(Limit) + 0.5; }};
	case 2: return {"weapon = 'KNIFE'", [=](const Fact& F) { return F.Weapon == "Knife"; }};
	case 3: return {"weapon != 'gun'", [=](const Fact& F) { return IsDamage(F) && F.Weapon != "gun"; }};
	case 4: return {"weapon in ('axe', 'gun')", [=](const Fact& F) { return F.Weapon == "axe" || F.Weapon == "gun"; }};
	case 5: return {"weapon ~ 'I'", [=](const Fact& F) { return F.Weapon == "Knife" || F.Weapon == "bite"; }};
	case 6: return {"crit", [=](const Fact& F) { return F.bCrit; }};
	case 7: return {"entity = " + E, [=](const Fact& F) { return F.Entity == Who; }};
	case 8: return {"by = 'name" + E + "'", [=](const Fact& F) { return F.By == Who; }};
	case 9: return {"by.kind = 'player'", [=](const Fact& F) { return F.By >= 1 && F.By <= 4; }};
	case 10: return {"has(by)", [=](const Fact& F) { return F.By != 0; }};
	case 11: return {"pos.x < " + N, [=](const Fact& F) { return F.Type == "position" && F.X < double(Limit); }};
	case 12: return {"type = 'damage'", IsDamage};
	default: return {"kind != 'Zombie'", [=](const Fact& F) { return F.Entity >= 1 && F.Entity <= 4; }};
	}
}

struct Naive
{
	double Count = 0;
	double Sum = 0;
	std::vector<double> Amounts;
	std::set<std::string> Weapons;
};

double NaivePercentile(std::vector<double> Values, double Percent)
{
	std::sort(Values.begin(), Values.end());
	const std::size_t Rank = std::size_t(std::ceil(Percent / 100 * double(Values.size()) - 1e-9));
	return Values[std::max<std::size_t>(Rank, 1) - 1];
}

bool Close(double A, double B)
{
	return std::fabs(A - B) <= 1e-9 * std::max({1.0, std::fabs(A), std::fabs(B)});
}
}

TEST(QueriesMatchNaiveEvaluation)
{
	int Questions = 0, NotEmpty = 0;
	std::uint64_t ChunksRead = 0, ChunksInAll = 0;
	for (std::uint64_t Seed = 1; Seed <= (bSlowBuild ? 3u : 10u); ++Seed)
	{
		const Session Game(Seed, 3000);
		REQUIRE(Game.Read);
		Random R{Seed * 7919};
		for (int Q = 0; Q < 80; ++Q)
		{
			std::vector<Test> Tests;
			std::string Clauses;
			const std::string Types = std::vector<std::string>{"*", "damage", "damage, position", "position", "* except position"}[std::size_t(R.Below(5))];
			Tests.push_back([=](const Fact& F)
			{
				return Types[0] == '*' ? Types.size() == 1 || F.Type != "position" : Types.find(F.Type) != Types.npos;
			});
			if (Types == "*" && R.Chance(0.7))
			{
				const Condition Where = AnyCondition(R, 3);
				Clauses += " where " + Where.Text;
				Tests.push_back(Where.Holds);
			}
			if (R.Chance(0.3))
			{
				const bool bKind = R.Chance(0.3);
				const EntityId Who = EntityId(1 + R.Below(20));
				Clauses += bKind ? " for player" : R.Chance(0.5) ? " for " + std::to_string(Who) : " for \"NAME" + std::to_string(Who) + "\"";
				Tests.push_back([=](const Fact& F)
				{
					const auto Is = [&](EntityId E) { return bKind ? E >= 1 && E <= 4 : E == Who; };
					return Is(F.Entity) || Is(F.By);
				});
			}
			if (R.Chance(0.4))
			{
				const TimeUs From = R.Below(Game.End / 1000) * 1000, To = From + R.Below(Game.End / 1000) * 1000;
				Clauses += " from " + std::to_string(From / 1000) + "ms to " + std::to_string(To / 1000) + "ms";
				Tests.push_back([=](const Fact& F) { return F.Time >= From && F.Time <= To; });
			}
			if (R.Chance(0.3))
			{
				const TimeUs Width = (1 + R.Below(300)) * 1000;
				const std::int64_t Side = R.Below(3);
				const bool bSame = R.Chance(0.4);
				Clauses += " within " + std::to_string(Width / 1000) + "ms " + (Side == 0 ? "before" : Side == 1 ? "after" : "around")
					+ " (damage where amount > 115)" + (bSame ? " same entity" : "");
				std::vector<Fact> Anchors;
				std::copy_if(Game.Facts.begin(), Game.Facts.end(), std::back_inserter(Anchors),
					[](const Fact& F) { return F.Type == "damage" && F.Amount > 115; });
				Tests.push_back([=](const Fact& F)
				{
					return std::any_of(Anchors.begin(), Anchors.end(), [&](const Fact& A)
					{
						return (!bSame || A.Entity == F.Entity) && F.Time >= A.Time - (Side == 1 ? 0 : Width) && F.Time <= A.Time + (Side == 0 ? 0 : Width);
					});
				});
			}

			// The group each event belongs to, as text.
			const std::int64_t Grouping = R.Below(6);
			const std::string By = std::vector<std::string>{"", " by weapon", " by entity", " by type, crit", " by last(round.number)", " by bucket(2s)"}[std::size_t(Grouping)];
			std::map<std::string, Naive> Wanted;
			std::int64_t Round = 0;
			std::vector<EventId> Matching;
			for (const Fact& F : Game.Facts)
			{
				Round = F.Type == "round" ? F.Round : Round;
				if (!std::all_of(Tests.begin(), Tests.end(), [&](const Test& T) { return T(F); }))
				{
					continue;
				}
				Matching.push_back(F.Id);
				const std::string Crit = F.Type != "damage" ? "" : F.bCrit ? "1" : "0";
				const std::string Key = Grouping == 1 ? F.Weapon : Grouping == 2 ? (F.Entity ? std::to_string(F.Entity) : "")
					: Grouping == 3 ? F.Type + "," + Crit : Grouping == 4 ? (Round ? std::to_string(Round) : "")
					: Grouping == 5 ? std::to_string(F.Time / 2'000'000 * 2) : "";
				Naive& G = Wanted[Key];
				G.Count += 1;
				if (F.Type != "round")
				{
					G.Sum += F.Amount;
					G.Amounts.push_back(F.Amount);
				}
				if (!F.Weapon.empty())
				{
					G.Weapons.insert(F.Weapon);
				}
			}

			const bool bAmount = Types != "round";
			const std::string Question = "stats count, sum(amount), avg(amount), min(amount), max(amount), p90(amount), median(amount), distinct(weapon) of "
				+ Types + Clauses + By + (Grouping ? " limit 100000" : "");
			const bool bWeapon = Types != "position";
			if (!bWeapon)
			{
				continue; // positions have no weapon, which is an error of its own
			}
			++Questions;
			NotEmpty += !Matching.empty();
			const Node Answer = Query(*Game.Read, Question);
			ChunksRead += std::uint64_t(Answer["chunks"]["read"].Number());
			ChunksInAll += std::uint64_t(Answer["chunks"]["of"].Number());
			bool bGood = Answer["ok"].True() && bAmount;
			const std::size_t Groups = Grouping ? Answer["groups"].Size() : 1;
			bGood &= Groups == std::max<std::size_t>(Wanted.size(), Grouping ? 0 : 1);
			for (std::size_t I = 0; I < Groups && bGood; ++I)
			{
				const Node& G = Grouping ? Answer["groups"][int(I)] : Answer["result"];
				const auto TextOf = [](const Node& V) -> std::string
				{
					return V.Is == Node::What::Text ? V.Text() : V.Is == Node::What::Object ? std::to_string(std::int64_t(V["id"].Number())) : V.Is == Node::What::Null ? "" : std::to_string(std::int64_t(V.Number()));
				};
				std::string Key = Grouping == 1 ? TextOf(G["weapon"]) : Grouping == 2 ? TextOf(G["entity"]) : Grouping == 3 ? TextOf(G["type"]) + "," + TextOf(G["crit"])
					: Grouping == 4 ? TextOf(G["last(round.number)"]) : "";
				if (Grouping == 5)
				{
					const std::string Clock = G["bucket"].Text(); // m:ss.mmm
					const std::size_t Colon = Clock.find(':');
					Key = std::to_string(std::atoi(Clock.c_str()) * 60 + std::atoi(Clock.c_str() + Colon + 1));
				}
				const auto Found = Wanted.find(Key);
				if (Found == Wanted.end())
				{
					bGood = Matching.empty() && G["count"].Number() == 0 && G["avg(amount)"].Is == Node::What::Null;
					continue;
				}
				const Naive& W = Found->second;
				bGood &= G["count"].Number() == W.Count && Close(G["sum(amount)"].Number(), W.Sum) && G["distinct(weapon)"].Number() == double(W.Weapons.size());
				if (!W.Amounts.empty())
				{
					bGood &= Close(G["avg(amount)"].Number(), W.Sum / double(W.Amounts.size()))
						&& G["min(amount)"].Number() == *std::min_element(W.Amounts.begin(), W.Amounts.end())
						&& G["max(amount)"].Number() == *std::max_element(W.Amounts.begin(), W.Amounts.end())
						&& G["p90(amount)"].Number() == NaivePercentile(W.Amounts, 90) && G["median(amount)"].Number() == NaivePercentile(W.Amounts, 50);
				}
				else
				{
					bGood &= G["max(amount)"].Is == Node::What::Null;
				}
			}
			const Node Events = Query(*Game.Read, "events " + Types + Clauses + " limit 7");
			bGood &= Events["matched"].Number() == double(Matching.size()) && Events["events"].Size() == std::min<std::size_t>(7, Matching.size());
			for (std::size_t I = 0; I < Events["events"].Size() && bGood; ++I)
			{
				bGood &= Events["events"][int(I)]["id"].Number() == double(Matching[I]);
			}
			if (!bGood)
			{
				coretest::Fail(__FILE__, __LINE__, "seed " + std::to_string(Seed) + ": " + Question + "\n" + Ask(*Game.Read, Question).substr(0, 600));
				return;
			}
		}
	}
	std::printf("%d questions, %d with events, %llu of %llu chunks read\n", Questions, NotEmpty, (unsigned long long)(ChunksRead), (unsigned long long)(ChunksInAll));
	EXPECT(NotEmpty > Questions / 2);
	EXPECT(ChunksRead < ChunksInAll * 9 / 10);
}

TEST(IndexSkipsWhatCannotMatch)
{
	const Session Game(3, 20000);
	const auto Share = [&](const std::string& Question)
	{
		const Node Answer = Query(*Game.Read, Question);
		EXPECT(Answer["ok"].True());
		return Answer["chunks"]["read"].Number() / Answer["chunks"]["of"].Number();
	};
	EXPECT(Share("events * last 1s") < 0.1);
	EXPECT(Share("count damage within 100ms before last damage") < 0.6); // finds the last damage first
	EXPECT(Share("count round") < 0.6); // never opens a chunk of the other lane
	EXPECT_EQ(Share("info"), 0);
	EXPECT_EQ(Share("types"), 0);
}

TEST(OrderAndLimitWork)
{
	const Session Game(4, 3000);
	const Node Top = Query(*Game.Read, "events damage order by amount desc limit 5")["events"];
	std::vector<double> Amounts;
	for (const Fact& F : Game.Facts)
	{
		if (F.Type == "damage")
		{
			Amounts.push_back(F.Amount);
		}
	}
	std::sort(Amounts.rbegin(), Amounts.rend());
	for (int I = 0; I < 5; ++I)
	{
		EXPECT_EQ(Top[I]["values"]["amount"].Number(), Amounts[std::size_t(I)]);
	}
	const Node Groups = Query(*Game.Read, "stats count, max(amount) of damage by weapon order by max(amount) desc limit 2")["groups"];
	EXPECT_EQ(Groups.Size(), 2u);
	EXPECT_EQ(Groups[0]["max(amount)"].Number(), Amounts[0]);
}

TEST(MistakesAreExplained)
{
	const Session Game(5, 500);
	struct Mistake
	{
		const char* Question;
		int At;
		const char* Message; // part of it
		const char* Hint;
	};
	const Mistake Mistakes[] = {
		{"", 1, "a question starts with", "use one of"},
		{"evnts damage", 1, "'evnts'", "did you mean 'events'?"},
		{"events damge", 8, "no event type 'damge'", "did you mean 'damage'?"},
		{"events damage where amuont > 5", 21, "no field 'amuont'", "did you mean 'amount'?"},
		{"events damage where weapon = knife", 30, "no field 'knife'", "fields: amount, weapon, by, crit. Write text in quotes"},
		{"events damage where weapon > 5", 28, "cannot compare 'weapon' (text) with '5' (a number)", ""},
		{"events damage where amount", 21, "is not true or false", "compare it"},
		{"events damage where amount >", 29, "found the end", ""},
		{"events damage where (amount > 5", 32, "expected ')'", ""},
		{"events damage whree amount > 5", 15, "found 'whree'", "did you mean 'where'?"},
		{"events damage from 5s from 6s", 23, "given twice", ""},
		{"events damage by weapon", 15, "'by' cannot be used here", ""},
		{"events damage from 10s to 5s", 24, "'from' is after 'to'", ""},
		{"events damage last 5s to 9s", 23, "cannot be combined", ""},
		{"events damage from 12:3x", 20, "cannot read '12:3x'", "12:30"},
		{"events damage where weapon = 'x", 30, "closing quote", ""},
		{"events damage where weapon = 'ü' and é = 1", 38, "unexpected character 'é'", ""},
		{"stats avg(weapon) of damage", 11, "needs a number", "count and distinct"},
		{"stats average(amount) of damage", 7, "found 'average'", ""},
		{"stats count damage", 13, "expected 'of'", "for example"},
		{"stats count of damage by weapon order by amount", 42, "no column 'amount'", "order by one of: weapon, count"},
		{"events damage for 99", 19, "no entity 99", "`entities`"},
		{"events damage for zombi", 19, "'zombi'", "did you mean 'Zombie'?"},
		{"events damage for zombie 2", 19, "entity 2 is a Player, not a zombie", ""},
		{"events damage for same 2", 19, "nothing else is known to be the same as entity 2", "both sides"},
		{"events damage for omb", 19, "'omb'", "did you mean 'Zombie'?"},
		{"why zombie", 5, "16 entities match", "why 5"},
		{"why #2x", 5, "cannot read this id", "2/123"},
		{"why 2/12x", 5, "cannot read this id", "2/123"},
		{"why 2/", 6, "unexpected character '/'", ""},
		{"why 2/12", 5, "no entity 2/12", ""},
		{"explain #999999", 9, "event 999999 is not in this recording", "sampled out"},
		{"explain last damage", 9, "not a decision", "trace"},
		{"trace damage", 7, "events match, but this needs one", "first or last"},
		{"events damage within 5s before last round where number = 1", 43, "", ""}, // the where belongs to the damage
		{"events damage where pos.x > 1", 21, "no field 'pos'", ""},
		{"events position where pos.kind = 'a'", 23, "no part 'kind'", ""},
		{"events damage where round.number = 1", 27, "after the dot", "last(round.number)"},
		{"events damage limit 5.5", 21, "whole number", ""},
		{"compare *", 0, "second recording", "--with"},
	};
	for (const Mistake& M : Mistakes)
	{
		const Node Answer = Query(*Game.Read, M.Question);
		const bool bGood = Answer["ok"].Is == Node::What::Bool && !Answer["ok"].True() && Answer["error"].Text().find(M.Message) != std::string::npos
			&& Answer["hint"].Text().find(M.Hint) != std::string::npos && (int(Answer["at"].Number()) == M.At || !*M.Message);
		if (!bGood)
		{
			coretest::Fail(__FILE__, __LINE__, std::string(M.Question) + " -> " + Ask(*Game.Read, M.Question));
		}
	}
	const std::string Deep(3000, '(');
	EXPECT(Query(*Game.Read, "events * where " + Deep)["error"].Text().find("nested") != std::string::npos);
	EXPECT(!Query(*Game.Read, std::string(5000, 'x'))["ok"].True());
}

TEST(AnyTextGetsAnAnswer)
{
	const Session Game(6, 300);
	Random R{12};
	const char* const Words[] = {"events", "stats", "count", "why", "explain", "trace", "outliers", "changes", "damage", "round", "position", "*", "except",
		"where", "for", "from", "to", "last", "first", "within", "before", "after", "same", "entity", "by", "order", "limit", "of", "and", "or", "not", "in",
		"has", "(", ")", ",", "=", "!=", "<", ">=", "~", ".", "amount", "weapon", "pos", "x", "number", "3", "10s", "0:01", "'gun'", "#5", "#2/7", "own", "bucket",
		"avg", "p95", "-1", "1e99", "desc", "true", "zombie", "important"};
	int Good = 0;
	for (int I = 0; I < (bSlowBuild ? 5000 : 40000); ++I)
	{
		std::string Question;
		for (std::int64_t N = 1 + R.Below(10); N > 0; --N)
		{
			Question += std::string(Words[R.Below(std::int64_t(std::size(Words)))]) + (R.Chance(0.9) ? " " : "");
		}
		const Node Answer = Query(*Game.Read, Question);
		const bool bExplained = Answer["ok"].True() || !Answer["error"].Text().empty();
		Good += Answer["ok"].True();
		if (!bExplained)
		{
			coretest::Fail(__FILE__, __LINE__, Question);
			return;
		}
	}
	EXPECT(Good > 20);
}
