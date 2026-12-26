#include "Core/QuestProgram.h"

#include <algorithm>
#include <charconv>
#include <initializer_list>
#include <map>
#include <set>

namespace reuse::questgraph
{
namespace
{
constexpr std::size_t MaxTextBytes = 1 << 20;
constexpr std::size_t MaxErrors = 50;
constexpr int MaxDepth = 40;
constexpr std::int64_t MaxNumber = 1'000'000;
constexpr std::int64_t MaxDurationMs = 24LL * 60 * 60 * 1000;
constexpr std::size_t MaxOfAKind = 1024;
constexpr std::size_t MaxNodesInCondition = 256;
constexpr std::size_t MaxReplacements = 32;
constexpr std::size_t MaxNameLetters = 64; // Unreal ends the program over a name of more than 1023
constexpr std::size_t MaxStringBytes = 1000;

enum class Kind : std::uint8_t { Word, Number, Duration, String, Symbol, End };

struct Token
{
	Kind Type = Kind::End;
	std::string Text;
	std::int64_t Number = 0; // milliseconds for a duration
	int Line = 0, Column = 0;
};
using Line = std::vector<Token>; // always ends with an End token

template <class C> bool HasSpaceFor(const C& Items) { return Items.size() < MaxOfAKind; }

bool IsReserved(std::string_view Word)
{
	static constexpr std::string_view Words[] = {"active", "all", "and", "any", "by", "count", "do", "done",
		"everyone", "failed", "false", "from", "if", "not", "of", "on", "only", "or", "player", "players", "quest",
		"random", "step", "times", "to", "true", "was", "when", "within"};
	return std::binary_search(std::begin(Words), std::end(Words), Word);
}

/** Letters that have to change to turn one word into the other. */
std::size_t Distance(std::string_view A, std::string_view B)
{
	std::vector<std::size_t> Row(B.size() + 1);
	for (std::size_t J = 0; J <= B.size(); ++J)
	{
		Row[J] = J;
	}
	for (std::size_t I = 1; I <= A.size(); ++I)
	{
		std::size_t Diagonal = Row[0];
		Row[0] = I;
		for (std::size_t J = 1; J <= B.size(); ++J)
		{
			const std::size_t Best = std::min({Row[J] + 1, Row[J - 1] + 1, Diagonal + (A[I - 1] != B[J - 1])});
			Diagonal = Row[J];
			Row[J] = Best;
		}
	}
	return Row[B.size()];
}

/** Splits the text into lines of tokens. A line that ends with a comma, `and`, `or` or an open bracket goes on. */
class Lexer
{
public:
	Lexer(std::string_view InText, std::vector<ParseError>& InErrors) : Text(InText), Errors(InErrors) {}

	std::vector<Line> Run()
	{
		std::vector<Line> Lines;
		Line Current;
		int Open = 0;
		const auto Finish = [&]
		{
			if (!Current.empty())
			{
				Current.push_back({Kind::End, "end of line", 0, LineNo, Column()});
				Lines.push_back(std::move(Current));
			}
			Current.clear();
			Open = 0;
		};
		while (At < Text.size())
		{
			const char C = Text[At];
			if (C == '\n')
			{
				const bool bGoesOn = !Current.empty() &&
					(Open > 0 || Current.back().Text == "," || (Current.back().Type == Kind::Word &&
						(Current.back().Text == "and" || Current.back().Text == "or")));
				if (!bGoesOn)
				{
					Finish();
				}
				++At;
				++LineNo;
				LineStart = At;
			}
			else if (C == '#')
			{
				while (At < Text.size() && Text[At] != '\n')
				{
					++At;
				}
			}
			else if (C == ' ' || C == '\t' || C == '\r')
			{
				++At;
			}
			else
			{
				Token T = Next();
				if (T.Type == Kind::End)
				{
					// An unreadable character: report it once and give up on the line.
					while (At < Text.size() && Text[At] != '\n')
					{
						++At;
					}
					Current.clear();
					Open = 0;
					continue;
				}
				Open += T.Type == Kind::Symbol ? (T.Text == "(") - (T.Text == ")") : 0;
				Current.push_back(std::move(T));
			}
		}
		Finish();
		return Lines;
	}

private:
	static bool IsLetter(char C) { return (C >= 'a' && C <= 'z') || (C >= 'A' && C <= 'Z') || C == '_'; }
	static bool IsDigit(char C) { return C >= '0' && C <= '9'; }

	int Column() const
	{
		int Characters = 1;
		for (std::size_t I = LineStart; I < At && I < Text.size(); ++I)
		{
			Characters += (Text[I] & 0xC0) != 0x80; // the later bytes of a UTF-8 character do not count
		}
		return Characters;
	}

	char Peek(std::size_t Ahead) const { return At + Ahead < Text.size() ? Text[At + Ahead] : '\0'; }

	Token Broken(const Token& T, std::string Message)
	{
		if (Errors.size() < MaxErrors)
		{
			Errors.push_back({T.Line, T.Column, std::move(Message)});
		}
		return {Kind::End, "", 0, T.Line, T.Column};
	}

	Token Next()
	{
		Token T{Kind::Symbol, "", 0, LineNo, Column()};
		const std::size_t From = At;
		if (IsLetter(Text[At]))
		{
			while (IsLetter(Peek(0)) || IsDigit(Peek(0)))
			{
				++At;
			}
			T.Type = Kind::Word;
			T.Text = Text.substr(From, At - From);
			return T;
		}
		if (IsDigit(Text[At]))
		{
			return NextNumber(T);
		}
		if (Text[At] == '"')
		{
			return NextString(T);
		}
		for (const std::string_view Symbol : {"..", "==", "!=", "<=", ">=", "+=", "-=", "<", ">", "=", "(", ")", ",",
				 ".", ":", "|", "-"})
		{
			if (Text.substr(At, Symbol.size()) == Symbol)
			{
				At += Symbol.size();
				T.Text = Symbol;
				return T;
			}
		}
		return Broken(T, "this character has no meaning here; text belongs in \"quotes\"");
	}

	Token NextNumber(Token T)
	{
		const std::size_t From = At;
		std::int64_t Whole = 0, Thousandths = 0, Scale = 100;
		bool bFraction = false;
		while (IsDigit(Peek(0)))
		{
			Whole = std::min<std::int64_t>(Whole * 10 + (Text[At++] - '0'), 1'000'000'000);
		}
		if (Peek(0) == '.' && IsDigit(Peek(1)))
		{
			bFraction = true;
			++At;
			while (IsDigit(Peek(0)))
			{
				Thousandths += Scale * (Text[At++] - '0');
				Scale /= 10;
			}
		}
		const char Suffix = Peek(0);
		if ((Suffix == 's' || Suffix == 'm' || Suffix == 'h') && !IsLetter(Peek(1)) && !IsDigit(Peek(1)))
		{
			++At;
			T.Type = Kind::Duration;
			T.Number = (Whole * 1000 + Thousandths) * (Suffix == 's' ? 1 : Suffix == 'm' ? 60 : 3600);
			if (T.Number <= 0 || T.Number > MaxDurationMs)
			{
				return Broken(T, "a time must be more than 0 and at most 24h");
			}
		}
		else if (IsLetter(Suffix))
		{
			return Broken(T, "write times as 90s, 1.5m or 2h, and names so that they start with a letter");
		}
		else if (bFraction)
		{
			return Broken(T, "only times can have a fraction");
		}
		else if (Whole > MaxNumber)
		{
			return Broken(T, "numbers go up to 1000000");
		}
		else
		{
			T.Type = Kind::Number;
			T.Number = Whole;
		}
		T.Text = Text.substr(From, At - From);
		return T;
	}

	Token NextString(Token T)
	{
		T.Type = Kind::String;
		for (++At; At < Text.size() && Text[At] != '\n'; ++At)
		{
			if (Text[At] == '"')
			{
				++At;
				return T.Text.size() <= MaxStringBytes ? T : Broken(T, "a text can have at most 1000 bytes");
			}
			if (Text[At] == '\\' && (Peek(1) == '"' || Peek(1) == '\\'))
			{
				++At;
			}
			if (static_cast<unsigned char>(Text[At]) >= ' ')
			{
				T.Text += Text[At];
			}
		}
		return Broken(T, "this text has no closing \"");
	}

	std::string_view Text;
	std::vector<ParseError>& Errors;
	std::size_t At = 0, LineStart = 0;
	int LineNo = 1;
};

/**
 * Two passes over the lines, so that names can be used before the line that declares them:
 * Declare() collects names, Define() reads everything else.
 */
class Parser
{
public:
	explicit Parser(std::string_view Text)
	{
		if (Text.starts_with("\xEF\xBB\xBF"))
		{
			Text.remove_prefix(3);
		}
		if (Text.size() > MaxTextBytes)
		{
			Errors.push_back({1, 1, "a quest file can have at most 1 MB"});
			return;
		}
		Lines = Lexer(Text, Errors).Run();
	}

