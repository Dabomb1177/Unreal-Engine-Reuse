#include "Core/QuestChecker.h"

#include "Core/QuestExplorer.h"
#include "Core/QuestMap.h"

#include <algorithm>
#include <array>
#include <map>
#include <set>

namespace reuse::questgraph
{
namespace
{
constexpr std::int64_t MaxEvaluations = 200'000;    // for one condition
constexpr std::int64_t AllEvaluations = 1'000'000;  // for all of them

// ---------------------------------------------------------------------- conditions that cannot hold

/** Whether any values at all make a condition true. Says yes when it cannot tell, or when Left is used up. */
class Satisfiable
{
public:
	Satisfiable(const Program& InP, const std::vector<Classes>& InClasses, std::int64_t& InLeft) : P(InP), AllClasses(InClasses), Left(InLeft) {}

	bool Try(int Root)
	{
		Names.clear();
		Options.clear();
		Collect(Root);
		std::int64_t Combinations = 1;
		for (const std::vector<std::int32_t>& Values : Options)
		{
			Combinations *= std::int64_t(Values.size());
			if (Combinations > std::min(MaxEvaluations, Left))
			{
				return true;
			}
		}
		Left -= Combinations;
		std::vector<std::size_t> Picks(Options.size());
		for (std::int64_t I = 0; I < Combinations; ++I)
		{
			std::int64_t Rest = I;
			for (std::size_t V = 0; V < Options.size(); ++V)
			{
				Picks[V] = Ix(Rest % std::int64_t(Options[V].size()));
				Rest /= std::int64_t(Options[V].size());
			}
			if (Holds(Root, Picks))
			{
				return true;
			}
		}
		return false;
	}

private:
	enum class Of : std::uint8_t { Fact, Step, Quest, Players, Group };
	using Name = std::pair<Of, int>;

	std::size_t Variable(Name Wanted, std::vector<std::int32_t> Values = {})
	{
		const auto It = std::find(Names.begin(), Names.end(), Wanted);
		if (It == Names.end())
		{
			Names.push_back(Wanted);
			Options.push_back(std::move(Values));
			return Names.size() - 1;
		}
		return Ix(It - Names.begin());
	}

	void Collect(int Root)
	{
		if (Root == None)
		{
			return;
		}
		const Node& N = P.Nodes[Ix(Root)];
		switch (N.Kind)
		{
		case Op::Pair: Variable({Of::Fact, N.B}, AllClasses[Ix(N.B)].Lows); [[fallthrough]];
		case Op::Value: Variable({Of::Fact, N.A}, AllClasses[Ix(N.A)].Lows); return;
		case Op::StepDone:
		case Op::StepActive: Variable({Of::Step, N.A}, {0, 1, 2}); return; // neither, active, done
		case Op::QuestDone:
		case Op::QuestActive:
		case Op::QuestFailed: Variable({Of::Quest, N.A}, {0, 1, 2, 3}); return;
		case Op::PlayerCount: Variable({Of::Players, 0}, Range(P.MaxParty)); return;
		case Op::Any:
		case Op::All:
		case Op::Count:
			// How many players fit is left free, unless no player can.
			Variable({Of::Players, 0}, Range(P.MaxParty));
			Variable({Of::Group, Root}, Satisfiable(P, AllClasses, Left).Try(N.Left) ? Range(P.MaxParty) : Range(0));
			return;
		default: Collect(N.Left); Collect(N.Right);
		}
	}

	static std::vector<std::int32_t> Range(int High)
	{
		std::vector<std::int32_t> Values;
		for (int I = 0; I <= High; ++I)
		{
			Values.push_back(I);
		}
		return Values;
	}

	static bool Compare(std::int32_t A, Cmp How, std::int32_t B)
	{
		return How == Cmp::Eq ? A == B : How == Cmp::Ne ? A != B : How == Cmp::Lt ? A < B : How == Cmp::Le ? A <= B :
			How == Cmp::Gt ? A > B : A >= B;
	}

