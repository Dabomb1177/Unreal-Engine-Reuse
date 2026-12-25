#include "Core/BlackBoxParse.h"

#include "Core/BlackBoxBytes.h"
#include "Core/BlackBoxJson.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace reuse::blackbox
{
TimeUs ToTime(double Seconds)
{
	return TimeUs(std::floor(std::clamp(Seconds, -4e9, 4e9) * 1e6 + 0.5));
}

namespace
{
struct Token
{
	enum class What : std::uint8_t { End, Name, Number, Duration, Time, Id, Text, Symbol };

	What Is = What::End;
	std::string Text;
	Value Number; // of Number, Duration and Time in seconds, of Id a global id
	int At = 0;

	bool IsTime() const { return Is == What::Number || Is == What::Duration || Is == What::Time; }
	double Seconds() const { return Number.Type == Kind::Int ? double(Number.Int) : Number.Float; }
};

const std::vector<std::string> Verbs = {"info", "types", "entities", "events", "count", "stats", "why", "explain", "trace",
	"outliers", "changes", "compare"};
const std::vector<std::string> ClauseNames = {"where", "for", "from", "to", "last", "within", "by", "order", "limit"};
const std::vector<std::string> Functions = {"count", "sum", "avg", "min", "max", "median", "p50", "p90", "p95", "p99", "distinct"};
constexpr const char* TimeHint = "times look like 12:30 or 1:02:03.5, durations like 10s, 500ms or 1m30s";

bool DigitChar(char C) { return C >= '0' && C <= '9'; }
bool NameChar(char C) { return DigitChar(C) || C == '_' || (LowerCase(C) >= 'a' && LowerCase(C) <= 'z'); }

bool OneOf(std::string_view Name, std::span<const std::string> Names)
{
	return std::any_of(Names.begin(), Names.end(), [&](const std::string& N) { return SameText(N, Name); });
}

class Lexer
{
public:
	Lexer(std::string_view InText, Problem& InError) : Text(InText), Error(InError) {}

	std::vector<Token> Run()
	{
		std::vector<Token> Result;
		while (!Error)
		{
			while (At < Text.size() && (Text[At] == ' ' || Text[At] == '\t' || Text[At] == '\n' || Text[At] == '\r'))
			{
				++At;
			}
			Token& Next = Result.emplace_back();
			Next.At = Column(At);
			if (At == Text.size())
			{
				return Result;
			}
			const std::size_t Start = At;
			const char C = Text[At];
			if (NameChar(C) && !DigitChar(C))
			{
				Next.Is = Token::What::Name;
				At = End(At, NameChar);
			}
			else if (C == '#' || (DigitChar(C) && Char(End(At, DigitChar)) == '/'))
			{
				ReadId(Next);
			}
			else if (DigitChar(C) || (C == '-' && At + 1 < Text.size() && DigitChar(Text[At + 1])))
			{
				ReadNumber(Next);
			}
			else if (C == '"' || C == '\'')
			{
				const std::size_t Closing = Text.find(C, At + 1);
				if (Closing == Text.npos)
				{
					Fail("this text has no closing quote", Start);
					break;
				}
				Next.Is = Token::What::Text;
				Next.Text = Text.substr(At + 1, Closing - At - 1);
				At = Closing + 1;
				continue;
			}
			else
			{
				static constexpr std::string_view Symbols[] = {"==", "!=", "<>", "<=", ">=", "(", ")", ",", "*", "=", "<", ">", "~", "."};
				const auto Found = std::find_if(std::begin(Symbols), std::end(Symbols),
					[&](std::string_view S) { return Text.substr(At).starts_with(S); });
				if (Found == std::end(Symbols))
				{
					std::size_t Size = 1;
					while (At + Size < Text.size() && (std::uint8_t(Text[At + Size]) & 0xC0) == 0x80)
					{
						++Size;
					}
					Fail("unexpected character '" + std::string(Text.substr(At, Size)) + "'", Start);
					break;
				}
				Next.Is = Token::What::Symbol;
				At += Found->size();
			}
			Next.Text = Text.substr(Start, At - Start);
		}
		return Result;
	}

private:
	/** Position in characters, not bytes, from 1. */
	int Column(std::size_t Byte) const
	{
		return 1 + int(std::count_if(Text.begin(), Text.begin() + std::ptrdiff_t(Byte),
			[](char C) { return (std::uint8_t(C) & 0xC0) != 0x80; }));
	}
	template <class Test>
	std::size_t End(std::size_t From, Test Allowed) const
	{
		return std::size_t(std::find_if_not(Text.begin() + std::ptrdiff_t(From), Text.end(), Allowed) - Text.begin());
	}
	bool Digit(std::size_t I) const { return I < Text.size() && DigitChar(Text[I]); }
	char Char(std::size_t I) const { return I < Text.size() ? Text[I] : '\0'; }
	double Decimal(std::size_t From, std::size_t To) const
	{
		return std::strtod(std::string(Text.substr(From, To - From)).c_str(), nullptr);
	}
	void Fail(std::string Message, std::size_t Byte, const char* Hint = "") { Error = {std::move(Message), Column(Byte), Hint}; }

	/** "12", "12.5", "1e3", all with an optional unit, "1m30s", "12:30", "1:02:03.5". */
	void ReadNumber(Token& Into)
	{
		const std::size_t Start = At;
		const double Sign = Text[At] == '-' ? -1 : 1;
		At += Text[At] == '-';
		const std::size_t FirstDigit = At;
		At = End(At, DigitChar);
		double Total = Decimal(FirstDigit, At);
		if (Char(At) == ':' && Digit(At + 1))
		{
			Into.Is = Token::What::Time;
			for (int Colons = 0; Colons < 2 && Char(At) == ':' && Digit(At + 1); ++Colons)
			{
				const std::size_t From = At + 1;
				At = End(From, DigitChar);
				if (Char(At) == '.' && Digit(At + 1))
				{
					At = End(At + 1, DigitChar);
				}
				Total = Total * 60 + Decimal(From, At);
			}
			Into.Number = Value::OfFloat(Sign * Total);
		}
		else
		{
			Total = 0;
			std::size_t From = FirstDigit;
			bool bPlain = true;
			do
			{
				At = End(From, DigitChar);
				if (Char(At) == '.' && Digit(At + 1))
				{
					At = End(At + 1, DigitChar);
					bPlain = false;
				}
				if (LowerCase(Char(At)) == 'e' && (Digit(At + 1) || ((Char(At + 1) == '-' || Char(At + 1) == '+') && Digit(At + 2))))
				{
					At = End(At + 2, DigitChar);
					bPlain = false;
				}
				const double Amount = Decimal(From, At);
				const std::size_t UnitEnd = End(At, [](char C) { return LowerCase(C) >= 'a' && LowerCase(C) <= 'z'; });
				const std::string Unit = LowerCase(Text.substr(At, UnitEnd - At));
				if (Unit.empty())
				{
					Total += Amount;
					bPlain &= From == FirstDigit;
					break;
				}
				static constexpr std::pair<std::string_view, double> Units[] = {{"h", 3600}, {"m", 60}, {"s", 1}};
				const auto Found = std::find_if(std::begin(Units), std::end(Units), [&](const auto& U) { return U.first == Unit; });
				if (Found != std::end(Units))
				{
					Total += Amount * Found->second;
				}
				else if (Unit == "ms" || Unit == "us")
				{
					Total += Amount / (Unit == "ms" ? 1000.0 : 1000000.0);
				}
				else
				{
					break; // what is left over is reported below
				}
				bPlain = false;
				Into.Is = Token::What::Duration;
				At = From = UnitEnd;
			} while (Digit(At));
			if (Into.Is != Token::What::Duration)
			{
				Into.Is = Token::What::Number;
			}
			Into.Number = Value::OfFloat(Sign * Total);
			if (bPlain && At - FirstDigit <= 18)
			{
				Into.Number = Value::OfInt(std::strtoll(std::string(Text.substr(Start, At - Start)).c_str(), nullptr, 10));
			}
		}
		if (NameChar(Char(At)) || Char(At) == ':')
		{
			const std::size_t Whole = End(At, [](char C) { return NameChar(C) || C == ':'; });
			Fail("cannot read '" + std::string(Text.substr(Start, Whole - Start)) + "'", Start, TimeHint);
		}
	}

	/** "#123" is an event or entity of the first recording, "#2/123" or "2/123" of the second. */
	void ReadId(Token& Into)
	{
		const std::size_t Start = At;
		const std::size_t FirstDigit = At + (Text[At] == '#');
		At = End(FirstDigit, DigitChar);
		double Part = 1, Id = At > FirstDigit ? Decimal(FirstDigit, At) : 0;
		if (Char(At) == '/' && Digit(At + 1))
		{
			const std::size_t From = At + 1;
			At = End(From, DigitChar);
			Part = Id;
			Id = Decimal(From, At);
		}
		if (Id < 1 || Id > double(MaxEntityId) || Part < 1 || Part > 1024 || NameChar(Char(At)))
		{
			Fail("cannot read this id", Start, "ids look like #123, or 2/123 for the second recording");
			return;
		}
		Into.Is = Token::What::Id;
		Into.Number = Value::OfEvent((std::uint64_t(Part) - 1) << 48 | std::uint64_t(Id));
	}

	std::string_view Text;
	Problem& Error;
	std::size_t At = 0;
};

class Parser
{
public:
	Parser(std::vector<Token> InTokens, Problem& InError) : Tokens(std::move(InTokens)), Error(InError) {}

	void Run(Query& Into)
	{
		const Token Verb = Next();
		const bool bVerb = Verb.Is == Token::What::Name && OneOf(Verb.Text, Verbs);
		if (!bVerb)
		{
			std::string Known = Suggest(Verb.Text, Verbs);
			Fail("a question starts with what you want to know, not " + Describe(Verb), Verb.At,
				Known.empty() ? "use one of: info, types, entities, events, count, stats, why, explain, trace, outliers, changes, compare"
					: "did you mean '" + Known + "'?");
			return;
		}
		VerbName = LowerCase(Verb.Text);
		Selection& Events = Into.Events;
		if (VerbName == "info" || VerbName == "types")
		{
			Into.Is = VerbName == "info" ? Query::What::Info : Query::What::Types;
		}
		else if (VerbName == "entities")
		{
			Into.Is = Query::What::Entities;
			ParseClauses(Events, {"for", "limit"});
		}
		else if (VerbName == "events")
		{
			Into.Is = Query::What::Events;
			ParseTypes(Events);
			ParseClauses(Events, {"where", "for", "from", "to", "last", "within", "order", "limit"});
		}
		else if (VerbName == "count" || VerbName == "stats")
		{
			Into.Is = Query::What::Stats;
			if (VerbName == "count")
			{
				Into.Aggregates.emplace_back().Label = "count";
			}
			else
			{
				do
				{
					Into.Aggregates.push_back(ParseAggregate());
				} while (TakeSymbol(","));
				Expect("of", "'of' and the event types", "for example: stats count, avg(amount) of damage");
			}
			ParseTypes(Events);
			ParseClauses(Events, {"where", "for", "from", "to", "last", "within", "by", "order", "limit"});
		}
		else if (VerbName == "why")
		{
			Into.Is = Query::What::Why;
			Into.Who = ParseEntity();
			if (TakeWord("at"))
			{
				Into.When = ParseTime();
			}
		}
		else if (VerbName == "explain" || VerbName == "trace")
		{
			Into.Is = VerbName == "explain" ? Query::What::Explain : Query::What::Trace;
			Into.Of = ParseReference(true);
		}
		else
		{
			Into.Is = VerbName == "outliers" ? Query::What::Outliers : VerbName == "changes" ? Query::What::Changes : Query::What::Compare;
			const Token& First = Peek();
			if (First.Is == Token::What::End || (First.Is == Token::What::Name && OneOf(First.Text, ClauseNames)))
			{
				Events.bAll = true;
			}
			else
			{
				ParseTypes(Events);
			}
			ParseClauses(Events, {"where", "for", "from", "to", "last", "within", "limit"});
		}
		if (Peek().Is != Token::What::End)
		{
			Fail("expected the end of the question, found " + Describe(Peek()), Peek().At);
		}
	}

private:
	static constexpr int MaxDepth = 64;

	const Token& Peek(std::size_t Ahead = 0) const { return Tokens[std::min(At + Ahead, Tokens.size() - 1)]; }
	Token Next()
	{
		const Token Result = Peek();
		At = std::min(At + 1, Tokens.size() - 1);
		return Result;
	}
	bool IsWord(std::string_view Word, std::size_t Ahead = 0) const
	{
		return Peek(Ahead).Is == Token::What::Name && SameText(Peek(Ahead).Text, Word);
	}
	bool IsSymbol(std::string_view Symbol, std::size_t Ahead = 0) const
	{
		return Peek(Ahead).Is == Token::What::Symbol && Peek(Ahead).Text == Symbol;
	}
	bool TakeWord(std::string_view Word) { return IsWord(Word) && (Next(), true); }
	bool TakeSymbol(std::string_view Symbol) { return IsSymbol(Symbol) && (Next(), true); }
	static std::string Describe(const Token& T)
	{
		return T.Is == Token::What::End ? "the end" : "'" + T.Text + "'";
	}
	/** Keeps the first problem and skips the rest of the question. */
	void Fail(std::string Message, int Where, std::string Hint = "")
	{
		if (!Error)
		{
			Error = {std::move(Message), Where, std::move(Hint)};
		}
		At = Tokens.size() - 1;
	}
	void Expect(std::string_view WordOrSymbol, const std::string& What, std::string Hint = "")
	{
		if (!TakeWord(WordOrSymbol) && !TakeSymbol(WordOrSymbol))
		{
			Fail("expected " + What + ", found " + Describe(Peek()), Peek().At, std::move(Hint));
		}
	}

	double ParseTime()
	{
		const Token T = Next();
		if (!T.IsTime())
		{
			Fail("expected a time, found " + Describe(T), T.At, TimeHint);
			return 0;
		}
		return T.Seconds();
	}

	NamedAt ParseTypeName()
	{
		const Token T = Next();
		if (T.Is != Token::What::Text && (T.Is != Token::What::Name || OneOf(T.Text, ClauseNames)))
		{
			Fail("expected an event type or *, found " + Describe(T), T.At, "`types` lists the event types");
		}
		return {T.Text, T.At};
	}

	void ParseTypes(Selection& Into)
	{
		if (TakeSymbol("*"))
		{
			Into.bAll = true;
			if (TakeWord("except"))
			{
				do
				{
					Into.Except.push_back(ParseTypeName());
				} while (TakeSymbol(","));
			}
			return;
		}
		do
		{
			Into.Types.push_back(ParseTypeName());
		} while (TakeSymbol(","));
	}

	EntityQuestion ParseEntity()
	{
		const Token T = Next();
		EntityQuestion Result;
		Result.At = T.At;
		if (T.Is == Token::What::Id || (T.Is == Token::What::Number && T.Number.Type == Kind::Int && T.Number.Int > 0))
		{
			Result.Id = std::uint64_t(T.Number.Int);
		}
		else if (T.Is == Token::What::Name || T.Is == Token::What::Text)
		{
			Result.Name = T.Text;
			if (Peek().Is == Token::What::Id || (Peek().Is == Token::What::Number && Peek().Number.Type == Kind::Int && Peek().Number.Int > 0))
			{
				Result.Id = std::uint64_t(Next().Number.Int);
			}
		}
		else
		{
			Fail("expected an entity, found " + Describe(T), T.At, "write its number, its name in quotes, or its kind; `entities` lists them");
		}
		return Result;
	}

	Reference ParseReference(bool bWholeQuestion)
	{
		Reference Result;
		Result.At = Peek().At;
		if (++Depth > MaxDepth)
		{
			Fail("this is nested too deeply", Peek().At);
			return Result;
		}
		if (Peek().Is == Token::What::Id)
		{
			Result.Is = Reference::What::Id;
			Result.Id = std::uint64_t(Next().Number.Int);
			--Depth;
			return Result;
		}
		const bool bParentheses = TakeSymbol("(");
		if (TakeWord("first"))
		{
			Result.Is = Reference::What::First;
		}
		else if (TakeWord("last"))
		{
			Result.Is = Reference::What::Last;
		}
		else if (!bParentheses && !bWholeQuestion)
		{
			Fail("expected an event, found " + Describe(Peek()), Peek().At, "write #123, first damage, last damage, or (damage where amount > 50)");
		}
		Selection& Events = Result.Events.emplace_back();
		ParseTypes(Events);
		if (bParentheses || bWholeQuestion)
		{
			ParseClauses(Events, {"where", "for", "from", "to", "last", "within"});
		}
		if (bParentheses)
		{
			Expect(")", "')'");
		}
		--Depth;
		return Result;
	}

	void ParseClauses(Selection& Into, std::initializer_list<std::string_view> Allowed)
	{
		std::vector<std::string> Seen;
		while (Peek().Is != Token::What::End && !IsSymbol(")"))
		{
			const Token Clause = Next();
			const std::string Name = LowerCase(Clause.Text);
			if (Clause.Is != Token::What::Name || !OneOf(Name, ClauseNames))
			{
				const std::string Known = Clause.Is == Token::What::Name ? Suggest(Clause.Text, ClauseNames) : "";
				Fail("expected where, for, from, to, last, within, by, order by or limit, found " + Describe(Clause), Clause.At,
					Known.empty() ? "" : "did you mean '" + Known + "'?");
				return;
			}
			if (std::find(Allowed.begin(), Allowed.end(), Name) == Allowed.end())
			{
				Fail("'" + Name + "' cannot be used here", Clause.At);
				return;
			}
			if (std::find(Seen.begin(), Seen.end(), Name) != Seen.end())
			{
				Fail("'" + Name + "' is given twice", Clause.At);
				return;
			}
			Seen.push_back(Name);
			if (Name == "where")
			{
				Into.Where = ParseOr();
			}
			else if (Name == "for")
			{
				Into.For = ParseEntity();
			}
			else if (Name == "from" || Name == "to" || Name == "last")
			{
				Into.TimeAt = Clause.At;
				(Name == "from" ? Into.From : Name == "to" ? Into.To : Into.Last) = ParseTime();
			}
			else if (Name == "within")
			{
				Within& Near = Into.Near.emplace();
				Near.Seconds = ParseTime();
				const Token Side = Next();
				Near.Is = SameText(Side.Text, "after") ? Within::What::After : SameText(Side.Text, "around") ? Within::What::Around
					: Within::What::Before;
				if (Side.Is != Token::What::Name || (Near.Is == Within::What::Before && !SameText(Side.Text, "before")))
				{
					Fail("expected before, after or around, found " + Describe(Side), Side.At, "for example: within 10s before last crash");
				}
				Near.Of = ParseReference(false);
				if (TakeWord("same"))
				{
					Expect("entity", "'entity'");
					Near.bSameEntity = true;
				}
			}
			else if (Name == "by")
			{
				do
				{
					Into.By.push_back(ParseOperand(true));
				} while (TakeSymbol(","));
			}
			else if (Name == "order")
			{
				Expect("by", "'by'");
				Into.OrderAt = Peek().At;
				const bool bFunction = Peek().Is == Token::What::Name && IsSymbol("(", 1) && !IsWord("last") && !IsWord("own");
				if (bFunction)
				{
					Into.OrderBy = ParseAggregate().Label;
				}
				else
				{
					Into.OrderField = ParseOperand(false);
					Into.OrderBy = Into.OrderField->Label;
				}
				Into.bDescending = TakeWord("desc");
				if (!Into.bDescending)
				{
					TakeWord("asc");
				}
			}
			else
			{
				const Token Count = Next();
				if (Count.Number.Type != Kind::Int || Count.Is != Token::What::Number || Count.Number.Int < 0 || Count.Number.Int > 1000000)
				{
					Fail("expected a whole number up to 1000000, found " + Describe(Count), Count.At);
				}
				Into.Limit = std::size_t(Count.Number.Int);
			}
		}
	}

	Aggregate ParseAggregate()
	{
		const Token Name = Next();
		Aggregate Result;
		Result.Label = LowerCase(Name.Text);
		if (Name.Is == Token::What::Name && Result.Label == "count")
		{
			return Result;
		}
		static constexpr std::pair<std::string_view, Aggregate::What> Known[] = {{"sum", Aggregate::What::Sum},
			{"avg", Aggregate::What::Average}, {"min", Aggregate::What::Least}, {"max", Aggregate::What::Most},
			{"distinct", Aggregate::What::Distinct}, {"median", Aggregate::What::Percentile}};
		const auto Found = std::find_if(std::begin(Known), std::end(Known), [&](const auto& K) { return K.first == Result.Label; });
		const std::string_view Digits = std::string_view(Result.Label).substr(std::min<std::size_t>(1, Result.Label.size()));
		const bool bPercentile = Result.Label.starts_with("p") && (Digits.size() == 1 || Digits.size() == 2)
			&& std::all_of(Digits.begin(), Digits.end(), DigitChar);
		if (Name.Is != Token::What::Name || (Found == std::end(Known) && !bPercentile))
		{
			const std::string Meant = Name.Is == Token::What::Name ? Suggest(Name.Text, Functions) : "";
			Fail("expected count, sum, avg, min, max, median, distinct or a percentile such as p95, found " + Describe(Name), Name.At,
				Meant.empty() ? "" : "did you mean '" + Meant + "'?");
			return Result;
		}
		Result.Is = bPercentile ? Aggregate::What::Percentile : Found->second;
		Result.Percent = bPercentile ? std::atoi(std::string(Digits).c_str()) : 50;
		Expect("(", "'(' and a field", "for example: " + Result.Label + "(amount)");
		Result.Of = ParseOperand(false);
		Expect(")", "')'");
		Result.Label += "(" + Result.Of.Label + ")";
		return Result;
	}

	Expression ParseOr() { return ParseList("or", Expression::What::Or, &Parser::ParseAnd); }
	Expression ParseAnd() { return ParseList("and", Expression::What::And, &Parser::ParseUnary); }
	Expression ParseList(std::string_view Word, Expression::What Is, Expression (Parser::*Part)())
	{
		Expression First = (this->*Part)();
		if (!IsWord(Word))
		{
			return First;
		}
		Expression Result;
		Result.Is = Is;
		Result.At = First.At;
		Result.Parts.push_back(std::move(First));
		while (TakeWord(Word))
		{
			Result.Parts.push_back((this->*Part)());
		}
		return Result;
	}

	Expression ParseUnary()
	{
		Expression Result;
		Result.At = Peek().At;
		if (++Depth > MaxDepth)
		{
			Fail("this is nested too deeply", Peek().At);
		}
		else if (TakeWord("not"))
		{
			Result.Is = Expression::What::Not;
			Result.Parts.push_back(ParseUnary());
		}
		else if (TakeSymbol("("))
		{
			Result = ParseOr();
			Expect(")", "')'");
		}
		else if (IsWord("has") && IsSymbol("(", 1))
		{
			Next();
			Next();
			Result.Is = Expression::What::Has;
			Result.Operands.push_back(ParseOperand(false));
			Expect(")", "')'");
		}
		else
		{
			ParseComparison(Result);
		}
		--Depth;
		return Result;
	}

	void ParseComparison(Expression& Into)
	{
		Into.Operands.push_back(ParseOperand(false));
		static constexpr std::pair<std::string_view, Comparison> Known[] = {{"=", Comparison::Equal}, {"==", Comparison::Equal},
			{"!=", Comparison::NotEqual}, {"<>", Comparison::NotEqual}, {"<", Comparison::Less}, {"<=", Comparison::LessEqual},
			{">", Comparison::Greater}, {">=", Comparison::GreaterEqual}, {"~", Comparison::Contains}};
		for (const auto& [Symbol, How] : Known)
		{
			if (IsSymbol(Symbol))
			{
				Into.Is = Expression::What::Compare;
				Into.How = How;
				Into.At = Next().At;
				Into.Operands.push_back(ParseOperand(false));
				return;
			}
		}
		if (IsWord("in"))
		{
			Into.Is = Expression::What::In;
			Into.At = Next().At;
			Expect("(", "'('", "for example: weapon in ('knife', 'axe')");
			do
			{
				const Operand& Item = Into.Operands.emplace_back(ParseOperand(false));
				if (Item.Is != Operand::What::Constant)
				{
					Fail("a list holds only numbers and texts in quotes", Item.At);
				}
			} while (TakeSymbol(","));
			Expect(")", "')'");
		}
	}

	Operand ParseOperand(bool bGroupKey)
	{
		const Token T = Next();
		Operand Result;
		Result.At = T.At;
		Result.Label = T.Text;
		if (T.IsTime() || T.Is == Token::What::Id)
		{
			Result.Constant = T.Number;
		}
		else if (T.Is == Token::What::Text)
		{
			Result.Constant.Type = Kind::Text;
			Result.Text = T.Text;
		}
		else if (T.Is == Token::What::Name && (SameText(T.Text, "true") || SameText(T.Text, "false")))
		{
			Result.Constant = Value::OfBool(SameText(T.Text, "true"));
		}
		else if (T.Is == Token::What::Name && IsSymbol("("))
		{
			Next();
			ParseFunction(Result, T, bGroupKey);
		}
		else if (T.Is == Token::What::Name)
		{
			Result.Is = Operand::What::Field;
			Result.FieldName = T.Text;
			ParsePart(Result);
		}
		else
		{
			Fail("expected a field or a value, found " + Describe(T), T.At);
		}
		if (bGroupKey && Result.Is == Operand::What::Constant)
		{
			Fail("expected a field to group by, found " + Describe(T), T.At);
		}
		return Result;
	}

	void ParsePart(Operand& Into)
	{
		if (TakeSymbol("."))
		{
			const Token T = Next();
			static const std::vector<std::string> Known = {"x", "y", "z", "kind", "name"};
			if (T.Is != Token::What::Name || !OneOf(T.Text, Known))
			{
				Fail("expected x, y, z, kind or name after the dot, found " + Describe(T), T.At,
					"for the latest value of another event write last(" + Into.FieldName + "." + T.Text + ")");
			}
			Into.PartName = LowerCase(T.Text);
			Into.Label += "." + Into.PartName;
		}
	}

	void ParseFunction(Operand& Into, const Token& Name, bool bGroupKey)
	{
		if (bGroupKey && SameText(Name.Text, "bucket"))
		{
			Into.Is = Operand::What::Bucket;
			Into.Label = "bucket";
			const int Where = Peek().At;
			Into.Width = ParseTime();
			if (!(Into.Width >= 0.001))
			{
				Fail("a bucket is at least 1ms wide", Where);
			}
		}
		else if (SameText(Name.Text, "last") || SameText(Name.Text, "own"))
		{
			Into.Is = SameText(Name.Text, "last") ? Operand::What::Last : Operand::What::Own;
			const NamedAt Type = ParseTypeName();
			Expect(".", "'.' and a field", "for example: last(round.number)");
			const Token T = Next();
			if (T.Is != Token::What::Name)
			{
				Fail("expected a field, found " + Describe(T), T.At);
			}
			Into.TypeName = Type.Text;
			Into.FieldName = T.Text;
			Into.Label = LowerCase(Name.Text) + "(" + Type.Text + "." + T.Text;
			ParsePart(Into);
			Into.Label += ")";
		}
		else
		{
			Fail("there is no function '" + Name.Text + "' here", Name.At,
				bGroupKey ? "use last(type.field), own(type.field) or bucket(30s)" : "use last(type.field) or own(type.field)");
		}
		Expect(")", "')'");
	}

	std::vector<Token> Tokens;
	Problem& Error;
	std::size_t At = 0;
	int Depth = 0;
	std::string VerbName;
};
}

Problem Parse(std::string_view Text, Query& Into)
{
	Problem Error;
	if (Text.size() > 4096)
	{
		return {"the question is longer than 4096 bytes", 0, ""};
	}
	std::vector<Token> Tokens = Lexer(Text, Error).Run();
	if (!Error)
	{
		Parser(std::move(Tokens), Error).Run(Into);
	}
	return Error;
}
}