	ParseResult Run()
	{
		AddBuiltIns();
		ForEachLine([this] { Declare(); });
		ForEachLine([this] { Define(); });
		if (Errors.empty() && P.Quests.empty())
		{
			Errors.push_back({1, 1, "there is no quest; start one with: quest my_quest \"Its title\""});
		}
		if (Errors.empty())
		{
			Finish();
		}
		std::stable_sort(Errors.begin(), Errors.end(), [](const ParseError& A, const ParseError& B)
			{ return std::pair(A.Line, A.Column) < std::pair(B.Line, B.Column); });
		// The same mistake seen by both passes counts once.
		Errors.erase(std::unique(Errors.begin(), Errors.end(), [](const ParseError& A, const ParseError& B)
			{ return A.Line == B.Line && A.Message == B.Message; }), Errors.end());
		ParseResult Result;
		if (Errors.empty())
		{
			Result.Quests = std::make_shared<const Program>(std::move(P));
		}
		Result.Errors = std::move(Errors);
		return Result;
	}

private:
	// ------------------------------------------------------------------ tokens

	template <class F> void ForEachLine(F&& Read)
	{
		CurQuest = CurStep = None;
		for (const Line& L : Lines)
		{
			Tokens = &L;
			Pos = 0;
			Read();
			if (Errors.size() >= MaxErrors)
			{
				return;
			}
		}
	}

	const Token& Now() const { return (*Tokens)[Pos]; }
	bool IsWord(std::string_view Word) const { return Now().Type == Kind::Word && Now().Text == Word; }
	bool IsSymbol(std::string_view Symbol) const { return Now().Type == Kind::Symbol && Now().Text == Symbol; }

	void Skip() { Pos += Pos + 1 < Tokens->size(); }

	bool TakeWord(std::string_view Word)
	{
		const bool bFound = IsWord(Word);
		Pos += bFound;
		return bFound;
	}

	bool TakeSymbol(std::string_view Symbol)
	{
		const bool bFound = IsSymbol(Symbol);
		Pos += bFound;
		return bFound;
	}

	bool Fail(const Token& At, std::string Message)
	{
		if (Errors.size() < MaxErrors)
		{
			Errors.push_back({At.Line, At.Column, std::move(Message)});
		}
		return false;
	}

	std::string Found() const
	{
		return Now().Type == Kind::End ? "the line ends here" :
			Now().Type == Kind::String ? "found a text" : "found " + Now().Text;
	}

	bool Expect(std::string_view What) { return Fail(Now(), "expected " + std::string(What) + ", " + Found()); }

	bool ExpectSymbol(std::string_view Symbol)
	{
		return TakeSymbol(Symbol) || Expect("'" + std::string(Symbol) + "'");
	}

	bool ExpectEnd() { return Now().Type == Kind::End || Expect("the end of the line"); }

	bool ReadName(std::string& Name, std::string_view What)
	{
		if (Now().Type != Kind::Word)
		{
			return Expect(What);
		}
		if (std::any_of(Now().Text.begin(), Now().Text.end(), [](char C) { return C >= 'A' && C <= 'Z'; }))
		{
			return Fail(Now(), "names are written in lower case: " + Now().Text);
		}
		if (Now().Text.size() > MaxNameLetters)
		{
			return Fail(Now(), "a name can have at most 64 letters");
		}
		if (IsReserved(Now().Text))
		{
			return Fail(Now(), Now().Text + " is a word of the format and cannot be a name");
		}
		Name = Now().Text;
		Skip();
		return true;
	}

	void ReadText(std::string& Text)
	{
		if (Now().Type == Kind::String)
		{
			Text = Now().Text;
			Skip();
		}
	}

	bool ReadWas(std::string& Was) { return !TakeWord("was") || ReadName(Was, "the former name"); }

	bool ReadDuration(std::int64_t& Ms)
	{
		if (Now().Type != Kind::Duration)
		{
			return Expect("a time such as 90s, 1.5m or 2h");
		}
		Ms = Now().Number;
		Skip();
		return true;
	}

	bool ReadNumber(std::int32_t& Number)
	{
		const bool bNegative = TakeSymbol("-");
		if (Now().Type != Kind::Number)
		{
			return Expect("a whole number");
		}
		Number = std::int32_t(bNegative ? -Now().Number : Now().Number);
		Skip();
		return true;
	}

	// ------------------------------------------------------------------ names

	/** Unreal has a name None, which means no name. It can be a value, but nothing can be called so. */
	bool IsUsable(const Token& At, const std::string& Name)
	{
		return Name != "none" || Fail(At, "none means nothing in Unreal, so it cannot be the name of this");
	}

	bool Unused(const Token& At, const std::string& Name)
	{
		if (!IsUsable(At, Name))
		{
			return false;
		}
		const auto [It, bNew] = Names.emplace(Name, At.Line);
		return bNew || Fail(At, Name + " is already the name of something else, on line " + std::to_string(It->second));
	}

	template <class T> std::vector<std::string> NamesOf(const std::vector<T>& Items) const
	{
		std::vector<std::string> Result;
		for (const T& Item : Items)
		{
			Result.push_back(Item.Name);
		}
		return Result;
	}

	bool ReadFactName(int& Fact)
	{
		const Token At = Now();
		std::string Name;
		if (!ReadName(Name, "the name of a fact"))
		{
			return false;
		}
		Fact = P.FindFact(Name);
		if (Fact != None)
		{
			return true;
		}
		if (P.FindEvent(Name) != None)
		{
			return Fail(At, Name + " is an event, not a fact; use it after `on`");
		}
		return Fail(At, "there is no fact " + Name + Suggest(Name, NamesOf(P.Facts)));
	}

	bool ReadEventName(int& Event)
	{
		const Token At = Now();
		std::string Name;
		if (!ReadName(Name, "the name of an event"))
		{
			return false;
		}
		Event = P.FindEvent(Name);
		if (Event != None)
		{
			return true;
		}
		if (P.FindFact(Name) != None)
		{
			return Fail(At, Name + " is a fact, not an event; use `when` to wait for a fact");
		}
		return Fail(At, "there is no event " + Name + Suggest(Name, NamesOf(P.Events)));
	}

	/** step, or quest.step, or quest when bAllowQuest. */
	bool ReadStepName(int& Step, int& Quest, bool bAllowQuest)
	{
		const Token At = Now();
		std::string Name;
		if (!ReadName(Name, "the name of a step"))
		{
			return false;
		}
		Step = None;
		Quest = P.FindQuest(Name);
		int In = CurQuest;
		if (Quest != None && TakeSymbol("."))
		{
			In = Quest;
			if (!ReadName(Name, "the name of a step"))
			{
				return false;
			}
		}
		else if (Quest != None)
		{
			return bAllowQuest || Fail(At, Name + " is a quest; a step is needed here");
		}
		Step = In == None ? None : P.FindStep(In, Name);
		std::vector<std::string> Known;
		for (const questgraph::Step& S : P.Steps)
		{
			if (S.Quest == In)
			{
				Known.push_back(S.Name);
			}
		}
		return Step != None || Fail(At, "there is no step " + Name + (In == None ? "; write quest.step here" :
			" in " + P.Quests[std::size_t(In)].Name + Suggest(Name, Known)));
	}

	/** The quest, step or event that the first pass found on this line. */
	template <class T> int OnLine(const std::vector<T>& Items) const
	{
		for (std::size_t I = 0; I < Items.size(); ++I)
		{
			if (Items[I].Line == Now().Line)
			{
				return int(I);
			}
		}
		return None;
	}

	void AddBuiltIns()
	{
		for (const char* Name : {"player_joined", "player_left"})
		{
			Event E;
			E.Name = Name;
			E.Label = Name[7] == 'j' ? "join the game" : "leave the game";
			E.bBuiltIn = E.bChance = true;
			P.Events.push_back(E);
			Names.emplace(Name, 0);
		}
		P.EventJoined = 0;
		P.EventLeft = 1;
	}

