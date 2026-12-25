#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

/**
 * Formulas for prices, conditions and earnings, such as "750 * round + 500 * team_count" or
 * "open(lobby) && !owned('Quick Revive')". A formula is compiled once and cannot loop, allocate or
 * fail when it is evaluated. It can also be studied: which values it can take, and in which
 * direction each input moves it. The planner needs that to prove what can never happen.
 */
namespace reuse::arenaeconomy
{
/** What a formula can read. */
enum class Reading : std::uint8_t
{
	Round, Players,
	Count, TeamCount, // times this offer was bought, by the buyer and by everyone
	HeldLevel,
	Owned, Level, TeamOwned,     // of an item
	Bought, TeamBought,          // of an offer
	Open, Reachable, Variable, Stat,
};

struct Symbol
{
	Reading Kind = Reading::Round;
	std::int32_t Index = -1;
	bool operator==(const Symbol&) const = default;
};

/** How a result moves when an input rises. The values are bits: Rising | Falling = Mixed. */
enum class Slope : std::uint8_t { None = 0, Rising = 1, Falling = 2, Mixed = 3 };
constexpr Slope operator|(Slope A, Slope B) { return Slope(std::uint8_t(A) | std::uint8_t(B)); }
constexpr bool Overlaps(Slope A, Slope B) { return (std::uint8_t(A) & std::uint8_t(B)) != 0; }
constexpr Slope Opposite(Slope S) { return Slope(((std::uint8_t(S) & 1) << 1) | (std::uint8_t(S) >> 1)); }

/** Every value something can take lies in [Low, High]. */
struct Range
{
	double Low = 0;
	double High = 0;
	Slope Moves = Slope::None;

	bool CanBeTrue() const { return Low != 0 || High != 0; }
	bool MustBeTrue() const { return Low > 0 || High < 0; }
};

/** Returns the index of a named thing, or -1. The name is already in lower case. */
using FindName = std::function<std::int32_t(Reading, std::string_view)>;
using RangeOf = std::function<Range(Symbol)>;

class Expression
{
public:
	/** An empty text is refused. On failure the expression is left empty and Problem says why and where. */
	bool Compile(std::string_view Text, const FindName& Find, std::string& Problem);

	bool IsEmpty() const { return Steps.empty(); }

	/** Source(Symbol) returns the current value of an input. The result can be infinite or NaN. */
	template <class TSource> double Evaluate(const TSource& Source) const
	{
		std::array<double, MaxStack> Stack{};
		std::size_t Size = 0;
		for (const Step& S : Steps)
		{
			if (S.Do == Op::Number)
			{
				Stack[Size++] = S.Number;
			}
			else if (S.Do == Op::Input)
			{
				Stack[Size++] = Source(S.Input);
			}
			else
			{
				const std::size_t Taken = Arity(S.Do);
				Size -= Taken;
				Stack[Size] = Calculate(S.Do, Stack[Size], Taken > 1 ? Stack[Size + 1] : 0, Taken > 2 ? Stack[Size + 2] : 0);
				++Size;
			}
		}
		return Size == 1 ? Stack[0] : 0;
	}

	/** All values the expression can take, and how it moves when only About rises. Never too narrow. */
	Range Study(const RangeOf& Ranges, Symbol About) const;

	/** Every input, without repeats. */
	const std::vector<Symbol>& Inputs() const { return Symbols; }

private:
	enum class Op : std::uint8_t
	{
		Number, Input,
		Not, Negate, Floor, Ceil, Abs,
		Or, And, Equal, NotEqual, Less, LessEqual, Greater, GreaterEqual,
		Add, Subtract, Multiply, Divide, Modulo, Min, Max, Power, RoundTo,
		Select, Clamp,
	};

	struct Step
	{
		Op Do = Op::Number;
		Symbol Input;
		double Number = 0;
	};

	class Parser;

	static constexpr std::size_t MaxStack = 32;
	static std::size_t Arity(Op Do) { return Do >= Op::Select ? 3 : Do >= Op::Or ? 2 : Do >= Op::Not ? 1 : 0; }
	static double Calculate(Op Do, double A, double B, double C);
	static Range CalculateRange(Op Do, const Range& A, const Range& B, const Range& C);

	std::vector<Step> Steps;
	std::vector<Symbol> Symbols;
};

/** Names are compared without case, because Unreal's FName does not preserve it. */
std::string Lower(std::string_view Text);
}