	bool Holds(int Root, const std::vector<std::size_t>& Picks)
	{
		const Node& N = P.Nodes[Ix(Root)];
		const auto Get = [&](Of Kind, int Index)
		{
			const std::size_t V = Variable({Kind, Index});
			return Options[V][Picks[V]];
		};
		switch (N.Kind)
		{
		case Op::Const: return N.Number != 0;
		case Op::Not: return !Holds(N.Left, Picks);
		case Op::And: return Holds(N.Left, Picks) && Holds(N.Right, Picks);
		case Op::Or: return Holds(N.Left, Picks) || Holds(N.Right, Picks);
		case Op::Value: return Compare(Get(Of::Fact, N.A), N.Compare, N.Number);
		case Op::Pair: return Compare(Get(Of::Fact, N.A), N.Compare, Get(Of::Fact, N.B));
		case Op::PlayerCount: return Compare(Get(Of::Players, 0), N.Compare, N.Number);
		case Op::StepDone: return Get(Of::Step, N.A) == 2;
		case Op::StepActive: return Get(Of::Step, N.A) == 1;
		case Op::QuestActive: return Get(Of::Quest, N.A) == 1;
		case Op::QuestDone: return Get(Of::Quest, N.A) == 2;
		case Op::QuestFailed: return Get(Of::Quest, N.A) == 3;
		default: break;
		}
		const std::int32_t Players = Get(Of::Players, 0), Fitting = std::min(Get(Of::Group, Root), Players);
		return N.Kind == Op::Any ? Fitting > 0 : N.Kind == Op::All ? Players > 0 && Fitting == Players :
			Compare(Fitting, N.Compare, N.bAgainstAll ? Players : N.Number);
	}

	const Program& P;
	const std::vector<Classes>& AllClasses;
	std::int64_t& Left; // combinations that may still be tried
	std::vector<Name> Names;
	std::vector<std::vector<std::int32_t>> Options;
};

}

// ---------------------------------------------------------------------- the report

const char* NameOf(Problem::What Kind)
{
	static constexpr const char* Names[] = {"dead-end", "never-reached", "contradiction", "reward-twice", "race",
		"endless", "never-holds", "unused"};
	return Names[std::size_t(Kind)];
}

bool CheckReport::Passed() const
{
	return bComplete && std::none_of(Problems.begin(), Problems.end(), [](const Problem& Mine) { return Mine.bError; });
}

std::string CheckReport::Text(const Program& P, std::string_view File) const
{
	std::string Result;
	for (const Problem& Mine : Problems)
	{
		Result += std::string(File) + ":" + std::to_string(Mine.Line) + ":" + std::to_string(std::max(1, Mine.Column)) +
			(Mine.bError ? ": error: [" : ": warning: [") + NameOf(Mine.Kind) + "] " + Mine.Message + "\n";
		int Number = 0;
		for (const TraceStep& Step : Mine.Trace)
		{
			Result += "    " + std::to_string(++Number) + ". " + Step.Text + "\n";
		}
	}
	for (const std::string& Limit : Limits)
	{
		Result += std::string(File) + ":1:1: error: [incomplete] not everything was tried: " + Limit + "\n";
	}
	if (NotShown > 0)
	{
		Result += std::string(File) + ":1:1: " + std::to_string(NotShown) + " more dead ends are not shown\n";
	}
	const std::ptrdiff_t Errors = std::count_if(Problems.begin(), Problems.end(), [](const Problem& Mine) { return Mine.bError; });
	return Result + (Passed() ? "PASS " : "FAIL ") + std::string(File) + ": " + std::to_string(P.Quests.size()) + " quests, " +
		std::to_string(P.Steps.size()) + " steps, " + std::to_string(Errors) + " errors, " +
		std::to_string(std::ptrdiff_t(Problems.size()) - Errors) + " warnings, " + std::to_string(States) + " states, " +
		(bComplete ? "every way of playing was tried" : "NOT every way of playing was tried") + "\n";
}

namespace
{
/** Points a problem to where a condition begins. */
void PointTo(Problem& Mine, const Program& P, int Condition)
{
	std::pair<int, int> First(INT32_MAX, 0);
	VisitCondition(P, Condition, [&](const Node& N) { First = std::min(First, std::pair(N.Line, N.Column)); });
	Mine.Line = First.first;
	Mine.Column = First.second;
}

/** Finds the problems of one quest and adds them to the report. */
class QuestCheck
{
public:
	QuestCheck(const std::shared_ptr<const Program>& InQuests, int InQuest, const CheckOptions& InOptions, CheckReport& InReport)
		: P(*InQuests), Quest(InQuest), Options(InOptions), Report(InReport), X(InQuests, InQuest, InOptions.MaxStates, InOptions.MaxMegabytes)
	{
	}