	// ------------------------------------------------------------------ first pass

	void Declare()
	{
		Prefix Words;
		if (!ReadPrefix(Words))
		{
			return;
		}
		if (TakeWord("fact"))
		{
			DeclareFact(Words);
		}
		else if (TakeWord("event"))
		{
			DeclareEvent(Words);
		}
		else if (TakeWord("quest"))
		{
			// A line with a mistake still opens its quest or step, so that one mistake is not reported many times.
			const Token At = Now();
			Quest Q;
			if (!HasSpaceFor(P.Quests))
			{
				Fail(At, "too many quests");
				return;
			}
			if (ReadName(Q.Name, "a name for the quest"))
			{
				Unused(At, Q.Name);
			}
			Q.Line = At.Line;
			Q.FirstStep = int(P.Steps.size());
			CurQuest = int(P.Quests.size());
			P.Quests.push_back(Q);
		}
		else if (TakeWord("step") && CurQuest != None)
		{
			const Token At = Now();
			Step S;
			if (!HasSpaceFor(P.Steps))
			{
				Fail(At, "too many steps");
				return;
			}
			if (ReadName(S.Name, "a name for the step") && IsUsable(At, S.Name) && P.FindStep(CurQuest, S.Name) != None)
			{
				Fail(At, "this quest already has a step " + S.Name);
			}
			S.Quest = CurQuest;
			S.Line = At.Line;
			P.Steps.push_back(S);
			++P.Quests[std::size_t(CurQuest)].NumSteps;
		}
	}

	struct Prefix
	{
		Token First;
		bool bWorld = false, bPlayer = false, bSecret = false, bChance = false;
		bool Any() const { return bWorld || bPlayer || bSecret || bChance; }
	};

	bool ReadPrefix(Prefix& Words)
	{
		Words.First = Now();
		for (;; Skip())
		{
			bool* Flag = IsWord("world") ? &Words.bWorld : IsWord("player") ? &Words.bPlayer :
				IsWord("secret") ? &Words.bSecret : IsWord("chance") ? &Words.bChance : nullptr;
			if (!Flag)
			{
				break;
			}
			*Flag = true;
		}
		return !Words.Any() || IsWord("fact") || IsWord("event") || Expect("fact or event");
	}

	/** Said behind an event or a fact of which the map has no trigger, because the game's code takes care of it. */
	bool ReadFromCode(bool& bFromCode)
	{
		bFromCode = TakeWord("from");
		return !bFromCode || TakeWord("code") || Expect("code, as in: from code");
	}

	/** [world] [player] [secret] [chance] fact NAME ["label"] [was OLD] : TYPE [= VALUE] [only rises|falls] [from code] */
	bool DeclareFact(const Prefix& Words)
	{
		Fact F;
		const Token At = Now();
		if (!ReadName(F.Name, "a name for the fact") || !Unused(At, F.Name))
		{
			return false;
		}
		F.Line = At.Line;
		F.bWorld = Words.bWorld;
		F.bPlayer = Words.bPlayer;
		F.bSecret = Words.bSecret;
		F.bChance = Words.bChance;
		F.Quest = CurQuest;
		ReadText(F.Label);
		if (F.bWorld && F.Quest != None)
		{
			return Fail(Words.First, "a world fact belongs above the first quest");
		}
		if (F.bChance && !F.bWorld)
		{
			return Fail(Words.First, "only a world fact can be left to chance");
		}
		if (!ReadWas(F.Was) || !ExpectSymbol(":") || !ReadType(F))
		{
			return false;
		}
		const Token Value = Now();
		F.Index = F.bPlayer ? P.NumPrivate : P.NumShared;
		if (!HasSpaceFor(P.Facts))
		{
			return Fail(At, "too many facts");
		}
		P.Facts.push_back(F);
		(F.bPlayer ? P.PrivateFacts : P.SharedFacts).push_back(int(P.Facts.size()) - 1);
		++(F.bPlayer ? P.NumPrivate : P.NumShared);
		Fact& Added = P.Facts.back();
		if (TakeSymbol("=") && !ReadValue(int(P.Facts.size()) - 1, Added.Default))
		{
			return false;
		}
		if (TakeWord("only"))
		{
			Added.Direction = TakeWord("rises") ? 1 : TakeWord("falls") ? -1 : 0;
			if (Added.Direction == 0)
			{
				return Expect("rises or falls");
			}
			if (!F.bWorld || F.Type == FactType::Choice)
			{
				return Fail(Value, "`only rises` and `only falls` are for world facts that are bool or a number");
			}
		}
		const Token From = Now();
		if (!ReadFromCode(Added.bFromCode))
		{
			return false;
		}
		if (Added.bFromCode && !F.bWorld)
		{
			return Fail(From, "`from code` is for world facts; the game cannot set any other");
		}
		return ExpectEnd();
	}

	/** bool, or 1..30, or red | green | blue */
	bool ReadType(Fact& F)
	{
		if (TakeWord("bool"))
		{
			return true;
		}
		if (Now().Type == Kind::Word)
		{
			F.Type = FactType::Choice;
			do
			{
				const Token At = Now();
				std::string Value;
				if (!ReadName(Value, "a value"))
				{
					return false;
				}
				if (std::find(F.Values.begin(), F.Values.end(), Value) != F.Values.end())
				{
					return Fail(At, Value + " is listed twice");
				}
				if (F.Values.size() >= 256)
				{
					return Fail(At, "a fact can have at most 256 values");
				}
				F.Values.push_back(Value);
			} while (TakeSymbol("|"));
			F.High = int(F.Values.size()) - 1;
			return F.Values.size() >= 2 || Fail(Now(), "expected bool, a range such as 0..10, or values such as red | blue");
		}
		F.Type = FactType::Int;
		const Token At = Now();
		if (!ReadNumber(F.Low) || !ExpectSymbol("..") || !ReadNumber(F.High))
		{
			return false;
		}
		F.Default = F.Low;
		return F.Low < F.High || Fail(At, "the second number of a range must be higher than the first");
	}

	bool DeclareEvent(const Prefix& Words)
	{
		Event E;
		const Token At = Now();
		if (!ReadName(E.Name, "a name for the event") || !Unused(At, E.Name))
		{
			return false;
		}
		if (Words.bPlayer || Words.bSecret)
		{
			return Fail(Words.First, "an event is raised by a player, or by the game if it is a `world event`");
		}
		if (Words.bChance && !Words.bWorld)
		{
			return Fail(Words.First, "only a world event can be left to chance");
		}
		if (!HasSpaceFor(P.Events))
		{
			return Fail(At, "too many events");
		}
		E.bWorld = Words.bWorld;
		E.bChance = Words.bChance;
		E.Line = At.Line;
		P.Events.push_back(E);
		return true;
	}

	// ------------------------------------------------------------------ second pass

	void Define()
	{
		Prefix Words;
		if (!ReadPrefix(Words))
		{
			return;
		}
		const Token First = Now();
		if (TakeWord("fact"))
		{
			return; // read completely by the first pass
		}
		if (TakeWord("event"))
		{
			DefineEvent();
		}
		else if (TakeWord("quest"))
		{
			CurStep = None;
			CurQuest = OnLine(P.Quests);
			if (CurQuest != None)
			{
				Skip();
				Quest& Q = P.Quests[std::size_t(CurQuest)];
				ReadText(Q.Title);
				if (ReadWas(Q.Was))
				{
					ExpectEnd();
				}
			}
		}
		else if (TakeWord("step"))
		{
			if (CurQuest == None)
			{
				Fail(First, "a step belongs below the quest line it is part of");
				return;
			}
			CurStep = OnLine(P.Steps);
			if (CurStep != None)
			{
				Skip();
				Step& S = P.Steps[std::size_t(CurStep)];
				ReadText(S.Title);
				if (ReadWas(S.Was))
				{
					ExpectEnd();
				}
			}
		}
		else if (TakeWord("players"))
		{
			DefinePlayers(First);
		}
		else if (TakeWord("rule"))
		{
			DefineRule();
		}
		else if (CurStep != None)
		{
			DefineStepLine(P.Steps[std::size_t(CurStep)], First);
		}
		else if (CurQuest != None)
		{
			DefineQuestLine(P.Quests[std::size_t(CurQuest)], First);
		}
		else
		{
			static const std::vector<std::string> Known{"players", "fact", "event", "rule", "quest", "world", "player",
				"secret", "chance"};
			Expect("players, fact, event, rule or quest" + Suggest(First.Text, Known));
		}
	}

