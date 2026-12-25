#include "Core/Random.h"
#include "Arena.h"

#include <cmath>
#include <map>

using namespace arena;

namespace
{
/** Names a, b, c are variables 0, 1, 2 and everything else is unknown. */
std::int32_t FindLetter(Reading, std::string_view Name)
{
	return Name.size() == 1 && Name[0] >= 'a' && Name[0] <= 'c' ? Name[0] - 'a' : Name == "door-1 " ? 7 : -1;
}

double Calculate(const std::string& Text, double A = 0, double B = 0, double C = 0)
{
	Expression E;
	std::string Problem;
	if (!E.Compile(Text, FindLetter, Problem))
	{
		coretest::Fail(__FILE__, __LINE__, Text + ": " + Problem);
		return -1;
	}
	const double Values[] = {A, B, C, 0, 0, 0, 0, 42};
	return E.Evaluate([&](Symbol S) { return S.Index < 0 ? 5.0 : Values[S.Index]; });
}

std::string ProblemOf(const std::string& Text)
{
	Expression E;
	std::string Problem;
	EXPECT(!E.Compile(Text, FindLetter, Problem));
	EXPECT(E.IsEmpty());
	return Problem;
}

std::string RandomFormula(Random& Dice, int Depth)
{
	static const char* const Binary[] = {"+", "-", "*", "/", "%", "<", "<=", ">", ">=", "==", "!=", "&&", "||"};
	static const char* const Functions[] = {"min", "max", "pow", "round_to"};
	static const char* const Unary[] = {"floor", "ceil", "abs"};
	const auto Sub = [&] { return RandomFormula(Dice, Depth - 1); };
	const std::uint64_t Pick = Depth <= 0 ? Dice.Below(2) : Dice.Below(10);
	if (Pick == 0) { return std::string(1, char('a' + Dice.Below(3))); }
	if (Pick == 1) { return std::to_string(Dice.Below(7)) + (Dice.Below(2) ? ".5" : ""); }
	if (Pick < 6) { return "(" + Sub() + " " + Binary[Dice.Below(13)] + " " + Sub() + ")"; }
	if (Pick == 6) { return std::string(Dice.Below(2) ? "!" : "-") + "(" + Sub() + ")"; }
	if (Pick == 7) { return std::string(Functions[Dice.Below(4)]) + "(" + Sub() + ", " + Sub() + ")"; }
	if (Pick == 8) { return std::string(Unary[Dice.Below(3)]) + "(" + Sub() + ")"; }
	return Dice.Below(2) ? "(" + Sub() + " ? " + Sub() + " : " + Sub() + ")" : "clamp(" + Sub() + ", " + Sub() + ", " + Sub() + ")";
}
}

TEST(FormulasFollowTheUsualRules)
{
	EXPECT_EQ(Calculate("1 + 2 * 3 - 4 / 2"), 5);
	EXPECT_EQ(Calculate("10 - 3 - 2"), 5);
	EXPECT_EQ(Calculate("(1 + 2) * 3"), 9);
	EXPECT_EQ(Calculate("-2 * -3"), 6);
	EXPECT_EQ(Calculate("7 % 4"), 3);
	EXPECT_EQ(Calculate("1 < 2 && 2 <= 2 && !(3 > 4) && 1 != 2"), 1);
	EXPECT_EQ(Calculate("0 || 0 && 1"), 0);
	EXPECT_EQ(Calculate("a > 1 ? 10 : a > 0 ? 20 : 30", 1), 20);
	EXPECT_EQ(Calculate("max(a, b) + min(a, b) + clamp(c, 0, 10)", 3, 4, 99), 17);
	EXPECT_EQ(Calculate("round_to(1240, 50) + round_to(1225, 50)"), 2500);
	EXPECT_EQ(Calculate("pow(2, 10) + abs(-3) + floor(2.9) + ceil(2.1)"), 1032);
	EXPECT_EQ(Calculate("ROUND + var(A) + open('Door-1 ')", 1), 48);
	EXPECT(std::isinf(Calculate("1 / a")));
}