	void Run(const std::set<int>& Impossible)
	{
		X.BeginAll();
		X.Explore([](std::uint32_t) { return false; });
		X.FindAlive();
		FindDeadEnds();
		FindIncidents();
		if (X.Limits.empty())
		{
			FindNeverReached(Impossible);
		}
		if (Options.bRaces && X.Limits.empty())
		{
			FindRaces();
		}
		Report.States += std::int64_t(X.Nodes.size());
		Report.Actions += X.NumActions;
		for (const std::string& Limit : X.Limits)
		{
			Report.bComplete = false;
			Report.Limits.push_back("quest " + P.Quests[Ix(Quest)].Name + ": " + Limit);
		}
	}

private:
	const std::string& Name() const { return P.Quests[Ix(Quest)].Name; }

	Problem Make(Problem::What Kind, bool bError, int Step, std::string Message) const
	{
		Problem New;
		New.Kind = Kind;
		New.bError = bError;
		New.Quest = Quest;
		New.Step = Step;
		New.Line = Step == None ? P.Quests[Ix(Quest)].Line : P.Steps[Ix(Step)].Line;
		New.Message = std::move(Message);
		return New;
	}

	/** One problem for each kind of action that leads from a state that is fine to one that is not. */
	void FindDeadEnds()
	{
		struct DeadEnd
		{
			std::uint32_t Id;
			Zone Timers;
			bool bLate, bFails;
		};
		std::map<std::array<int, 4>, DeadEnd> Found;
		for (std::uint32_t Id = 0; Id < X.Nodes.size(); ++Id)
		{
			const auto Late = X.TooLate.find(Id);
			const bool bLate = Late != X.TooLate.end();
			Zone Now = bLate ? Late->second : X.ZoneOf(Id);
			if ((!bLate && !X.IsDead(Id)) || !X.Nodes[Id].bExpanded || !Now.Unforce())
			{
				continue;
			}
			std::uint32_t Entry = Id;
			while (X.Nodes[Entry].Parent != Explorer::NoNode && X.IsDead(X.Nodes[Entry].Parent))
			{
				Entry = X.Nodes[Entry].Parent;
			}
			const Action& How = X.Nodes[Entry].How;
			const bool bFails = X.FailsByItself(Id, Now);
			const std::array<int, 4> Key = {int(How.Kind), How.Index, How.Kind == Act::Begin ? How.Value : 0, bLate};
			const DeadEnd New{Id, Now, bLate, bFails};
			const auto [It, bNew] = Found.try_emplace(bFails ? std::array{None, None, 0, 0} : Key, New);
			It->second = X.Nodes[Id].Cost < X.Nodes[It->second.Id].Cost ? New : It->second;
		}
		std::vector<DeadEnd> All;
		for (const auto& [Key, Mine] : Found)
		{
			All.push_back(Mine);
		}
		std::stable_sort(All.begin(), All.end(), [&](const DeadEnd& A, const DeadEnd& B)
			{ return std::pair(A.bFails, X.Nodes[A.Id].Cost) < std::pair(B.bFails, X.Nodes[B.Id].Cost); });
		const std::size_t Shown = std::min(All.size(), Ix(std::max(1, Options.MaxProblems)));
		Report.NotShown += int(All.size() - Shown);
		for (std::size_t I = 0; I < Shown; ++I)
		{
			Machine End;
			const DeadEnd& Mine = All[I];
			Problem New = Make(Problem::What::DeadEnd, !Mine.bFails, None, "");
			New.Trace = X.BuildTrace(Mine.Id, End, {nullptr, &Mine.Timers, nullptr});
			New.Length = X.Nodes[Mine.Id].Cost;
			New.Message = "quest " + Name() + (New.Length == 0 && !Mine.bLate ? " cannot be finished from the start" : " can no longer be finished") +
				(Mine.bFails ? ", and players can only wait for the time to run out" :
					X.Nodes[Mine.Id].bCanFail ? ", only fail" : ", and it does not fail either") + Blocking(End);
			Report.Problems.push_back(std::move(New));
		}
	}