	bool DefinePlayers(const Token& At)
	{
		if (bPlayersGiven || CurQuest != None)
		{
			return Fail(At, "give the number of players once, above the first quest");
		}
		bPlayersGiven = true;
		std::int32_t Low = 0, High = 0;
		const Token Number = Now();
		if (!ReadNumber(Low))
		{
			return false;
		}
		High = Low;
		if (TakeSymbol("..") && !ReadNumber(High))
		{
			return false;
		}
		if (Low < 1 || High < Low || High > MaxPlayers)
		{
			return Fail(Number, "the number of players goes from 1 to " + std::to_string(MaxPlayers));
		}
		P.MinPlayers = Low;
		P.MaxParty = High;
		return ExpectEnd();
	}

	bool DefineEvent()
	{
		const int Index = OnLine(P.Events);
		if (Index == None)
		{
			return false; // the first pass has reported it
		}
		Skip();
		Event& E = P.Events[std::size_t(Index)];
		ReadText(E.Label);
		return ReadFromCode(E.bFromCode) && ReadIf(E.If, !E.bWorld) && ExpectEnd();
	}

	bool DefineRule()
	{
		std::vector<int> Events;
		bool bActor = false;
		Rule R;
		R.Line = Now().Line;
		int If = None;
		if (!TakeWord("on"))
		{
			return Expect("on, as in: rule on EVENT if CONDITION do EFFECTS");
		}
		if (!ReadEvents(Events, bActor) || !ReadIf(If, bActor))
		{
			return false;
		}
		if (!TakeWord("do"))
		{
			return Expect("do and what changes");
		}
		if (!ReadEffects(R.Effects, bActor) || !ExpectEnd())
		{
			return false;
		}
		if (!HasSpaceFor(P.Rules))
		{
			return Fail((*Tokens)[0], "too many rules");
		}
		P.Rules.push_back(R);
		Listen(Events, {Reacts::Rule, int(P.Rules.size()) - 1, If});
		return true;
	}

	bool DefineQuestLine(Quest& Q, const Token& At)
	{
		if (TakeWord("start"))
		{
			if (Q.How != Start::AtOnce)
			{
				return Fail(At, "a quest starts in one way only");
			}
			if (TakeWord("when"))
			{
				Q.How = Start::When;
				return ReadCondition(Q.StartWhen, false) && ExpectEnd();
			}
			std::vector<int> Events;
			bool bActor = false;
			int If = None;
			if (!TakeWord("on"))
			{
				return Expect("when CONDITION or on EVENT");
			}
			Q.How = Start::Event;
			if (!ReadEvents(Events, bActor) || !ReadIf(If, bActor) || !ExpectEnd())
			{
				return false;
			}
			Listen(Events, {Reacts::QuestStart, CurQuest, If});
			return true;
		}
		if (TakeWord("fail"))
		{
			return Once(At, Q.FailWhen == None) && (TakeWord("when") || Expect("when CONDITION")) &&
				ReadCondition(Q.FailWhen, false) && ExpectEnd();
		}
		if (TakeWord("repeatable"))
		{
			Q.bRepeatable = true;
			return ExpectEnd();
		}
		if (TakeWord("reward"))
		{
			return ReadReward(Q.Rewards, None);
		}
		static const std::vector<std::string> Known{"start", "fail", "repeatable", "reward", "fact", "step"};
		return Fail(At, "a quest has start, fail, repeatable, reward, fact and step; found " + At.Text +
			Suggest(At.Text, Known));
	}

	bool Once(const Token& At, bool bFirst)
	{
		return bFirst || Fail(At, "this step already has such a line, or one that excludes it");
	}

	bool DefineStepLine(Step& S, const Token& At)
	{
		if (TakeWord("optional"))
		{
			S.bOptional = true;
			return ExpectEnd();
		}
		if (TakeWord("hidden"))
		{
			S.bHidden = true;
			return ExpectEnd();
		}
		if (TakeWord("after"))
		{
			return Once(At, S.After.empty()) && ReadAfter(S);
		}
		if (TakeWord("only"))
		{
			return Once(At, S.OnlyIf == None) && (TakeWord("if") || Expect("if CONDITION")) &&
				ReadCondition(S.OnlyIf, false) && ExpectEnd();
		}
		if (TakeWord("choice"))
		{
			std::string Name;
			if (!Once(At, S.Choice == None) || !ReadName(Name, "a name for the choice"))
			{
				return false;
			}
			Name = P.Quests[std::size_t(S.Quest)].Name + "." + Name;
			S.Choice = int(std::find(P.Choices.begin(), P.Choices.end(), Name) - P.Choices.begin());
			if (S.Choice == int(P.Choices.size()))
			{
				P.Choices.push_back(Name);
			}
			return ExpectEnd();
		}
		if (TakeWord("instead"))
		{
			int Quest = None;
			const Token Other = (*Tokens)[std::min(Pos + 1, Tokens->size() - 1)];
			if (!Once(At, S.InsteadOf == None) || !(TakeWord("of") || Expect("of STEP when CONDITION")) ||
				!ReadStepName(S.InsteadOf, Quest, false))
			{
				return false;
			}
			if (P.Steps[std::size_t(S.InsteadOf)].Quest != S.Quest || S.InsteadOf == CurStep)
			{
				return Fail(Other, "this must be another step of the same quest");
			}
			return (TakeWord("when") || Expect("when CONDITION")) && ReadCondition(S.InsteadWhen, false) && ExpectEnd();
		}
		if (TakeWord("on"))
		{
			return Once(At, S.Done == Trigger::Missing) && ReadTrigger(S);
		}
		if (TakeWord("when"))
		{
			S.Done = Once(At, S.Done == Trigger::Missing) ? Trigger::When : S.Done;
			return ReadCondition(S.When, false) && ExpectEnd();
		}
		if (TakeWord("wait"))
		{
			S.Done = Once(At, S.Done == Trigger::Missing) ? Trigger::Wait : S.Done;
			return ReadDuration(S.WaitMs) && ExpectEnd();
		}
		if (TakeWord("limit"))
		{
			return Once(At, S.LimitMs == 0) && ReadDuration(S.LimitMs) && ExpectEnd();
		}
		if (TakeWord("skip"))
		{
			return Once(At, S.SkipWhen == None) && (TakeWord("when") || Expect("when CONDITION")) &&
				ReadCondition(S.SkipWhen, false) && ExpectEnd();
		}
		if (TakeWord("fail"))
		{
			if (TakeWord("when"))
			{
				return Once(At, S.FailWhen == None) && ReadCondition(S.FailWhen, false) && ExpectEnd();
			}
			std::vector<int> Events;
			bool bActor = false;
			int If = None;
			if (!TakeWord("on"))
			{
				return Expect("when CONDITION or on EVENT");
			}
			if (!ReadEvents(Events, bActor) || !ReadIf(If, bActor) || !ExpectEnd())
			{
				return false;
			}
			S.bCanFailOnEvent = true;
			FailListeners.push_back({Events, {Reacts::StepFail, CurStep, If}});
			return true;
		}
		if (TakeWord("failure"))
		{
			return Once(At, S.Failure == OnFail::Missing) && ReadFailure(S);
		}
		if (TakeWord("do"))
		{
			Effects.push_back({CurStep, Tokens, Pos}); // read at the end, when it is known who acts
			return true;
		}
		if (TakeWord("reward"))
		{
			return ReadReward(S.Rewards, CurStep);
		}
		if (TakeWord("hint"))
		{
			if (Now().Type != Kind::String)
			{
				return Expect("a text in \"quotes\"");
			}
			S.Hints.push_back(Now().Text);
			Skip();
			return ExpectEnd();
		}
		static const std::vector<std::string> Known{"after", "choice", "do", "fail", "failure", "hidden", "hint",
			"instead", "limit", "on", "only", "optional", "reward", "skip", "wait", "when", "step"};
		return Fail(At, "a step cannot have a line that starts with " + (At.Text.empty() ? "this" : At.Text) +
			Suggest(At.Text, Known));
	}

	/** Commas mean all of them, `or` means any one of them. */
	bool ReadAfter(Step& S)
	{
		do
		{
			std::vector<int> AnyOf;
			do
			{
				const Token At = Now();
				int Other = None, Quest = None;
				if (!ReadStepName(Other, Quest, false))
				{
					return false;
				}
				if (P.Steps[std::size_t(Other)].Quest != S.Quest)
				{
					return Fail(At, "`after` is for steps of the same quest; use: only if done(quest.step)");
				}
				if (Other == CurStep)
				{
					return Fail(At, "a step cannot come after itself");
				}
				AnyOf.push_back(Other);
			} while (TakeWord("or"));
			S.After.push_back(AnyOf);
		} while (TakeSymbol(","));
		return ExpectEnd();
	}