TEST(FormulaMistakesSayWhereTheyAre)
{
	EXPECT_EQ(ProblemOf(""), std::string("something is missing at character 1"));
	EXPECT_EQ(ProblemOf("1 + pwer"), std::string("nothing is called 'pwer' at character 5"));
	EXPECT_EQ(ProblemOf("owned(gun)"), std::string("nothing is called 'gun' at character 7"));
	EXPECT_EQ(ProblemOf("sqrt(a)"), std::string("there is no function called 'sqrt' at character 1"));
	EXPECT_EQ(ProblemOf("(1 + 2"), std::string("expected ')' at character 7"));
	EXPECT_EQ(ProblemOf("1 2"), std::string("unexpected '2' at character 3"));
	ProblemOf("a = 1");
	ProblemOf("1 +");
	ProblemOf("min(1)");
	ProblemOf("'a");
	ProblemOf("1234567890123456789");
	ProblemOf(std::string(3000, '1'));
	ProblemOf(std::string(1500, '('));
	ProblemOf(std::string(1500, '-'));
	std::string Deep = "a";
	for (int N = 0; N < 60; ++N)
	{
		Deep = "1+(" + Deep;
	}
	ProblemOf(Deep + std::string(60, ')'));
}

TEST(NoTextCanBreakTheFormulaParser)
{
	static const std::string Pieces[] = {"a", "b", "(", ")", "+", "-", "*", "/", "?", ":", "!", "&&", "||", "<", "=", ",", "'", "1", ".", "9e9",
		"min(", "owned(", "round", " ", "\n", "\x80", "%", "round_to("};
	Random Dice{7};
	int Compiled = 0;
	for (int N = 0; N < 20000 * Heavy; ++N)
	{
		std::string Text;
		for (std::uint64_t Length = Dice.Below(12); Length > 0; --Length)
		{
			Text += Pieces[Dice.Below(std::size(Pieces))];
		}
		Expression E;
		std::string Problem;
		if (E.Compile(Text, FindLetter, Problem))
		{
			++Compiled;
			E.Evaluate([](Symbol) { return 0.0; });
		}
		else
		{
			EXPECT(!Problem.empty());
		}
	}
	EXPECT(Compiled > 100);
}

/** The planner's proofs rest on this: no value may ever fall outside the studied range or against the slope. */
TEST(StudiedRangesAndSlopesAreNeverWrong)
{
	Random Dice{99};
	std::map<Slope, int> Seen;
	int Narrow = 0;
	const int Formulas = 6000 * Heavy;
	for (int N = 0; N < Formulas; ++N)
	{
		const std::string Text = RandomFormula(Dice, 1 + int(Dice.Below(3)));
		Expression E;
		std::string Problem;
		REQUIRE(E.Compile(Text, FindLetter, Problem));
		double Low[3], High[3];
		for (int V = 0; V < 3; ++V)
		{
			Low[V] = double(Dice.Below(9)) - 3;
			High[V] = Low[V] + double(Dice.Below(5));
		}
		const Symbol About{Reading::Variable, 0};
		const Range Known = E.Study([&](Symbol S) { return Range{Low[S.Index], High[S.Index]}; }, About);
		++Seen[Known.Moves];
		Narrow += std::isfinite(Known.Low) && std::isfinite(Known.High);
		for (int Try = 0; Try < 12; ++Try)
		{
			double Values[3];
			for (int V = 0; V < 3; ++V)
			{
				Values[V] = Low[V] + (High[V] - Low[V]) * double(Dice.Below(5)) / 4;
			}
			const auto Source = [&](Symbol S) { return Values[S.Index]; };
			const double First = E.Evaluate(Source);
			const double Slack = std::isfinite(First) ? 1e-9 * (1 + std::fabs(First)) : 0;
			const double FirstA = Values[0];
			Values[0] = std::min(High[0], Values[0] + 0.5 * double(Dice.Below(4)));
			const double Second = E.Evaluate(Source);
			const bool bInside = std::isnan(First) ? std::isinf(Known.Low) && std::isinf(Known.High) : First >= Known.Low - Slack && First <= Known.High + Slack;
			const bool bMoves = First == Second || std::isnan(First) || std::isnan(Second) ||
				((Overlaps(Known.Moves, Slope::Rising) || Second <= First + Slack) && (Overlaps(Known.Moves, Slope::Falling) || Second >= First - Slack));
			if (!bInside || !bMoves)
			{
				coretest::Fail(__FILE__, __LINE__, Text + " with a " + coretest::Show(FirstA) + " to " + coretest::Show(Values[0]) + " is " + coretest::Show(First) + " then " +
					coretest::Show(Second) + ", studied as " + coretest::Show(Known.Low) + " to " + coretest::Show(Known.High) + " slope " + std::to_string(int(Known.Moves)));
				return;
			}
		}
	}
	std::printf("studied %d formulas: %d bounded, slopes none %d rising %d falling %d mixed %d\n", Formulas, Narrow,
		Seen[Slope::None], Seen[Slope::Rising], Seen[Slope::Falling], Seen[Slope::Mixed]);
	EXPECT(Seen[Slope::Rising] > Formulas / 50 && Seen[Slope::Falling] > Formulas / 50 && Narrow > Formulas / 2);
}