	/** What the steps that could be next are waiting for. */
	std::string Blocking(const Machine& End) const
	{
		std::string Text;
		int Shown = 0;
		const questgraph::Quest& Mine = P.Quests[Ix(Quest)];
		const bool bActive = End.Get().Quests[Ix(Quest)] == QuestStatus::Active;
		for (int S = Mine.FirstStep; S < Mine.FirstStep + Mine.NumSteps && Shown < 3; ++S)
		{
			const Step& T = P.Steps[Ix(S)];
			if (!T.bOptional && !IsResolved(End.Get().Steps[Ix(S)]) && (!bActive || PathTo(T, End.Get().Steps) == Path::Ready))
			{
				for (const std::string& Reason : End.Explain(S))
				{
					Text += "; " + (bActive ? "step " + T.Name + " " : "") + Reason;
				}
				Shown += bActive ? 1 : 3;
			}
		}
		return Text;
	}

	void FindIncidents()
	{
		for (const auto& [Index, Where] : X.HeldBack)
		{
			Machine End;
			const Reward& Mine = P.Rewards[Ix(Index)];
			Problem New = Make(Problem::What::RewardTwice, true, Mine.Step, "reward " + Mine.Name +
				" can be earned here by a player who already has it from another line, and gives nothing then");
			New.Line = Mine.Line;
			New.Trace = X.BuildTrace(Where.From, End, {&Where.How, nullptr, nullptr});
			New.Length = Where.Cost;
			Report.Problems.push_back(std::move(New));
		}
		if (X.Endless.Cost != NoCost)
		{
			Machine End;
			Problem New = Make(Problem::What::Endless, true, None, "steps of quest " + Name() + " keep changing each other without end");
			New.Trace = X.BuildTrace(X.Endless.From, End, {&X.Endless.How, nullptr, nullptr});
			New.Length = X.Endless.Cost;
			Report.Problems.push_back(std::move(New));
		}
	}

	bool Was(int Step, StepStatus Status) const { return (X.Seen.Steps[Ix(Step)] >> unsigned(Status) & 1) != 0; }

	void FindNeverReached(const std::set<int>& Impossible)
	{
		const questgraph::Quest& Mine = P.Quests[Ix(Quest)];
		const auto NeverHolds = [&](int Condition, int Step, const std::string& Line)
		{
			if (Condition != None && X.Seen.Conditions[Ix(Condition)] == 1 && !Impossible.count(Condition))
			{
				Problem New = Make(Problem::What::NeverHolds, false, Step, "`" + Line + P.ConditionText(Condition) + "` never comes true");
				PointTo(New, P, Condition);
				Report.Problems.push_back(std::move(New));
			}
		};
		NeverHolds(Mine.FailWhen, None, "fail when ");
		if (std::none_of(X.Nodes.begin(), X.Nodes.end(), [](const auto& Node) { return Node.Status != QuestStatus::Waiting; }))
		{
			return; // it never starts, which is a dead end already
		}
		for (int S = Mine.FirstStep; S < Mine.FirstStep + Mine.NumSteps; ++S)
		{
			const Step& T = P.Steps[Ix(S)];
			NeverHolds(T.FailWhen, S, "fail when ");
			NeverHolds(T.SkipWhen, S, "skip when ");
			for (const Event& E : P.Events)
			{
				for (const Listener& L : E.Listeners)
				{
					NeverHolds(L.Kind == Reacts::StepFail && L.Index == S ? L.If : None, S, "fail on " + E.Name + " if ");
				}
			}
			// Only the first step that is cut off is worth a report, not everything after it.
			const bool bPathOpens = std::all_of(T.After.begin(), T.After.end(), [&](const std::vector<int>& AnyOf)
			{
				return std::any_of(AnyOf.begin(), AnyOf.end(), [&](int O) { return Was(O, StepStatus::Done) || Was(O, StepStatus::Skipped); });
			});
			const bool bExplained = Impossible.count(T.OnlyIf) || Impossible.count(T.When);
			if (bPathOpens && !bExplained && !Was(S, StepStatus::Done))
			{
				Report.Problems.push_back(Make(Problem::What::NeverReached, true, S, "step " + Name() + "." + T.Name +
					(Was(S, StepStatus::Running) ? " can begin but never be done" : " can never begin")));
			}
		}
	}