	/** EVENT [or EVENT] [N times | by N players | by [N or] all players [except COND]] [within TIME] [if COND] */
	bool ReadTrigger(Step& S)
	{
		S.Done = Trigger::Event;
		std::vector<int> Events;
		bool bActor = false;
		int If = None;
		if (!ReadEvents(Events, bActor))
		{
			return false;
		}
		if (Now().Type == Kind::Number)
		{
			const Token At = Now();
			S.Times = int(Now().Number);
			Skip();
			if (!TakeWord("times"))
			{
				return Expect("times");
			}
			if (S.Times < 1 || S.Times > 1'000'000)
			{
				return Fail(At, "at least 1 times");
			}
		}
		if (IsWord("by"))
		{
			const Token At = Now();
			Skip();
			if (S.Times > 1)
			{
				return Fail(At, "a step counts either times or players, not both");
			}
			if (!bActor)
			{
				return Fail(At, "world events are not raised by players");
			}
			if (TakeWord("all"))
			{
				S.Crowd = MaxPlayers;
				S.bCrowdAtMostAll = true;
			}
			else
			{
				const Token Number = Now();
				std::int32_t Players = 0;
				if (!ReadNumber(Players))
				{
					return false;
				}
				if (Players < 2 || Players > MaxPlayers)
				{
					return Fail(Number, "from 2 to " + std::to_string(MaxPlayers) + " players; one is enough without `by`");
				}
				S.Crowd = Players;
				if (TakeWord("or"))
				{
					S.bCrowdAtMostAll = true;
					if (!TakeWord("all"))
					{
						return Expect("all, as in: by 3 or all players");
					}
				}
			}
			if (!TakeWord("players"))
			{
				return Expect("players");
			}
			const Token Except = Now();
			if (TakeWord("except"))
			{
				if (!S.bCrowdAtMostAll)
				{
					return Fail(Except, "`except` goes with `all players`; a fixed number of players has no exceptions");
				}
				if (!ReadCondition(S.Except, true))
				{
					return false;
				}
			}
			if (TakeWord("within") && !ReadDuration(S.WindowMs))
			{
				return false;
			}
		}
		bActorKnown[CurStep] = bActor && S.Crowd == 0;
		if (!ReadIf(If, bActor) || !ExpectEnd())
		{
			return false;
		}
		Listen(Events, {Reacts::StepDone, CurStep, If});
		return true;
	}

	/** retry [from STEP] | skip | ends quest, and optionally do EFFECTS */
	bool ReadFailure(Step& S)
	{
		if (TakeWord("retry"))
		{
			S.Failure = OnFail::Retry;
			if (TakeWord("from"))
			{
				const Token At = Now();
				int Quest = None;
				S.Failure = OnFail::RetryFrom;
				if (!ReadStepName(S.RetryFrom, Quest, false))
				{
					return false;
				}
				if (P.Steps[std::size_t(S.RetryFrom)].Quest != S.Quest)
				{
					return Fail(At, "this must be a step of the same quest");
				}
				RetryAt[CurStep] = At;
			}
		}
		else if (TakeWord("skip"))
		{
			S.Failure = OnFail::Skip;
		}
		else if (TakeWord("ends"))
		{
			S.Failure = OnFail::EndQuest;
			if (!TakeWord("quest"))
			{
				return Expect("quest");
			}
		}
		else
		{
			return Expect("retry, retry from STEP, skip or ends quest");
		}
		return (!TakeWord("do") || ReadEffects(S.FailEffects, false)) && ExpectEnd();
	}

	/** reward NAME [AMOUNT] [to player | to everyone] */
	bool ReadReward(std::vector<int>& Into, int Step)
	{
		Reward R;
		R.Line = Now().Line;
		R.Quest = CurQuest;
		R.Step = Step;
		const Token NameAt = Now();
		if (!ReadName(R.Name, "the name of the reward") || !IsUsable(NameAt, R.Name))
		{
			return false;
		}
		if (Now().Type == Kind::Number)
		{
			R.Amount = std::int32_t(Now().Number);
			if (R.Amount == 0)
			{
				return Fail(Now(), "an amount is at least 1");
			}
			Skip();
		}
		if (TakeWord("to"))
		{
			const Token At = Now();
			if (TakeWord("player"))
			{
				R.bToActor = true;
				ActorRewards.push_back({Step, At});
			}
			else if (!TakeWord("everyone"))
			{
				return Expect("player or everyone");
			}
		}
		if (!HasSpaceFor(P.Rewards))
		{
			return Fail((*Tokens)[0], "too many rewards");
		}
		Into.push_back(int(P.Rewards.size()));
		P.Rewards.push_back(R);
		return ExpectEnd();
	}

	/** bActor becomes true when every one of them is raised by a player. */
	bool ReadEvents(std::vector<int>& Events, bool& bActor)
	{
		bActor = true;
		do
		{
			const Token At = Now();
			int Event = None;
			if (!ReadEventName(Event))
			{
				return false;
			}
			if (std::find(Events.begin(), Events.end(), Event) != Events.end())
			{
				return Fail(At, "this event is listed twice");
			}
			Events.push_back(Event);
			bActor = bActor && !P.Events[std::size_t(Event)].bWorld;
		} while (TakeWord("or"));
		return true;
	}

	void Listen(const std::vector<int>& Events, const Listener& L)
	{
		for (const int Event : Events)
		{
			P.Events[std::size_t(Event)].Listeners.push_back(L);
		}
	}

	/** NAME = VALUE, NAME += N, NAME -= N or NAME = random, where NAME may start with player. or everyone. */
	bool ReadEffects(std::vector<Effect>& Into, bool bActor)
	{
		do
		{
			Effect E;
			const Token At = Now();
			if (IsWord("player") || IsWord("everyone"))
			{
				E.Who = IsWord("player") ? Target::Actor : Target::Everyone;
				Skip();
				if (E.Who == Target::Actor && !bActor)
				{
					return Fail(At, "no single player acts here; use everyone.");
				}
				if (!ExpectSymbol("."))
				{
					return false;
				}
			}
			const Token NameAt = Now();
			if (!ReadFactName(E.Fact))
			{
				return false;
			}
			const Fact& F = P.Facts[std::size_t(E.Fact)];
			if (F.bWorld)
			{
				return Fail(NameAt, F.Name + " is a world fact; only the game changes it");
			}
			if (F.bPlayer != (E.Who != Target::Shared))
			{
				return Fail(NameAt, F.bPlayer ? F.Name + " belongs to each player; write player." + F.Name +
					" or everyone." + F.Name : F.Name + " is shared, so it has no player");
			}
			const Token Operator = Now();
			if (TakeSymbol("="))
			{
				E.How = TakeWord("random") ? Change::Random : Change::Set;
				if (E.How == Change::Set && !ReadValue(E.Fact, E.Number))
				{
					return false;
				}
			}
			else if (IsSymbol("+=") || IsSymbol("-="))
			{
				Skip();
				E.How = Change::Add;
				if (F.Type != FactType::Int)
				{
					return Fail(Operator, F.Name + " is not a number");
				}
				if (!ReadNumber(E.Number))
				{
					return false;
				}
				E.Number = Operator.Text == "-=" ? -E.Number : E.Number;
			}
			else
			{
				return Expect("=, += or -=");
			}
			Into.push_back(E);
		} while (TakeSymbol(","));
		return true;
	}

	/** A value of this fact. */
	bool ReadValue(int FactIndex, std::int32_t& Value)
	{
		const Fact& F = P.Facts[std::size_t(FactIndex)];
		const Token At = Now();
		if (F.Type == FactType::Int)
		{
			if (!ReadNumber(Value))
			{
				return false;
			}
			return (Value >= F.Low && Value <= F.High) || Fail(At, F.Name + " only goes from " +
				std::to_string(F.Low) + " to " + std::to_string(F.High));
		}
		if (At.Type == Kind::Word && P.ParseValue(FactIndex, At.Text, Value))
		{
			Skip();
			return true;
		}
		return F.Type == FactType::Bool ? Expect("true or false") :
			Fail(At, "expected a value of " + F.Name + ", " + Found() + Suggest(At.Text, F.Values));
	}

