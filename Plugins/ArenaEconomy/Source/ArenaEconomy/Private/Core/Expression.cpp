#include "Core/Expression.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace reuse::arenaeconomy
{
std::string Lower(std::string_view Text)
{
	std::string Result(Text);
	for (char& C : Result)
	{
		C = C >= 'A' && C <= 'Z' ? char(C - 'A' + 'a') : C;
	}
	return Result;
}

/** Recursive descent. Emits steps in the order a stack machine needs them. */
class Expression::Parser
{
public:
	Parser(std::string_view InText, const FindName& InFind, Expression& InResult) : Text(InText), Find(InFind), Result(InResult) {}

	bool Run(std::string& Message)
	{
		if (Text.size() > 2000)
		{
			Fail("the formula is longer than 2000 characters");
		}
		else
		{
			Choice();
			Skip();
			if (Error.empty() && At < Text.size())
			{
				Fail("unexpected '" + std::string(1, Text[At]) + "'");
			}
		}
		Message = Error;
		return Error.empty();
	}

private:
	void Fail(std::string Message)
	{
		if (Error.empty())
		{
			Error = std::move(Message) + " at character " + std::to_string(std::min(At, Text.size()) + 1);
		}
		At = Text.size();
	}

	void Skip()
	{
		while (At < Text.size() && (Text[At] == ' ' || Text[At] == '\t' || Text[At] == '\n' || Text[At] == '\r'))
		{
			++At;
		}
	}

	bool Take(std::string_view Token)
	{
		Skip();
		if (Text.substr(At, Token.size()) != Token)
		{
			return false;
		}
		At += Token.size();
		return true;
	}

	void Expect(std::string_view Token)
	{
		if (!Take(Token))
		{
			Fail("expected '" + std::string(Token) + "'");
		}
	}

	void Emit(Op Do, double Value = 0, Symbol Source = {})
	{
		Result.Steps.push_back({Do, Source, Value});
		Stack += 1;
		Stack -= Arity(Do);
		if (Stack > MaxStack)
		{
			Fail("the formula is nested too deeply");
		}
	}

	void Choice()
	{
		if (++Depth > 40)
		{
			Fail("the formula is nested too deeply");
		}
		if (Error.empty())
		{
			Binary(0);
			if (Take("?"))
			{
				Choice();
				Expect(":");
				Choice();
				Emit(Op::Select);
			}
		}
		--Depth;
	}

	void Binary(std::size_t Level)
	{
		struct Operator { std::string_view Token; Op Do; std::size_t Level; };
		static constexpr Operator Operators[] = {
			{"||", Op::Or, 0}, {"&&", Op::And, 1}, {"==", Op::Equal, 2}, {"!=", Op::NotEqual, 2},
			{"<=", Op::LessEqual, 3}, {">=", Op::GreaterEqual, 3}, {"<", Op::Less, 3}, {">", Op::Greater, 3},
			{"+", Op::Add, 4}, {"-", Op::Subtract, 4}, {"*", Op::Multiply, 5}, {"/", Op::Divide, 5}, {"%", Op::Modulo, 5}};
		if (Level > 5)
		{
			Unary();
			return;
		}
		Binary(Level + 1);
		for (bool bFound = true; bFound && Error.empty();)
		{
			bFound = false;
			for (const Operator& O : Operators)
			{
				if (O.Level == Level && Take(O.Token))
				{
					Binary(Level + 1);
					Emit(O.Do);
					bFound = true;
					break;
				}
			}
		}
	}

	void Unary()
	{
		std::vector<Op> Prefixes;
		while (Prefixes.size() < 100)
		{
			Skip();
			if (Take("!"))
			{
				Prefixes.push_back(Op::Not);
			}
			else if (Take("-"))
			{
				Prefixes.push_back(Op::Negate);
			}
			else
			{
				break;
			}
		}
		Primary();
		for (auto It = Prefixes.rbegin(); It != Prefixes.rend(); ++It)
		{
			Emit(*It);
		}
	}

	void Primary()
	{
		Skip();
		if (At >= Text.size())
		{
			Fail("something is missing");
			return;
		}
		const char C = Text[At];
		if ((C >= '0' && C <= '9') || C == '.')
		{
			Number();
		}
		else if (Take("("))
		{
			Choice();
			Expect(")");
		}
		else
		{
			Word();
		}
	}

	bool IsDigit() const { return At < Text.size() && Text[At] >= '0' && Text[At] <= '9'; }

	/** Written out because not every standard library Unreal builds with can parse a double without a locale. */
	void Number()
	{
		std::uint64_t Digits = 0;
		int Seen = 0;
		double Divisor = 1;
		for (; IsDigit(); ++At, ++Seen)
		{
			Digits = Digits * 10 + std::uint64_t(Text[At] - '0');
		}
		if (At < Text.size() && Text[At] == '.')
		{
			for (++At; IsDigit(); ++At, ++Seen)
			{
				Digits = Digits * 10 + std::uint64_t(Text[At] - '0');
				Divisor *= 10;
			}
		}
		if (Seen == 0 || Seen > 15)
		{
			Fail("a number needs 1 to 15 digits");
			return;
		}
		Emit(Op::Number, double(Digits) / Divisor);
	}

	bool IsNameCharacter(bool bFirst) const
	{
		const char C = At < Text.size() ? Text[At] : ' ';
		return (C >= 'a' && C <= 'z') || (C >= 'A' && C <= 'Z') || (C >= '0' && C <= '9') || C == '_' || (C == '.' && !bFirst);
	}

	std::string Name()
	{
		Skip();
		const std::size_t Start = At;
		if (Take("'"))
		{
			const std::size_t End = Text.find('\'', At);
			if (End == std::string_view::npos)
			{
				Fail("the quote is not closed");
				return {};
			}
			const std::string Quoted = Lower(Text.substr(At, End - At));
			At = End + 1;
			return Quoted;
		}
		while (IsNameCharacter(At == Start))
		{
			++At;
		}
		if (At == Start)
		{
			Fail("expected a name");
		}
		return Lower(Text.substr(Start, At - Start));
	}

	void Input(Reading Kind, std::string_view Named, std::size_t NameAt)
	{
		const Symbol Found{Kind, Named.empty() ? -1 : Find(Kind, Named)};
		if (!Named.empty() && Found.Index < 0)
		{
			At = NameAt;
			Fail("nothing is called '" + std::string(Named) + "'");
			return;
		}
		if (std::find(Result.Symbols.begin(), Result.Symbols.end(), Found) == Result.Symbols.end())
		{
			Result.Symbols.push_back(Found);
		}
		Emit(Op::Input, 0, Found);
	}

	void Word()
	{
		struct Plain { std::string_view Name; Reading Kind; };
		static constexpr Plain Plains[] = {{"round", Reading::Round}, {"players", Reading::Players}, {"count", Reading::Count},
			{"team_count", Reading::TeamCount}, {"held_level", Reading::HeldLevel}};
		static constexpr Plain Readers[] = {{"owned", Reading::Owned}, {"level", Reading::Level}, {"team_owned", Reading::TeamOwned},
			{"bought", Reading::Bought}, {"team_bought", Reading::TeamBought}, {"open", Reading::Open},
			{"reachable", Reading::Reachable}, {"stat", Reading::Stat}, {"var", Reading::Variable}};
		struct Function { std::string_view Name; Op Do; std::size_t Arguments; };
		static constexpr Function Functions[] = {{"min", Op::Min, 2}, {"max", Op::Max, 2}, {"clamp", Op::Clamp, 3}, {"pow", Op::Power, 2},
			{"floor", Op::Floor, 1}, {"ceil", Op::Ceil, 1}, {"abs", Op::Abs, 1}, {"round_to", Op::RoundTo, 2}};

		Skip();
		const std::size_t Start = At;
		const bool bQuoted = At < Text.size() && Text[At] == '\'';
		const std::string Named = Name();
		if (!Error.empty())
		{
			return;
		}
		if (!bQuoted && Take("("))
		{
			for (const Plain& R : Readers)
			{
				if (R.Name == Named)
				{
					Skip();
					const std::size_t NameAt = At;
					const std::string Thing = Name();
					Expect(")");
					if (Error.empty())
					{
						Input(R.Kind, Thing, NameAt);
					}
					return;
				}
			}
			for (const Function& F : Functions)
			{
				if (F.Name == Named)
				{
					for (std::size_t Argument = 0; Argument < F.Arguments; ++Argument)
					{
						if (Argument > 0)
						{
							Expect(",");
						}
						Choice();
					}
					Expect(")");
					Emit(F.Do);
					return;
				}
			}
			At = Start;
			Fail("there is no function called '" + Named + "'");
			return;
		}
		if (!bQuoted)
		{
			if (Named == "true" || Named == "false")
			{
				Emit(Op::Number, Named == "true");
				return;
			}
			for (const Plain& P : Plains)
			{
				if (P.Name == Named)
				{
					Input(P.Kind, {}, Start);
					return;
				}
			}
		}
		Input(Reading::Variable, Named, Start);
	}

	std::string_view Text;
	const FindName& Find;
	Expression& Result;
	std::string Error;
	std::size_t At = 0;
	std::size_t Stack = 0;
	int Depth = 0;
};

bool Expression::Compile(std::string_view Text, const FindName& Find, std::string& Problem)
{
	Steps.clear();
	Symbols.clear();
	if (!Parser(Text, Find, *this).Run(Problem))
	{
		Steps.clear();
		Symbols.clear();
		return false;
	}
	return true;
}

namespace
{
constexpr double Infinity = std::numeric_limits<double>::infinity();

bool IsTrue(double Value) { return Value != 0 && !std::isnan(Value); }

double NearestStep(double Value, double StepSize)
{
	return StepSize > 0 ? std::floor(Value / StepSize + 0.5) * StepSize : std::numeric_limits<double>::quiet_NaN();
}

/** Also stands for a result that may not be a number at all. */
Range Anything(Slope Moves) { return {-Infinity, Infinity, Moves == Slope::None ? Slope::None : Slope::Mixed}; }

/** The range spanned by four results, or anything when one of them is not a number. */
Range Span(double A, double B, double C, double D, Slope Moves)
{
	if (std::isnan(A) || std::isnan(B) || std::isnan(C) || std::isnan(D))
	{
		return Anything(Moves);
	}
	return {std::min({A, B, C, D}), std::max({A, B, C, D}), Moves};
}

/** The slope of a product in one factor, given the range of the other. */
Slope Scaled(Slope S, const Range& Other)
{
	return S == Slope::None ? S : Other.Low >= 0 ? S : Other.High <= 0 ? Opposite(S) : Slope::Mixed;
}

Range Truth(const Range& A)
{
	return {A.MustBeTrue() ? 1.0 : 0.0, A.CanBeTrue() ? 1.0 : 0.0, Scaled(A.Moves, A)};
}

Range Decide(bool bMust, bool bCan, Slope Moves) { return {bMust ? 1.0 : 0.0, bCan ? 1.0 : 0.0, Moves}; }
}

double Expression::Calculate(Op Do, double A, double B, double C)
{
	switch (Do)
	{
	case Op::Not: return IsTrue(A) ? 0 : 1;
	case Op::Negate: return -A;
	case Op::Floor: return std::floor(A);
	case Op::Ceil: return std::ceil(A);
	case Op::Abs: return std::fabs(A);
	case Op::Or: return IsTrue(A) || IsTrue(B);
	case Op::And: return IsTrue(A) && IsTrue(B);
	case Op::Equal: return A == B;
	case Op::NotEqual: return A != B;
	case Op::Less: return A < B;
	case Op::LessEqual: return A <= B;
	case Op::Greater: return A > B;
	case Op::GreaterEqual: return A >= B;
	case Op::Add: return A + B;
	case Op::Subtract: return A - B;
	case Op::Multiply: return A * B;
	case Op::Divide: return A / B;
	case Op::Modulo: return std::fmod(A, B);
	case Op::Min: return std::isnan(A) || std::isnan(B) ? A + B : std::min(A, B);
	case Op::Max: return std::isnan(A) || std::isnan(B) ? A + B : std::max(A, B);
	case Op::Power: return std::pow(A, B);
	case Op::RoundTo: return NearestStep(A, B);
	case Op::Select: return IsTrue(A) ? B : C;
	case Op::Clamp: return std::isnan(A + B + C) ? std::numeric_limits<double>::quiet_NaN() : std::min(std::max(A, B), C);
	case Op::Number:
	case Op::Input: break;
	}
	return 0;
}

Range Expression::CalculateRange(Op Do, const Range& A, const Range& B, const Range& C)
{
	const Slope Both = A.Moves | B.Moves;
	const Slope Unclear = Both == Slope::None ? Slope::None : Slope::Mixed;
	const auto IsAnything = [](const Range& V) { return V.Low == -Infinity && V.High == Infinity; };
	const bool bCalculates = Do == Op::Abs || Do == Op::Clamp || (Do >= Op::Add && Do <= Op::RoundTo);
	if (bCalculates && (IsAnything(A) || IsAnything(B) || IsAnything(C)))
	{
		return Anything(Both | C.Moves); // narrowing it would hide that there may be no number
	}
	switch (Do)
	{
	case Op::Not:
	{
		const Range T = Truth(A);
		return {1 - T.High, 1 - T.Low, Opposite(T.Moves)};
	}
	case Op::Negate: return {-A.High, -A.Low, Opposite(A.Moves)};
	case Op::Floor: return {std::floor(A.Low), std::floor(A.High), A.Moves};
	case Op::Ceil: return {std::ceil(A.Low), std::ceil(A.High), A.Moves};
	case Op::Abs:
		return A.Low >= 0 ? A : A.High <= 0 ? CalculateRange(Op::Negate, A, B, C) :
			Range{0, std::max(-A.Low, A.High), A.Moves == Slope::None ? Slope::None : Slope::Mixed};
	case Op::Or: return Decide(A.MustBeTrue() || B.MustBeTrue(), A.CanBeTrue() || B.CanBeTrue(), Truth(A).Moves | Truth(B).Moves);
	case Op::And: return Decide(A.MustBeTrue() && B.MustBeTrue(), A.CanBeTrue() && B.CanBeTrue(), Truth(A).Moves | Truth(B).Moves);
	case Op::Equal: return Decide(A.Low == A.High && B.Low == B.High && A.Low == B.Low, A.Low <= B.High && B.Low <= A.High, Unclear);
	case Op::NotEqual: return Decide(A.Low > B.High || B.Low > A.High, !(A.Low == A.High && B.Low == B.High && A.Low == B.Low), Unclear);
	case Op::Less: return Decide(A.High < B.Low, A.Low < B.High, Opposite(A.Moves) | B.Moves);
	case Op::LessEqual: return Decide(A.High <= B.Low, A.Low <= B.High, Opposite(A.Moves) | B.Moves);
	case Op::Greater: return CalculateRange(Op::Less, B, A, C);
	case Op::GreaterEqual: return CalculateRange(Op::LessEqual, B, A, C);
	case Op::Add: return Span(A.Low + B.Low, A.Low + B.Low, A.High + B.High, A.High + B.High, Both);
	case Op::Subtract: return Span(A.Low - B.High, A.Low - B.High, A.High - B.Low, A.High - B.Low, A.Moves | Opposite(B.Moves));
	case Op::Multiply:
		return Span(A.Low * B.Low, A.Low * B.High, A.High * B.Low, A.High * B.High, Scaled(A.Moves, B) | Scaled(B.Moves, A));
	case Op::Divide:
		if (B.Low <= 0 && B.High >= 0)
		{
			return Anything(Both);
		}
		return Span(A.Low / B.Low, A.Low / B.High, A.High / B.Low, A.High / B.High, Scaled(A.Moves, B) | Opposite(Scaled(B.Moves, A)));
	case Op::Modulo:
		return A.Low >= 0 && B.Low > 0 && std::isfinite(A.High) ? Range{0, std::min(A.High, B.High), Unclear} : Anything(Both);
	case Op::Min: return {std::min(A.Low, B.Low), std::min(A.High, B.High), Both};
	case Op::Max: return {std::max(A.Low, B.Low), std::max(A.High, B.High), Both};
	case Op::Power:
	{
		if (A.Low < 0 || (A.Low == 0 && B.Low < 0))
		{
			return Anything(Both);
		}
		const Slope InPower = B.Moves == Slope::None ? B.Moves : A.Low >= 1 ? B.Moves : A.High <= 1 ? Opposite(B.Moves) : Slope::Mixed;
		return Span(std::pow(A.Low, B.Low), std::pow(A.Low, B.High), std::pow(A.High, B.Low), std::pow(A.High, B.High), Scaled(A.Moves, B) | InPower);
	}
	case Op::RoundTo:
		if (B.Low != B.High || !(B.Low > 0) || !std::isfinite(B.Low))
		{
			return Anything(Both);
		}
		return Span(NearestStep(A.Low, B.Low), NearestStep(A.Low, B.Low), NearestStep(A.High, B.Low), NearestStep(A.High, B.Low), Both);
	case Op::Select:
	{
		if (A.MustBeTrue())
		{
			return B;
		}
		if (!A.CanBeTrue())
		{
			return C;
		}
		return {std::min(B.Low, C.Low), std::max(B.High, C.High), B.Moves | C.Moves | (A.Moves == Slope::None ? Slope::None : Slope::Mixed)};
	}
	case Op::Clamp: return {std::min(std::max(A.Low, B.Low), C.Low), std::min(std::max(A.High, B.High), C.High), Both | C.Moves};
	case Op::Number:
	case Op::Input: break;
	}
	return Anything(Slope::Mixed);
}

Range Expression::Study(const RangeOf& Ranges, Symbol About) const
{
	std::array<Range, MaxStack> Stack{};
	std::size_t Size = 0;
	for (const Step& S : Steps)
	{
		if (S.Do == Op::Number)
		{
			Stack[Size++] = {S.Number, S.Number, Slope::None};
		}
		else if (S.Do == Op::Input)
		{
			Range Known = Ranges(S.Input);
			Known.Moves = S.Input == About ? Slope::Rising : Slope::None;
			Stack[Size++] = Known;
		}
		else
		{
			const std::size_t Taken = Arity(S.Do);
			Size -= Taken;
			Stack[Size] = CalculateRange(S.Do, Stack[Size], Taken > 1 ? Stack[Size + 1] : Range{}, Taken > 2 ? Stack[Size + 2] : Range{});
			if (Range& Known = Stack[Size]; Known.Low == Known.High && std::isfinite(Known.Low))
			{
				Known.Moves = Slope::None; // such as round >= 5 when that is all behind us
			}
			++Size;
		}
	}
	return Size == 1 ? Stack[0] : Range{};
}
}