	void FindRaces()
	{
		using Key = std::pair<int, int>;
		std::map<Key, Explorer::Race> Found;
		const auto KeyOf = [](int A, int B) { return Key(std::min(A, B), std::max(A, B)); };
		X.IndexStates();
		for (std::uint32_t Id = 0; Id < X.Nodes.size(); ++Id)
		{
			const auto Better = [&](const Explorer::Race& New, const Explorer::Race& Old)
			{
				return New.bRuins != Old.bRuins ? New.bRuins : X.Nodes[New.At].Cost < X.Nodes[Old.At].Cost;
			};
			X.FindRaces(Id, [&](int A, int B)
			{
				const auto It = Found.find(KeyOf(A, B));
				return It == Found.end() || !It->second.bRuins || X.Nodes[Id].Cost < X.Nodes[It->second.At].Cost;
			}, [&](Explorer::Race&& New)
			{
				const auto [It, bNew] = Found.try_emplace(KeyOf(New.First.Event, New.Second.Event), New);
				if (!bNew && Better(New, It->second))
				{
					It->second = std::move(New);
				}
			});
		}
		for (const auto& [Both, Mine] : Found)
		{
			Machine End;
			const std::string First = P.Events[Ix(Mine.First.Event)].Name, Second = P.Events[Ix(Mine.Second.Event)].Name;
			Problem New = Make(Problem::What::Race, Mine.bRuins, None, "two players act at the same moment and the order decides: " +
				First + " before " + Second + (Mine.bRuins ? " ruins quest " + Name() + ", the other way round it goes on" :
					" gives " + Difference(Mine)));
			Zone Timers = X.ZoneOf(Mine.At);
			Timers.Unforce();
			New.Trace = X.BuildTrace(Mine.At, End, {nullptr, &Timers, &Mine});
			New.Length = X.Nodes[Mine.At].Cost + 2;
			Report.Problems.push_back(std::move(New));
		}
	}

	std::string Difference(const Explorer::Race& R) const
	{
		static constexpr const char* Words[] = {"open", "open", "done", "skipped", "closed"};
		const State &A = R.AfterBad, &B = R.AfterGood;
		std::string Text;
		int Shown = 0;
		const auto Add = [&](bool bMatters, const std::string& What, const std::string& One, const std::string& Other)
		{
			Text += bMatters && One != Other && ++Shown <= 4 ? (Shown > 1 ? ", " : "") + What + " " + One + " instead of " + Other : "";
		};
		for (std::size_t F = 0; F < P.SharedFacts.size(); ++F)
		{
			const int Mine = P.SharedFacts[F];
			Add(R.KeptBad.Shared[F] != R.KeptGood.Shared[F], P.Facts[Ix(Mine)].Name, P.ValueText(Mine, A.Shared[F]), P.ValueText(Mine, B.Shared[F]));
		}
		for (std::size_t S = 0; S < P.Steps.size(); ++S)
		{
			Add(R.KeptBad.Steps[S] != R.KeptGood.Steps[S], P.Steps[S].Name, Words[std::size_t(A.Steps[S])], Words[std::size_t(B.Steps[S])]);
		}
		return Text.empty() ? "different results for the players" : Text;
	}