	// ------------------------------------------------------------------ conditions

	bool ReadIf(int& Root, bool bActor) { return !TakeWord("if") || ReadCondition(Root, bActor); }

	bool ReadCondition(int& Root, bool bActor)
	{
		bActorHere = bActor;
		bInPlayers = false;
		Depth = 0;
		FirstNode = P.Nodes.size();
		return ReadOr(Root);
	}

	int Add(const Node& N)
	{
		P.Nodes.push_back(N);
		return int(P.Nodes.size()) - 1;
	}

	Node NodeAt(const Token& At, Op What) const
	{
		Node N;
		N.Kind = What;
		N.Line = At.Line;
		N.Column = At.Column;
		return N;
	}

	int Join(const Token& At, Op What, int Left, int Right)
	{
		Node N = NodeAt(At, What);
		N.Left = Left;
		N.Right = Right;
		return Add(N);
	}

	bool ReadOr(int& Root)
	{
		if (++Depth > MaxDepth)
		{
			return Fail(Now(), "this condition is nested too deeply");
		}
		bool bOk = ReadAnd(Root);
		while (bOk && IsWord("or"))
		{
			const Token At = Now();
			int Right = None;
			Skip();
			bOk = ReadAnd(Right);
			Root = bOk ? Join(At, Op::Or, Root, Right) : Root;
		}
		--Depth;
		return bOk;
	}

	bool ReadAnd(int& Root)
	{
		bool bOk = ReadNot(Root);
		while (bOk && IsWord("and"))
		{
			const Token At = Now();
			int Right = None;
			Skip();
			bOk = ReadNot(Right);
			Root = bOk ? Join(At, Op::And, Root, Right) : Root;
		}
		return bOk;
	}

	bool ReadNot(int& Root)
	{
		const Token At = Now();
		if (P.Nodes.size() - FirstNode > MaxNodesInCondition)
		{
			return Fail(At, "this condition is too long");
		}
		if (!TakeWord("not"))
		{
			return ReadPrimary(Root);
		}
		if (++Depth > MaxDepth)
		{
			return Fail(At, "this condition is nested too deeply");
		}
		int Inner = None;
		if (!ReadNot(Inner))
		{
			return false;
		}
		--Depth;
		Root = Join(At, Op::Not, Inner, None);
		return true;
	}

	bool ReadCompare(Cmp& Compare)
	{
		static constexpr std::pair<std::string_view, Cmp> Known[] = {{"==", Cmp::Eq}, {"!=", Cmp::Ne},
			{"<", Cmp::Lt}, {"<=", Cmp::Le}, {">", Cmp::Gt}, {">=", Cmp::Ge}};
		for (const auto& [Text, Value] : Known)
		{
			if (TakeSymbol(Text))
			{
				Compare = Value;
				return true;
			}
		}
		return IsSymbol("=") ? Fail(Now(), "compare with ==") : Expect("a comparison such as ==");
	}

	bool ReadPrimary(int& Root)
	{
		const Token At = Now();
		if (TakeSymbol("("))
		{
			return ReadOr(Root) && ExpectSymbol(")");
		}
		if (IsWord("any") || IsWord("all") || IsWord("count"))
		{
			Node N = NodeAt(At, IsWord("any") ? Op::Any : IsWord("all") ? Op::All : Op::Count);
			Skip();
			if (bInPlayers)
			{
				return Fail(At, "any, all and count cannot be inside one another");
			}
			if (!ExpectSymbol("("))
			{
				return false;
			}
			bInPlayers = true;
			const bool bOk = ReadOr(N.Left) && ExpectSymbol(")");
			bInPlayers = false;
			if (!bOk)
			{
				return false;
			}
			if (N.Kind == Op::Count)
			{
				if (!ReadCompare(N.Compare))
				{
					return false;
				}
				N.bAgainstAll = TakeWord("players");
				if (!N.bAgainstAll && !ReadNumber(N.Number))
				{
					return false;
				}
			}
			Root = Add(N);
			return true;
		}
		if (TakeWord("players"))
		{
			Node N = NodeAt(At, Op::PlayerCount);
			if (!ReadCompare(N.Compare) || !ReadNumber(N.Number))
			{
				return false;
			}
			Root = Add(N);
			return true;
		}
		if (IsWord("done") || IsWord("active") || IsWord("failed"))
		{
			const std::string Word = At.Text;
			Skip();
			int Step = None, Quest = None;
			if (!ExpectSymbol("(") || !ReadStepName(Step, Quest, true) || !ExpectSymbol(")"))
			{
				return false;
			}
			if (Word == "failed" && Step != None)
			{
				return Fail(At, "only a quest can have failed; a failed step is tried again or skipped");
			}
			Node N = NodeAt(At, Step != None ? (Word == "done" ? Op::StepDone : Op::StepActive) :
				Word == "done" ? Op::QuestDone : Word == "active" ? Op::QuestActive : Op::QuestFailed);
			N.A = Step != None ? Step : Quest;
			Root = Add(N);
			return true;
		}
		if (IsWord("true") || IsWord("false") || Now().Type != Kind::Word)
		{
			return Expect("a condition");
		}
		return ReadFactCondition(Root, At);
	}

	bool ReadOperand(int& FactIndex)
	{
		const Token At = Now();
		const bool bPlayer = TakeWord("player");
		if (bPlayer && !bActorHere && !bInPlayers)
		{
			return Fail(At, "no single player acts here; use any(...), all(...) or count(...)");
		}
		if ((bPlayer && !ExpectSymbol(".")) || !ReadFactName(FactIndex))
		{
			return false;
		}
		const Fact& F = P.Facts[std::size_t(FactIndex)];
		return F.bPlayer == bPlayer || Fail(At, F.bPlayer ? F.Name + " belongs to each player; write player." + F.Name :
			F.Name + " is shared, so it has no player");
	}

	bool ReadFactCondition(int& Root, const Token& At)
	{
		Node N = NodeAt(At, Op::Value);
		if (!ReadOperand(N.A))
		{
			return false;
		}
		const FactType Type = P.Facts[std::size_t(N.A)].Type;
		const Token Operator = Now();
		if (Operator.Type != Kind::Symbol || Operator.Text == ")" || Operator.Text == ",")
		{
			if (Type != FactType::Bool)
			{
				return Expect("a comparison such as ==");
			}
			N.Number = 1;
			Root = Add(N);
			return true;
		}
		if (!ReadCompare(N.Compare))
		{
			return false;
		}
		if (Type != FactType::Int && N.Compare != Cmp::Eq && N.Compare != Cmp::Ne)
		{
			return Fail(Operator, "only numbers can be compared this way");
		}
		std::int32_t Ignored = 0;
		const bool bIsFact = IsWord("player") || (Now().Type == Kind::Word && !P.ParseValue(N.A, Now().Text, Ignored) &&
			P.FindFact(Now().Text) != None);
		if (bIsFact)
		{
			const Token Second = Now();
			if (!ReadOperand(N.B))
			{
				return false;
			}
			const Fact &A = P.Facts[std::size_t(N.A)], &B = P.Facts[std::size_t(N.B)];
			if (A.Type != B.Type || A.Values != B.Values)
			{
				return Fail(Second, A.Name + " and " + B.Name + " have different kinds of values");
			}
			N.Kind = Op::Pair;
		}
		else if (Type == FactType::Int)
		{
			// Comparing with a number outside the range is allowed here; the checker finds it if it never holds.
			if (!ReadNumber(N.Number))
			{
				return false;
			}
		}
		else if (!ReadValue(N.A, N.Number))
		{
			return false;
		}
		Root = Add(N);
		return true;
	}

	// ------------------------------------------------------------------ the whole file

	/** The first word of a line. */
	const Token& At(int LineNumber) const
	{
		return std::lower_bound(Lines.begin(), Lines.end(), LineNumber, [](const Line& L, int Number) { return L[0].Line < Number; })->front();
	}

	void Finish()
	{
		for (const PendingEffects& E : Effects)
		{
			Tokens = E.Tokens;
			Pos = E.Pos;
			Step& S = P.Steps[std::size_t(E.Step)];
			const auto Known = bActorKnown.find(E.Step);
			if (ReadEffects(S.Effects, Known != bActorKnown.end() && Known->second))
			{
				ExpectEnd();
			}
		}
		for (const auto& [Step, Where] : ActorRewards)
		{
			const auto Known = bActorKnown.find(Step);
			if (Known == bActorKnown.end() || !Known->second)
			{
				Fail(Where, "no single player finishes this; use everyone");
			}
		}
		// Done listens before failed, so that an event which does both finishes the step.
		for (const auto& [Events, L] : FailListeners)
		{
			Listen(Events, L);
		}
		LinkAlternatives();
		for (std::size_t I = 0; I < P.Steps.size(); ++I)
		{
			ValidateStep(P.Steps[I]);
		}
		for (const Quest& Q : P.Quests)
		{
			ValidateQuest(Q);
		}
		if (Errors.empty())
		{
			FindCircles();
		}
		if (Errors.empty())
		{
			FindResets();
			FindReaders();
		}
	}

	void ValidateStep(const Step& S)
	{
		if (P.FindQuest(S.Name) != None)
		{
			Fail(At(S.Line), S.Name + " is the name of a quest, so a step cannot have it");
		}
		if (S.Done == Trigger::Missing)
		{
			Fail(At(S.Line), "step " + S.Name + " needs one line that finishes it: on EVENT, when CONDITION or wait TIME");
		}
		if (S.Done == Trigger::Wait && S.LimitMs > 0)
		{
			Fail(At(S.Line), "step " + S.Name + " has both wait and limit; whichever is shorter always wins, so remove one");
		}
		const bool bCanFail = S.LimitMs > 0 || S.FailWhen != None || S.bCanFailOnEvent;
		if (bCanFail && S.Failure == OnFail::Missing)
		{
			Fail(At(S.Line), "step " + S.Name + " can fail, so say what happens then: failure retry, "
				"failure retry from STEP, failure skip or failure ends quest");
		}
		if (!bCanFail && S.Failure != OnFail::Missing)
		{
			Fail(At(S.Line), "step " + S.Name + " says what a failure does but has no limit, fail when or fail on");
		}
	}

	void ValidateQuest(const Quest& Q)
	{
		bool bRequired = false;
		for (int S = Q.FirstStep; S < Q.FirstStep + Q.NumSteps; ++S)
		{
			bRequired = bRequired || !P.Steps[std::size_t(S)].bOptional;
		}
		if (!bRequired)
		{
			Fail(At(Q.Line), "quest " + Q.Name + " needs at least one step that is not optional");
		}
		if (Q.bRepeatable && Q.How != Start::Event)
		{
			Fail(At(Q.Line), "a repeatable quest needs a `start on EVENT` line, or it would start again at once");
		}
	}

	/** Gives the steps joined by `instead of` one place in the quest, and closes rivals. */
	void LinkAlternatives()
	{
		std::map<int, std::vector<int>> Groups; // the step that can be replaced, then its replacements
		for (int S = 0; S < int(P.Steps.size()); ++S)
		{
			Step& Mine = P.Steps[std::size_t(S)];
			if (Mine.InsteadOf == None || Mine.InsteadWhen == None)
			{
				continue;
			}
			const Step& Base = P.Steps[std::size_t(Mine.InsteadOf)];
			if (Base.InsteadOf != None)
			{
				Fail(At(Mine.Line), "step " + Mine.Name + " must be instead of " +
					P.Steps[std::size_t(Base.InsteadOf)].Name + ", the step that " + Base.Name + " can replace");
				continue;
			}
			if (Mine.Choice != None)
			{
				Fail(At(Mine.Line), "step " + Mine.Name + " takes over the choice of the step it replaces; remove its own");
				continue;
			}
			Mine.Choice = Base.Choice;
			Mine.bOptional = Mine.bOptional || Base.bOptional;
			if (Mine.After.empty())
			{
				Mine.After = Base.After;
			}
			std::vector<int>& Others = Groups[Mine.InsteadOf];
			Others.push_back(S);
			if (Others.size() > MaxReplacements)
			{
				Fail(At(Mine.Line), "too many steps replace " + Base.Name);
				return;
			}
		}
		const auto Both = [this](int A, int B) { return A == None ? B : B == None ? A : Join(At(P.Nodes[std::size_t(A)].Line), Op::And, A, B); };
		for (const auto& [Base, Others] : Groups)
		{
			// The first replacement whose condition holds is on offer, or else the original step.
			int NoneSoFar = None;
			for (const int Other : Others)
			{
				Step& S = P.Steps[std::size_t(Other)];
				S.OnlyIf = Both(S.OnlyIf, Both(S.InsteadWhen, NoneSoFar));
				NoneSoFar = Both(NoneSoFar, Join(At(S.Line), Op::Not, S.InsteadWhen, None));
			}
			Step& Original = P.Steps[std::size_t(Base)];
			Original.OnlyIf = Both(Original.OnlyIf, NoneSoFar);
			std::vector<int> All = Others;
			All.push_back(Base);
			for (const int A : All)
			{
				for (const int B : All)
				{
					if (A != B)
					{
						P.Steps[std::size_t(A)].Stand.push_back(B);
					}
				}
			}
			for (Step& S : P.Steps)
			{
				for (std::vector<int>& AnyOf : S.After)
				{
					if (std::find(AnyOf.begin(), AnyOf.end(), Base) != AnyOf.end())
					{
						AnyOf.insert(AnyOf.end(), Others.begin(), Others.end());
					}
				}
			}
		}
		for (std::size_t A = 0; A < P.Steps.size(); ++A)
		{
			Step& S = P.Steps[A];
			S.Rivals = S.Stand;
			for (std::size_t B = 0; B < P.Steps.size() && S.Choice != None; ++B)
			{
				if (A != B && P.Steps[B].Choice == S.Choice &&
					std::find(S.Rivals.begin(), S.Rivals.end(), int(B)) == S.Rivals.end())
				{
					S.Rivals.push_back(int(B));
				}
			}
			for (std::vector<int>& AnyOf : S.After)
			{
				std::sort(AnyOf.begin(), AnyOf.end());
				AnyOf.erase(std::unique(AnyOf.begin(), AnyOf.end()), AnyOf.end());
				for (const int Other : AnyOf)
				{
					std::vector<int>& Followers = P.Steps[std::size_t(Other)].Followers;
					if (Followers.empty() || Followers.back() != int(A))
					{
						Followers.push_back(int(A));
					}
				}
			}
		}
	}

	void FindCircles()
	{
		std::vector<int> Waiting(P.Steps.size());
		std::vector<int> Ready;
		std::vector<std::set<int>> Before(P.Steps.size());
		for (std::size_t S = 0; S < P.Steps.size(); ++S)
		{
			for (const std::vector<int>& AnyOf : P.Steps[S].After)
			{
				Before[S].insert(AnyOf.begin(), AnyOf.end());
			}
			Waiting[S] = int(Before[S].size());
			if (Waiting[S] == 0)
			{
				Ready.push_back(int(S));
			}
		}
		while (!Ready.empty())
		{
			const int S = Ready.back();
			Ready.pop_back();
			for (const int Follower : P.Steps[std::size_t(S)].Followers)
			{
				if (Before[std::size_t(Follower)].count(S) && --Waiting[std::size_t(Follower)] == 0)
				{
					Ready.push_back(Follower);
				}
			}
		}
		for (std::size_t S = 0; S < P.Steps.size(); ++S)
		{
			if (Waiting[S] > 0)
			{
				Fail(At(P.Steps[S].Line), "step " + P.Steps[S].Name + " comes after a step that itself waits for it");
				return;
			}
		}
	}

	/** Going back to a step opens it, everything that followed from it, and the choices made there. */
	void FindResets()
	{
		for (std::size_t I = 0; I < P.Steps.size(); ++I)
		{
			Step& S = P.Steps[I];
			if (S.Failure != OnFail::RetryFrom)
			{
				continue;
			}
			std::set<int> Seen{S.RetryFrom};
			std::vector<int> Open{S.RetryFrom};
			while (!Open.empty())
			{
				const Step& T = P.Steps[std::size_t(Open.back())];
				Open.pop_back();
				for (const std::vector<int>* Next : {&T.Followers, &T.Rivals})
				{
					for (const int Other : *Next)
					{
						if (Seen.insert(Other).second)
						{
							Open.push_back(Other);
						}
					}
				}
			}
			if (!Seen.count(int(I)))
			{
				Fail(RetryAt[int(I)], P.Steps[std::size_t(S.RetryFrom)].Name + " does not come before " + S.Name +
					", so going back to it would not open " + S.Name + " again");
			}
			S.Resets.assign(Seen.begin(), Seen.end());
		}
	}