	const Program& P;
	int Quest;
	const CheckOptions& Options;
	CheckReport& Report;
	Explorer X;
};

/** Every condition of the file, with the step or quest it belongs to. */
template <class F> void ForEachCondition(const Program& P, F&& Visit)
{
	for (const Event& E : P.Events)
	{
		Visit(E.If, None, None);
		for (const Listener& L : E.Listeners)
		{
			const bool bStep = L.Kind == Reacts::StepDone || L.Kind == Reacts::StepFail;
			Visit(L.If, L.Kind == Reacts::QuestStart ? L.Index : bStep ? P.Steps[Ix(L.Index)].Quest : None, bStep ? L.Index : None);
		}
	}
	for (std::size_t Q = 0; Q < P.Quests.size(); ++Q)
	{
		Visit(P.Quests[Q].StartWhen, int(Q), None);
		Visit(P.Quests[Q].FailWhen, int(Q), None);
	}
	for (std::size_t S = 0; S < P.Steps.size(); ++S)
	{
		for (const int Condition : {P.Steps[S].OnlyIf, P.Steps[S].When, P.Steps[S].SkipWhen, P.Steps[S].FailWhen, P.Steps[S].Except})
		{
			Visit(Condition, P.Steps[S].Quest, int(S));
		}
	}
}

/** Names that are left over or written in two ways. */
void FindUnused(const Program& P, CheckReport& Report)
{
	const std::vector<bool> bRead = FactsThatAreRead(P);
	std::vector<bool> bWritten(P.Facts.size());
	const auto Note = [&](const std::vector<Effect>& Effects)
	{
		for (const Effect& E : Effects)
		{
			bWritten[Ix(E.Fact)] = true;
		}
	};
	for (const Rule& R : P.Rules)
	{
		Note(R.Effects);
	}
	for (const Step& S : P.Steps)
	{
		Note(S.Effects);
		Note(S.FailEffects);
	}
	const auto Add = [&](int Line, std::string Message)
	{
		Problem New;
		New.Kind = Problem::What::Unused;
		New.bError = false;
		New.Line = Line;
		New.Message = "nothing in this file " + std::move(Message);
		Report.Problems.push_back(std::move(New));
	};
	for (std::size_t F = 0; F < P.Facts.size(); ++F)
	{
		const Fact& Mine = P.Facts[F];
		if (!bRead[F] && !bWritten[F])
		{
			Add(Mine.Line, (Mine.bWorld ? "asks for fact " : "asks for or changes fact ") + Mine.Name);
		}
	}
	for (const Event& E : P.Events)
	{
		if (!E.bBuiltIn && E.Listeners.empty())
		{
			Add(E.Line, "reacts to event " + E.Name);
		}
	}
}
}

CheckReport Check(const std::shared_ptr<const Program>& Quests, const CheckOptions& Options)
{
	CheckReport Report;
	if (!Quests)
	{
		Report.bComplete = false;
		Report.Limits.push_back("there is no quest file");
		return Report;
	}
	if (Options.OnlyQuest < None || Options.OnlyQuest >= int(Quests->Quests.size()))
	{
		Report.bComplete = false;
		Report.Limits.push_back("there is no such quest");
		return Report;
	}
	const std::vector<Classes> AllClasses = FindClasses(*Quests);
	std::set<int> Impossible;
	std::int64_t Left = AllEvaluations;
	ForEachCondition(*Quests, [&](int Condition, int Quest, int Step)
	{
		if (Condition != None && !Impossible.count(Condition) && !Satisfiable(*Quests, AllClasses, Left).Try(Condition))
		{
			Impossible.insert(Condition);
			Problem New;
			New.Kind = Problem::What::Contradiction;
			New.Quest = Quest;
			New.Step = Step;
			PointTo(New, *Quests, Condition);
			New.Message = "no values can make this true: " + Quests->ConditionText(Condition);
			Report.Problems.push_back(std::move(New));
		}
	});
	if (Options.OnlyQuest == None)
	{
		FindUnused(*Quests, Report);
	}
	for (int Q = 0; Q < int(Quests->Quests.size()); ++Q)
	{
		if (Options.OnlyQuest == None || Options.OnlyQuest == Q)
		{
			QuestCheck(Quests, Q, Options, Report).Run(Impossible);
		}
	}
	std::stable_sort(Report.Problems.begin(), Report.Problems.end(), [](const Problem& A, const Problem& B)
		{ return A.bError > B.bError; });
	return Report;
}

// ---------------------------------------------------------------------- looking ahead

Outlook LookAhead(const Machine& Now, int Quest, int MaxStates)
{
	Outlook Result;
	const Program* P = Now.GetProgram();
	if (!P || Quest < 0 || Quest >= int(P->Quests.size()))
	{
		return Result;
	}
	Explorer X(Now.ShareProgram(), Quest, MaxStates, CheckOptions().MaxMegabytes);
	const questgraph::Quest& Mine = P->Quests[Ix(Quest)];
	std::uint32_t Next = Explorer::NoNode;
	bool bFinishes = false;
	const State& Before = Now.Get();
	X.BeginFrom(Now);
	X.Explore([&](std::uint32_t Id)
	{
		bFinishes = X.Nodes[Id].Status == QuestStatus::Completed;
		if (Next == Explorer::NoNode && X.Nodes[Id].Status == QuestStatus::Active)
		{
			const State After = X.StateOf(Id);
			for (int S = Mine.FirstStep; S < Mine.FirstStep + Mine.NumSteps && Next == Explorer::NoNode; ++S)
			{
				const StepStatus Status = After.Steps[Ix(S)];
				if (!P->Steps[Ix(S)].bOptional && !IsResolved(Before.Steps[Ix(S)]) && IsResolved(Status) && Status != StepStatus::Closed)
				{
					Next = Id;
					Result.NextStep = S;
				}
			}
		}
		Next = Next == Explorer::NoNode && (bFinishes ||
			(X.Nodes[Id].Status == QuestStatus::Active && Before.Quests[Ix(Quest)] != QuestStatus::Active)) ? Id : Next;
		return bFinishes;
	});
	Result.CanFinish = bFinishes ? Outlook::Answer::Yes : X.Limits.empty() ? Outlook::Answer::No : Outlook::Answer::Unclear;
	if (Next != Explorer::NoNode)
	{
		Machine End;
		Result.Next = X.BuildTrace(Next, End, {});
		for (int S = Mine.FirstStep; S < Mine.FirstStep + Mine.NumSteps && Result.NextStep == None; ++S)
		{
			Result.NextStep = !IsResolved(Before.Steps[Ix(S)]) && End.Get().Steps[Ix(S)] == StepStatus::Done ? S : None;
		}
	}
	return Result;
}

std::string MakeHint(const Machine& Now, int Quest, int Level, int MaxStates)
{
	const Program* P = Now.GetProgram();
	if (!P || Quest < 0 || Quest >= int(P->Quests.size()) || IsFinished(Now.Get().Quests[Ix(Quest)]))
	{
		return "";
	}
	const Outlook Ahead = LookAhead(Now, Quest, MaxStates);
	const questgraph::Quest& Mine = P->Quests[Ix(Quest)];
	int Step = Ahead.NextStep;
	for (int S = Mine.FirstStep; S < Mine.FirstStep + Mine.NumSteps && Step == None; ++S)
	{
		Step = Now.Get().Steps[Ix(S)] == StepStatus::Running && !P->Steps[Ix(S)].bOptional ? S : None;
	}
	const std::size_t Written = Step == None ? 0 : P->Steps[Ix(Step)].Hints.size();
	if (Ix(std::max(0, Level)) < Written)
	{
		return P->Steps[Ix(Step)].Hints[Ix(std::max(0, Level))];
	}
	const auto Spoken = [](const std::string& Label, std::string Plain)
	{
		std::replace(Plain.begin(), Plain.end(), '_', ' ');
		return Label.empty() ? Plain : Label;
	};
	std::string Text;
	for (const TraceStep& T : Ahead.Next)
	{
		const std::string Player = T.Player == None ? "" : "player " + std::to_string(T.Player + 1) + ": ";
		Text += Text.empty() ? "" : ", then ";
		if (T.Kind == Act::Event)
		{
			const Event& E = P->Events[Ix(T.Index)];
			return Text + (E.bWorld ? "wait for: " : Player) + Spoken(E.Label, E.Name) +
				(T.Times > 1 ? " (" + std::to_string(T.Times) + " times)" : "");
		}
		if (T.Kind == Act::Timer)
		{
			return Text + "wait " + std::to_string((T.AtMs - Now.Get().NowMs + 999) / 1000) + " s";
		}
		const Fact& F = P->Facts[Ix(T.Index)];
		Text += Player + Spoken(F.Label, F.Name) + " must be " + P->ValueText(T.Index, T.Value);
	}
	const std::vector<std::string> Reasons = Text.empty() && Step != None ? Now.Explain(Step) : std::vector<std::string>();
	return Reasons.empty() ? Text : Reasons[0];
}
}