	void FindReaders()
	{
		P.FactReaders.resize(P.Facts.size());
		P.StepReaders.resize(P.Steps.size());
		P.QuestReaders.resize(P.Quests.size());
		P.UnitOfStep.resize(P.Steps.size());
		for (int Q = 0; Q < int(P.Quests.size()); ++Q)
		{
			const Quest& Mine = P.Quests[std::size_t(Q)];
			for (int S = Mine.FirstStep; S < Mine.FirstStep + Mine.NumSteps; ++S)
			{
				P.UnitOfStep[std::size_t(S)] = int(P.Units.size());
				P.Units.push_back({Q, S});
			}
			P.UnitOfQuest.push_back(int(P.Units.size()));
			P.Units.push_back({Q, None});
		}
		for (int U = 0; U < int(P.Units.size()); ++U)
		{
			const Unit& Mine = P.Units[std::size_t(U)];
			const auto Reads = [this, U](int Root)
			{
				const auto AddTo = [U](std::vector<int>& Readers)
				{
					if (Readers.empty() || Readers.back() != U)
					{
						Readers.push_back(U);
					}
				};
				VisitCondition(P, Root, [&](const Node& N)
				{
					switch (N.Kind)
					{
					case Op::Pair: AddTo(P.FactReaders[std::size_t(N.B)]); [[fallthrough]];
					case Op::Value: AddTo(P.FactReaders[std::size_t(N.A)]); break;
					case Op::StepDone:
					case Op::StepActive: AddTo(P.StepReaders[std::size_t(N.A)]); break;
					case Op::QuestDone:
					case Op::QuestActive:
					case Op::QuestFailed: AddTo(P.QuestReaders[std::size_t(N.A)]); break;
					case Op::PlayerCount:
					case Op::Any:
					case Op::All:
					case Op::Count: AddTo(P.PlayerReaders); break;
					default: break;
					}
				});
			};
			if (Mine.Step == None)
			{
				Reads(P.Quests[std::size_t(Mine.Quest)].StartWhen);
				Reads(P.Quests[std::size_t(Mine.Quest)].FailWhen);
				continue;
			}
			const Step& S = P.Steps[std::size_t(Mine.Step)];
			for (const int Root : {S.SkipWhen, S.OnlyIf, S.When, S.FailWhen, S.Except})
			{
				Reads(Root);
			}
			if (S.Crowd > 0 && (P.PlayerReaders.empty() || P.PlayerReaders.back() != U))
			{
				P.PlayerReaders.push_back(U);
			}
		}
	}

	struct PendingEffects
	{
		int Step;
		const Line* Tokens;
		std::size_t Pos;
	};

	Program P;
	std::vector<ParseError> Errors;
	std::vector<Line> Lines;
	const Line* Tokens = nullptr;
	std::size_t Pos = 0;
	int CurQuest = None, CurStep = None;
	std::map<std::string, int> Names; // every name of a fact, event or quest, with its line
	std::vector<PendingEffects> Effects;
	std::vector<std::pair<std::vector<int>, Listener>> FailListeners;
	std::vector<std::pair<int, Token>> ActorRewards;
	std::map<int, bool> bActorKnown;
	std::map<int, Token> RetryAt;
	bool bPlayersGiven = false, bActorHere = false, bInPlayers = false;
	int Depth = 0;
	std::size_t FirstNode = 0;
};

template <class T> int IndexOf(const std::vector<T>& Items, std::string_view Name)
{
	for (std::size_t I = 0; I < Items.size(); ++I)
	{
		if (Items[I].Name == Name)
		{
			return int(I);
		}
	}
	return None;
}
}

ParseResult Parse(std::string_view Text) { return Parser(Text).Run(); }

std::string Suggest(std::string_view Wrong, const std::vector<std::string>& Names)
{
	std::string Best;
	std::size_t BestDistance = Wrong.size() / 3 + 2;
	for (const std::string& Name : Names)
	{
		if (Wrong.size() <= MaxNameLetters && Distance(Wrong, Name) < BestDistance)
		{
			BestDistance = Distance(Wrong, Name);
			Best = Name;
		}
	}
	return Best.empty() ? "" : "; did you mean " + Best + "?";
}

int Program::FindFact(std::string_view Name) const { return IndexOf(Facts, Name); }
int Program::FindEvent(std::string_view Name) const { return IndexOf(Events, Name); }
int Program::FindQuest(std::string_view Name) const { return IndexOf(Quests, Name); }

int Program::FindStep(int Quest, std::string_view Name) const
{
	for (std::size_t I = 0; I < Steps.size(); ++I)
	{
		if (Steps[I].Quest == Quest && Steps[I].Name == Name)
		{
			return int(I);
		}
	}
	return None;
}

std::string Program::ValueText(int Fact, std::int32_t Value) const
{
	const questgraph::Fact& F = Facts[std::size_t(Fact)];
	return F.Type == FactType::Bool ? (Value ? "true" : "false") :
		F.Type == FactType::Choice && Value >= 0 && Value <= F.High ? F.Values[std::size_t(Value)] : std::to_string(Value);
}

bool Program::ParseValue(int Fact, std::string_view Text, std::int32_t& Value) const
{
	const questgraph::Fact& F = Facts[std::size_t(Fact)];
	if (F.Type == FactType::Bool)
	{
		Value = Text == "true";
		return Text == "true" || Text == "false";
	}
	if (F.Type == FactType::Choice)
	{
		const auto It = std::find(F.Values.begin(), F.Values.end(), Text);
		Value = std::int32_t(It - F.Values.begin());
		return It != F.Values.end();
	}
	std::int64_t Number = 0;
	const auto [End, Error] = std::from_chars(Text.data(), Text.data() + Text.size(), Number);
	Value = std::int32_t(std::clamp<std::int64_t>(Number, F.Low, F.High));
	return Error == std::errc() && End == Text.data() + Text.size();
}

std::string Program::ConditionText(int Root) const
{
	if (Root == None)
	{
		return "";
	}
	static constexpr const char* Signs[] = {" == ", " != ", " < ", " <= ", " > ", " >= "};
	const Node& N = Nodes[std::size_t(Root)];
	const auto FactText = [this](int F) { return (Facts[std::size_t(F)].bPlayer ? "player." : "") + Facts[std::size_t(F)].Name; };
	const auto StepText = [this](int S) { return Quests[std::size_t(Steps[std::size_t(S)].Quest)].Name + "." + Steps[std::size_t(S)].Name; };
	const auto Inner = [this](int Child, Op Parent)
	{
		const Op Kind = Nodes[std::size_t(Child)].Kind;
		const bool bBrackets = (Kind == Op::Or && Parent != Op::Or) || (Kind == Op::And && Parent == Op::Not);
		return bBrackets ? "(" + ConditionText(Child) + ")" : ConditionText(Child);
	};
	const std::string Sign = Signs[std::size_t(N.Compare)];
	switch (N.Kind)
	{
	case Op::Not: return "not " + Inner(N.Left, Op::Not);
	case Op::And: return Inner(N.Left, Op::And) + " and " + Inner(N.Right, Op::And);
	case Op::Or: return Inner(N.Left, Op::Or) + " or " + Inner(N.Right, Op::Or);
	case Op::Value:
		if (Facts[std::size_t(N.A)].Type == FactType::Bool)
		{
			return ((N.Compare == Cmp::Eq) == (N.Number != 0) ? "" : "not ") + FactText(N.A);
		}
		return FactText(N.A) + Sign + (Facts[std::size_t(N.A)].Type == FactType::Int ? std::to_string(N.Number) : ValueText(N.A, N.Number));
	case Op::Pair: return FactText(N.A) + Sign + FactText(N.B);
	case Op::PlayerCount: return "players" + Sign + std::to_string(N.Number);
	case Op::Any: return "any(" + ConditionText(N.Left) + ")";
	case Op::All: return "all(" + ConditionText(N.Left) + ")";
	case Op::Count: return "count(" + ConditionText(N.Left) + ")" + Sign + (N.bAgainstAll ? "players" : std::to_string(N.Number));
	case Op::StepDone: return "done(" + StepText(N.A) + ")";
	case Op::StepActive: return "active(" + StepText(N.A) + ")";
	case Op::QuestDone: return "done(" + Quests[std::size_t(N.A)].Name + ")";
	case Op::QuestActive: return "active(" + Quests[std::size_t(N.A)].Name + ")";
	case Op::QuestFailed: return "failed(" + Quests[std::size_t(N.A)].Name + ")";
	default: return N.Number ? "true" : "false";
	}
}
}
