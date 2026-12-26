// Slow, simple counterparts of the machine and the checker, and a source of random quests to compare them on.
#pragma once

#include "Core/QuestChecker.h"
#include "coretest.h"

#include <algorithm>
#include <array>
#include <bit>
#include <deque>
#include <map>
#include <memory>
#include <set>
#include <string>

namespace questtest
{
using namespace reuse::questgraph;

struct Dice
{
	std::uint64_t State;
	explicit Dice(std::uint64_t Seed) : State(Seed * 0x9E3779B97F4A7C15ULL + 1) {}
	std::uint32_t Next()
	{
		State ^= State << 13;
		State ^= State >> 7;
		State ^= State << 17;
		return std::uint32_t(State >> 16);
	}
	int Roll(int Count) { return int(Next() % std::uint32_t(Count)); }
	bool Chance(int Percent) { return Roll(100) < Percent; }
	template <class T> const T& Pick(const std::vector<T>& Items) { return Items[std::size_t(Roll(int(Items.size())))]; }
};

inline std::string ErrorsOf(const ParseResult& Result)
{
	std::string Text;
	for (const ParseError& E : Result.Errors)
	{
		Text += std::to_string(E.Line) + ":" + std::to_string(E.Column) + " " + E.Message + "\n";
	}
	return Text;
}

/** Reads a quest that is meant to be right. */
inline std::shared_ptr<const Program> Read(const std::string& Text)
{
	const ParseResult Result = Parse(Text);
	if (!Result.Quests)
	{
		coretest::Fail(__FILE__, __LINE__, "the quest does not parse: " + ErrorsOf(Result) + Text);
	}
	return Result.Quests;
}

/** A running game that is spoken to in the words of the file. */
struct Game
{
	std::shared_ptr<const Program> P;
	Machine M;

	explicit Game(const std::string& Text, int Players = 1, std::uint64_t Seed = 1) : P(Read(Text)), M(P, Seed)
	{
		for (int I = 0; I < Players; ++I)
		{
			M.AddPlayer("person" + std::to_string(I));
		}
	}
	Result Do(std::string_view Event, int Slot = 0) { return M.Raise(P->FindEvent(Event), Slot); }
	Result Set(std::string_view Fact, std::string_view Value, int Slot = None)
	{
		std::int32_t Number = 0;
		const int F = P->FindFact(Fact);
		return F != None && P->ParseValue(F, Value, Number) ? M.SetFact(F, Slot, Number) : Result::Invalid;
	}
	void Wait(std::int64_t Ms) { M.Advance(M.Get().NowMs + Ms); }
	std::string Fact(std::string_view Name, int Slot = None) const
	{
		return P->ValueText(P->FindFact(Name), M.Value(P->FindFact(Name), Slot));
	}
	int IndexOf(std::string_view Step, int Quest = 0) const { return P->FindStep(Quest, Step); }
	std::string Step(std::string_view Name, int Quest = 0) const
	{
		static const char* const Words[] = {"open", "running", "done", "skipped", "closed"};
		return Words[std::size_t(M.Get().Steps[std::size_t(IndexOf(Name, Quest))])];
	}
	std::string Quest(int Index = 0) const
	{
		static const char* const Words[] = {"waiting", "active", "completed", "failed"};
		return Words[std::size_t(M.Get().Quests[std::size_t(Index)])];
	}
	/** The rewards given since the last call, such as "key>0 points>1". */
	std::string Rewards()
	{
		std::string Text;
		for (const Output& O : M.TakeOutputs())
		{
			if (O.Kind == Output::What::Reward)
			{
				Text += (Text.empty() ? "" : " ") + P->Rewards[std::size_t(O.Index)].Name + ">" + std::to_string(O.Slot);
			}
		}
		return Text;
	}
	std::string Why(std::string_view Name) const
	{
		std::string Text;
		for (const std::string& Reason : M.Explain(IndexOf(Name)))
		{
			Text += (Text.empty() ? "" : "; ") + Reason;
		}
		return Text;
	}
};

/** Gives the machine and the simple interpreter the same luck. */
class SameLuck final : public Chooser
{
public:
	SameLuck(const Program& InP, std::uint64_t Seed) : P(InP), D(Seed) {}
	std::int32_t Roll(int F, int) override
	{
		const Fact& Mine = P.Facts[std::size_t(F)];
		return Mine.Low + D.Roll(Mine.High - Mine.Low + 1);
	}
	std::int32_t Reveal(int, int) override { return 0; }

private:
	const Program& P;
	Dice D;
};

/** The rules written down as directly as possible: after every change, start again from the first line. */
class Simple
{
public:
	Simple(const Program& InP, Chooser& InLuck) : P(InP), Luck(InLuck)
	{
		for (int F = 0; F < int(P.Facts.size()); ++F)
		{
			for (int Slot = -1; Slot < MaxPlayers; ++Slot)
			{
				if ((Slot >= 0) == P.Facts[std::size_t(F)].bPlayer)
				{
					Facts[{F, Slot}] = P.Facts[std::size_t(F)].Default;
				}
			}
		}
		Settle();
	}

	std::map<std::pair<int, int>, int> Facts; // fact, player or -1
	std::set<int> Players;
	std::map<int, QuestStatus> Quests;
	std::map<int, StepStatus> Steps;
	std::map<int, int> Counts;
	std::map<int, std::set<int>> Crowds;
	std::map<int, std::int64_t> Timers; // step * 2, plus 1 for the window
	std::set<std::pair<int, int>> Has;  // reward, player
	std::vector<std::pair<int, int>> Given;
	std::int64_t Now = 0;
	bool bEndless = false;

	bool Holds(int C, int Who) const
	{
		if (C == None)
		{
			return true;
		}
		const Node& N = P.Nodes[std::size_t(C)];
		const auto Fact = [&](int F) { return Facts.at({F, P.Facts[std::size_t(F)].bPlayer ? Who : -1}); };
		const auto Is = [&](int A, int B)
		{
			const std::map<Cmp, bool> Table = {{Cmp::Eq, A == B}, {Cmp::Ne, A != B}, {Cmp::Lt, A < B}, {Cmp::Le, A <= B},
				{Cmp::Gt, A > B}, {Cmp::Ge, A >= B}};
			return Table.at(N.Compare);
		};
		const int Fitting = N.Kind == Op::Any || N.Kind == Op::All || N.Kind == Op::Count ?
			int(std::count_if(Players.begin(), Players.end(), [&](int Player) { return Holds(N.Left, Player); })) : 0;
		const int Here = int(Players.size());
		switch (N.Kind)
		{
		case Op::Const: return N.Number != 0;
		case Op::Not: return !Holds(N.Left, Who);
		case Op::And: return Holds(N.Left, Who) && Holds(N.Right, Who);
		case Op::Or: return Holds(N.Left, Who) || Holds(N.Right, Who);
		case Op::Value: return Is(Fact(N.A), N.Number);
		case Op::Pair: return Is(Fact(N.A), Fact(N.B));
		case Op::PlayerCount: return Is(Here, N.Number);
		case Op::Any: return Fitting > 0;
		case Op::All: return Here > 0 && Fitting == Here;
		case Op::Count: return Is(Fitting, N.bAgainstAll ? Here : N.Number);
		case Op::StepDone: return StepIs(N.A, StepStatus::Done);
		case Op::StepActive: return StepIs(N.A, StepStatus::Running);
		case Op::QuestDone: return QuestIs(N.A, QuestStatus::Completed);
		case Op::QuestActive: return QuestIs(N.A, QuestStatus::Active);
		case Op::QuestFailed: return QuestIs(N.A, QuestStatus::Failed);
		}
		return false;
	}

	void Join(int Player)
	{
		Players.insert(Player);
		RaiseNow(P.EventJoined, Player);
		Settle();
	}

	void Leave(int Player)
	{
		RaiseNow(P.EventLeft, Player);
		Settle();
		Players.erase(Player);
		for (auto& [Key, Value] : Facts)
		{
			Value = Key.second == Player ? P.Facts[std::size_t(Key.first)].Default : Value;
		}
		for (auto& [Step, Crowd] : Crowds)
		{
			if (Crowd.erase(Player) && Crowd.empty())
			{
				Timers.erase(Step * 2 + 1);
			}
		}
		std::erase_if(Has, [&](const auto& Entry) { return Entry.second == Player; });
		Settle();
	}

	void Raise(int E, int Player)
	{
		if (Holds(P.Events[std::size_t(E)].If, Player))
		{
			RaiseNow(E, Player);
			Settle();
		}
	}

	void SetFact(int F, int Player, int Value)
	{
		int& Cell = Facts.at({F, Player});
		const int Direction = P.Facts[std::size_t(F)].Direction;
		if ((Value - Cell) * Direction >= 0)
		{
			Cell = Value;
			Settle();
		}
	}

	void Advance(std::int64_t To)
	{
		for (;;)
		{
			int First = -1;
			for (const auto& [Timer, Deadline] : Timers)
			{
				First = Deadline <= To && (First < 0 || Deadline < Timers.at(First)) ? Timer : First;
			}
			if (First < 0)
			{
				Now = std::max(Now, To);
				return;
			}
			Now = Timers.at(First);
			Timers.erase(First);
			const int S = First / 2;
			if (First % 2)
			{
				Crowds[S].clear();
			}
			else if (P.Steps[std::size_t(S)].WaitMs > 0)
			{
				Finish(S, StepStatus::Done, -1);
			}
			else
			{
				Failed(S);
			}
			Settle();
		}
	}

	bool StepIs(int S, StepStatus Status) const { return Steps.count(S) ? Steps.at(S) == Status : Status == StepStatus::Open; }
	bool QuestIs(int Q, QuestStatus Status) const { return Quests.count(Q) ? Quests.at(Q) == Status : Status == QuestStatus::Waiting; }

private:
	StepStatus Of(int S) const { return Steps.count(S) ? Steps.at(S) : StepStatus::Open; }

	void Settle()
	{
		for (int I = 0; I < 20000; ++I)
		{
			bool bChanged = false;
			for (std::size_t U = 0; U < P.Units.size() && !bChanged; ++U)
			{
				bChanged = P.Units[U].Step == None ? LookAtQuest(P.Units[U].Quest) : LookAtStep(P.Units[U].Step);
			}
			if (!bChanged)
			{
				return;
			}
		}
		bEndless = true;
	}

	bool LookAtQuest(int Q)
	{
		const Quest& Mine = P.Quests[std::size_t(Q)];
		if (QuestIs(Q, QuestStatus::Completed) || QuestIs(Q, QuestStatus::Failed))
		{
			return false;
		}
		if (QuestIs(Q, QuestStatus::Active))
		{
			bool bAll = true;
			for (int S = Mine.FirstStep; S < Mine.FirstStep + Mine.NumSteps; ++S)
			{
				bAll = bAll && (P.Steps[std::size_t(S)].bOptional || Of(S) == StepStatus::Done || Of(S) == StepStatus::Skipped ||
					Of(S) == StepStatus::Closed);
			}
			if (bAll)
			{
				End(Q, QuestStatus::Completed);
				return true;
			}
		}
		if (Mine.FailWhen != None && Holds(Mine.FailWhen, -1))
		{
			End(Q, QuestStatus::Failed);
			return true;
		}
		if (QuestIs(Q, QuestStatus::Waiting) && (Mine.How == Start::AtOnce || (Mine.How == Start::When && Holds(Mine.StartWhen, -1))))
		{
			Begin(Q);
			return true;
		}
		return false;
	}

	bool LookAtStep(int S)
	{
		const Step& Mine = P.Steps[std::size_t(S)];
		if (!QuestIs(Mine.Quest, QuestStatus::Active) || Of(S) == StepStatus::Done || Of(S) == StepStatus::Skipped || Of(S) == StepStatus::Closed)
		{
			return false;
		}
		if (Mine.SkipWhen != None && Holds(Mine.SkipWhen, -1))
		{
			Finish(S, StepStatus::Skipped, -1);
			return true;
		}
		bool bReady = true, bNever = false;
		for (const std::vector<int>& AnyOf : Mine.After)
		{
			const auto Passed = [&](int O) { return Of(O) == StepStatus::Done || Of(O) == StepStatus::Skipped; };
			bReady = bReady && std::any_of(AnyOf.begin(), AnyOf.end(), Passed);
			bNever = bNever || std::all_of(AnyOf.begin(), AnyOf.end(), [&](int O) { return Of(O) == StepStatus::Closed; });
		}
		if (bNever)
		{
			Finish(S, StepStatus::Closed, -1);
			return true;
		}
		bReady = bReady && Holds(Mine.OnlyIf, -1);
		const bool bFailing = Mine.FailWhen != None && Holds(Mine.FailWhen, -1);
		if (Of(S) == StepStatus::Open)
		{
			if (!bReady || bFailing)
			{
				return false;
			}
			Steps[S] = StepStatus::Running;
			if (Mine.WaitMs + Mine.LimitMs > 0)
			{
				Timers[S * 2] = Now + Mine.WaitMs + Mine.LimitMs;
			}
			return true;
		}
		if (!bReady)
		{
			Forget(S);
			Steps[S] = StepStatus::Open;
			return true;
		}
		const int Able = int(std::count_if(Players.begin(), Players.end(), [&](int Player)
			{ return Crowds[S].count(Player) || Mine.Except == None || !Holds(Mine.Except, Player); }));
		const int Needed = Mine.bCrowdAtMostAll ? std::min(Mine.Crowd, Able) : Mine.Crowd;
		if ((Mine.Done == Trigger::When && Holds(Mine.When, -1)) || (Needed > 0 && int(Crowds[S].size()) >= Needed))
		{
			Finish(S, StepStatus::Done, -1);
			return true;
		}
		if (bFailing)
		{
			Failed(S);
			return true;
		}
		return false;
	}

	void Forget(int S)
	{
		Counts[S] = 0;
		Crowds[S].clear();
		Timers.erase(S * 2);
		Timers.erase(S * 2 + 1);
	}

	void Finish(int S, StepStatus Status, int Who)
	{
		const Step& Mine = P.Steps[std::size_t(S)];
		Forget(S);
		Steps[S] = Status;
		for (const int Rival : Status == StepStatus::Done ? Mine.Rivals : Status == StepStatus::Skipped ? Mine.Stand : std::vector<int>())
		{
			if (Of(Rival) == StepStatus::Open || Of(Rival) == StepStatus::Running)
			{
				Forget(Rival);
				Steps[Rival] = StepStatus::Closed;
			}
		}
		if (Status == StepStatus::Done)
		{
			Do(Mine.Effects, Who);
			Reward(Mine.Rewards, Who);
		}
	}

	void Failed(int S)
	{
		const Step& Mine = P.Steps[std::size_t(S)];
		Forget(S);
		Steps[S] = StepStatus::Open;
		Do(Mine.FailEffects, -1);
		if (Mine.Failure == OnFail::RetryFrom)
		{
			for (const int Other : Mine.Resets)
			{
				Forget(Other);
				Steps[Other] = StepStatus::Open;
			}
		}
		if (Mine.Failure == OnFail::Skip)
		{
			Finish(S, StepStatus::Skipped, -1);
		}
		if (Mine.Failure == OnFail::EndQuest)
		{
			End(Mine.Quest, QuestStatus::Failed);
		}
	}

	void Begin(int Q)
	{
		Quests[Q] = QuestStatus::Active;
		for (int S = P.Quests[std::size_t(Q)].FirstStep; S < P.Quests[std::size_t(Q)].FirstStep + P.Quests[std::size_t(Q)].NumSteps; ++S)
		{
			Forget(S);
			Steps[S] = StepStatus::Open;
		}
		for (auto& [Key, Value] : Facts)
		{
			Value = P.Facts[std::size_t(Key.first)].Quest == Q ? P.Facts[std::size_t(Key.first)].Default : Value;
		}
		std::erase_if(Has, [&](const auto& Entry) { return P.Rewards[std::size_t(Entry.first)].Quest == Q; });
	}

	void End(int Q, QuestStatus Status)
	{
		Quests[Q] = Status;
		for (int S = P.Quests[std::size_t(Q)].FirstStep; S < P.Quests[std::size_t(Q)].FirstStep + P.Quests[std::size_t(Q)].NumSteps; ++S)
		{
			Forget(S);
			Steps[S] = Of(S) == StepStatus::Running ? StepStatus::Open : Of(S);
		}
		if (Status == QuestStatus::Completed)
		{
			Reward(P.Quests[std::size_t(Q)].Rewards, -1);
		}
	}

	void Do(const std::vector<Effect>& Effects, int Who)
	{
		for (const Effect& E : Effects)
		{
			const Fact& F = P.Facts[std::size_t(E.Fact)];
			const std::set<int> To = E.Who == Target::Shared ? std::set<int>{-1} : E.Who == Target::Actor ? std::set<int>{Who} : Players;
			for (const int Slot : To)
			{
				int& Cell = Facts.at({E.Fact, Slot});
				Cell = E.How == Change::Set ? E.Number : E.How == Change::Random ? Luck.Roll(E.Fact, Slot) :
					std::max(F.Low, std::min(F.High, Cell + E.Number));
			}
		}
	}

	void Reward(const std::vector<int>& Rewards, int Who)
	{
		for (const int R : Rewards)
		{
			const reuse::questgraph::Reward& Mine = P.Rewards[std::size_t(R)];
			for (const int Slot : Mine.bToActor ? std::set<int>{Who} : Players)
			{
				bool bSame = false;
				for (const auto& [Other, Owner] : Has)
				{
					const reuse::questgraph::Reward& O = P.Rewards[std::size_t(Other)];
					bSame = bSame || (Owner == Slot && Mine.Amount == 0 && O.Amount == 0 && O.Name == Mine.Name && O.Quest == Mine.Quest);
				}
				if (Has.insert({R, Slot}).second && !bSame)
				{
					Given.push_back({R, Slot});
				}
			}
		}
	}

	bool CanReact(const Listener& L, int Who) const
	{
		if (L.Kind == Reacts::QuestStart)
		{
			return !QuestIs(L.Index, QuestStatus::Active) &&
				(QuestIs(L.Index, QuestStatus::Waiting) || P.Quests[std::size_t(L.Index)].bRepeatable) && Holds(L.If, Who);
		}
		if (L.Kind == Reacts::Rule)
		{
			return Holds(L.If, Who);
		}
		const bool bHasDoneIt = L.Kind == Reacts::StepDone && Crowds.count(L.Index) && Crowds.at(L.Index).count(Who);
		return Of(L.Index) == StepStatus::Running && !bHasDoneIt && Holds(L.If, Who);
	}

	void RaiseNow(int E, int Who)
	{
		std::vector<Listener> Before;
		for (const Listener& L : P.Events[std::size_t(E)].Listeners)
		{
			if (CanReact(L, Who))
			{
				Before.push_back(L);
			}
		}
		for (const Listener& L : Before)
		{
			if (!CanReact(L, Who))
			{
				continue;
			}
			if (L.Kind == Reacts::Rule)
			{
				Do(P.Rules[std::size_t(L.Index)].Effects, Who);
			}
			else if (L.Kind == Reacts::QuestStart)
			{
				Begin(L.Index);
			}
			else if (L.Kind == Reacts::StepFail)
			{
				Failed(L.Index);
			}
			else if (const Step& Mine = P.Steps[std::size_t(L.Index)]; Mine.Crowd > 0)
			{
				if (Crowds[L.Index].empty() && Mine.WindowMs > 0)
				{
					Timers[L.Index * 2 + 1] = Now + Mine.WindowMs;
				}
				Crowds[L.Index].insert(Who);
			}
			else if (++Counts[L.Index] >= Mine.Times)
			{
				Finish(L.Index, StepStatus::Done, Who);
			}
		}
	}

	const Program& P;
	Chooser& Luck;
};

// ---------------------------------------------------------------------- checking without any reduction

/** Walks through every single state: each player apart, every value of every fact, time in steps of 1 ms. */
struct Exhaustive
{
	static constexpr int Never = 1 << 30;
	bool bComplete = true;
	std::size_t States = 0;
	int DeadCost = Never; // least cost of a state from which the quest cannot be completed
	std::set<int> Running, Done;
	std::map<int, int> HeldBack; // reward, least cost
	int EndlessCost = Never;

	struct Node
	{
		State S;
		int Cost = Never;
		bool bExpanded = false, bForced = false, bAlive = false;
		std::vector<std::pair<int, bool>> To;
		std::vector<std::array<int, 3>> By; // for each of these, what was done: its kind, which one, and by whom or to what
		std::vector<int> ByTime; // what happens if nobody does anything
	};
	std::vector<Node> Nodes;
	std::map<std::vector<std::int64_t>, int> Ids;
	int Root;

	static std::vector<std::int64_t> Key(const State& S)
	{
		std::vector<std::int64_t> K{S.Present};
		K.insert(K.end(), S.Shared.begin(), S.Shared.end());
		K.insert(K.end(), S.Private.begin(), S.Private.end());
		for (const QuestStatus Q : S.Quests) { K.push_back(int(Q)); }
		for (const StepStatus T : S.Steps) { K.push_back(int(T)); }
		K.insert(K.end(), S.Counts.begin(), S.Counts.end());
		K.insert(K.end(), S.Crowds.begin(), S.Crowds.end());
		K.insert(K.end(), S.Given.begin(), S.Given.end());
		for (const std::int64_t D : S.Deadlines) { K.push_back(D == TimerOff ? -1 : D - S.NowMs); }
		return K;
	}

	/** Whether this is a known state from which the quest can no longer be completed. */
	bool IsDead(const State& S) const
	{
		const auto It = Ids.find(Key(S));
		return It != Ids.end() && !Nodes[std::size_t(It->second)].bAlive &&
			!IsFinished(Nodes[std::size_t(It->second)].S.Quests[std::size_t(Root)]);
	}

	/** The same with other times left. */
	static std::vector<std::int64_t> KeyWithoutTime(State S)
	{
		for (std::int64_t& Deadline : S.Deadlines)
		{
			Deadline = Deadline == TimerOff ? TimerOff : S.NowMs;
		}
		return Key(S);
	}

	/** Whether there is a time, with everything else as in this dead end, at which it is one and nothing ever ends the quest. */
	bool LastsForeverAtSomeTime(const State& S) const
	{
		const std::vector<std::int64_t> Wanted = KeyWithoutTime(S);
		return std::any_of(Nodes.begin(), Nodes.end(), [&](const Node& Mine)
			{ return !Mine.bAlive && !Mine.bForced && KeyWithoutTime(Mine.S) == Wanted && !FailsByItself(Mine.S); });
	}

	/** Whether the quest fails in the end if nobody does anything. */
	bool FailsByItself(const State& S) const
	{
		std::set<int> Path;
		const auto Visit = [&](auto&& Self, int Id) -> bool
		{
			const Node& Mine = Nodes[std::size_t(Id)];
			if (IsFinished(Mine.S.Quests[std::size_t(Root)]) || Mine.ByTime.empty() || !Path.insert(Id).second)
			{
				return Mine.S.Quests[std::size_t(Root)] == QuestStatus::Failed;
			}
			const bool bFails = std::all_of(Mine.ByTime.begin(), Mine.ByTime.end(), [&](int To) { return Self(Self, To); });
			Path.erase(Id);
			return bFails;
		};
		return Visit(Visit, Ids.at(Key(S)));
	}

	/**
	 * Gives the same number to states that nobody could ever tell apart by watching how the quest stands, whatever is
	 * done next. Two states differ if the quest stands differently, or if doing the same in both leads to states that differ.
	 */
	std::vector<int> Futures() const
	{
		std::vector<int> Group(Nodes.size());
		for (std::size_t Count = 0;;)
		{
			std::map<std::pair<int, std::set<std::pair<std::array<int, 3>, int>>>, int> Known;
			std::vector<int> Next(Nodes.size());
			for (std::size_t Id = 0; Id < Nodes.size(); ++Id)
			{
				std::set<std::pair<std::array<int, 3>, int>> Ways;
				for (std::size_t I = 0; I < Nodes[Id].To.size(); ++I)
				{
					Ways.insert({Nodes[Id].By[I], Group[std::size_t(Nodes[Id].To[I].first)]});
				}
				const int Now = int(Nodes[Id].S.Quests[std::size_t(Root)]);
				Next[Id] = Known.try_emplace({Now, std::move(Ways)}, int(Known.size())).first->second;
			}
			Group = std::move(Next);
			if (Known.size() == Count)
			{
				return Group;
			}
			Count = Known.size();
		}
	}

	using Pairs = std::set<std::pair<int, int>>;

	struct Races
	{
		Pairs Must; // each of the two events makes a difference to how the quest can go on, so this has to be found
		Pairs May;  // each of the two events changes something, though perhaps nothing that ever makes a difference
	};

	/**
	 * Pairs of events of two players for which one order ruins the quest and the other does not. An order ruins the quest
	 * if the quest has then failed or can no longer be finished, unless the first event has just finished it: what a
	 * quest that starts again after that comes to has nothing to do with the order. An event that would do nothing by
	 * itself takes no part in a race: its player was too early, not too slow. Without chance and timers.
	 */
	Races RuinousRaces(const std::shared_ptr<const Program>& P) const
	{
		Races Found;
		Machine M(P);
		const std::vector<int> Future = Futures();
		const int NumEvents = int(P->Events.size());
		const auto StatusOf = [&](const State& S) { return S.Quests[std::size_t(Root)]; };
		for (const Node& Mine : Nodes)
		{
			const auto Run = [&](std::vector<std::pair<int, int>> Acts)
			{
				M.SetState(Mine.S);
				for (const auto& [E, Player] : Acts)
				{
					M.Raise(E, Player);
				}
				State After = M.Get();
				std::fill(After.Runs.begin(), After.Runs.end(), 0);
				return After;
			};
			const auto Ruins = [&](const std::pair<int, int>& First, const std::pair<int, int>& Second)
			{
				if (StatusOf(Mine.S) != QuestStatus::Completed && StatusOf(Run({First})) == QuestStatus::Completed)
				{
					return false;
				}
				const State End = Run({First, Second});
				return (StatusOf(End) == QuestStatus::Failed && !P->Quests[std::size_t(Root)].bRepeatable) || IsDead(End);
			};
			const auto Changes = [&](const std::pair<int, int>& Act) { return Key(Run({Act})) != Key(Mine.S); };
			const auto Matters = [&](const std::pair<int, int>& Act)
			{
				return Future[std::size_t(Ids.at(Key(Run({Act}))))] != Future[std::size_t(Ids.at(Key(Mine.S)))];
			};
			for (int A = 0; A < NumEvents * MaxPlayers && Mine.bExpanded &&
				(!IsFinished(Mine.S.Quests[std::size_t(Root)]) || P->Quests[std::size_t(Root)].bRepeatable); ++A)
			{
				for (int B = A + 1; B < NumEvents * MaxPlayers; ++B)
				{
					const std::pair<int, int> First(A / MaxPlayers, A % MaxPlayers), Second(B / MaxPlayers, B % MaxPlayers);
					const auto CanAct = [&](const std::pair<int, int>& Act)
					{
						const Event& E = P->Events[std::size_t(Act.first)];
						return !E.bWorld && !E.bBuiltIn && (Mine.S.Present >> Act.second & 1) != 0;
					};
					if (First.second != Second.second && CanAct(First) && CanAct(Second) &&
						Ruins(First, Second) != Ruins(Second, First) && Changes(First) && Changes(Second))
					{
						const std::pair<int, int> Both(std::min(First.first, Second.first), std::max(First.first, Second.first));
						Found.May.insert(Both);
						if (Matters(First) && Matters(Second))
						{
							Found.Must.insert(Both);
						}
					}
				}
			}
		}
		return Found;
	}

	class Tries final : public Chooser
	{
	public:
		explicit Tries(const Program& InP) : P(InP) {}
		std::int32_t Roll(int F, int) override
		{
			const Fact& Mine = P.Facts[std::size_t(F)];
			if (At == Picks.size())
			{
				Picks.push_back(0);
				Sizes.push_back(Mine.High - Mine.Low + 1);
			}
			return Mine.Low + Picks[At++];
		}
		std::int32_t Reveal(int, int) override { return 0; }
		bool Next()
		{
			At = 0;
			while (!Picks.empty() && ++Picks.back() >= Sizes.back())
			{
				Picks.pop_back();
				Sizes.pop_back();
			}
			return !Picks.empty();
		}

	private:
		const Program& P;
		std::vector<int> Picks, Sizes;
		std::size_t At = 0;
	};

	Exhaustive(const std::shared_ptr<const Program>& Shared, int InRoot, std::size_t Limit) : Root(InRoot)
	{
		const Program& P = *Shared;
		std::map<int, std::deque<int>> Queue;
		SeenLog Seen;
		Seen.Conditions.assign(P.Nodes.size(), 0);
		Seen.Steps.assign(P.Steps.size(), 0);
		Machine M(Shared);
		M.KeepOutputs(false);
		M.SetLog(&Seen);
		bool bTime = false, bLoopsAtStart = false;
		std::vector<int> HeldAtStart;
		std::array<int, 3> Doing{};
		const auto Arrive = [&](int From, int Cost, bool bReliable, State S)
		{
			std::fill(S.Runs.begin(), S.Runs.end(), 0);
			const auto [It, bNew] = Ids.try_emplace(Key(S), int(Nodes.size()));
			if (bNew)
			{
				Nodes.emplace_back().S = S;
				for (const std::int64_t D : S.Deadlines)
				{
					Nodes.back().bForced |= D != TimerOff && D <= S.NowMs;
				}
			}
			if (From >= 0)
			{
				Nodes[std::size_t(From)].To.push_back({It->second, bReliable});
				Nodes[std::size_t(From)].By.push_back(Doing);
				if (bTime)
				{
					Nodes[std::size_t(From)].ByTime.push_back(It->second);
				}
			}
			if (Cost < Nodes[std::size_t(It->second)].Cost)
			{
				Nodes[std::size_t(It->second)].Cost = Cost;
				Queue[Cost].push_back(It->second);
			}
		};
		const auto Try = [&](int From, int Cost, bool bReliable, const State& Base, auto&& Act)
		{
			Tries Luck(P);
			M.SetChooser(&Luck);
			int Outcomes = 0;
			do
			{
				if (++Outcomes > 4096)
				{
					bComplete = false; // chance inside an endless loop
					return;
				}
				M.SetState(Base);
				Act();
				if (M.WasEndless() || (From < 0 && bLoopsAtStart))
				{
					EndlessCost = std::min(EndlessCost, Cost);
					continue;
				}
				for (const int Reward : From < 0 ? HeldAtStart : M.HeldBack())
				{
					if (P.Rewards[std::size_t(Reward)].Quest == Root)
					{
						const auto [It, bNew] = HeldBack.try_emplace(Reward, Cost);
						It->second = std::min(It->second, Cost);
					}
				}
				Arrive(From, Cost, bReliable, M.Get());
			} while (Luck.Next());
		};
		for (int Players = P.MinPlayers; Players <= P.MaxParty; ++Players)
		{
			Try(-1, 0, true, Machine::Fresh(P), [&]
			{
				M.Restart();
				bLoopsAtStart = M.WasEndless();
				HeldAtStart.clear();
				for (int I = 0; I < Players; ++I)
				{
					M.AddPlayer("");
					bLoopsAtStart |= M.WasEndless();
					HeldAtStart.insert(HeldAtStart.end(), M.HeldBack().begin(), M.HeldBack().end());
				}
			});
		}
		while (!Queue.empty() && bComplete)
		{
			auto& Front = Queue.begin()->second;
			const int Cost = Queue.begin()->first;
			if (Front.empty())
			{
				Queue.erase(Queue.begin());
				continue;
			}
			const int Id = Front.front();
			Front.pop_front();
			if (Nodes[std::size_t(Id)].bExpanded || Nodes[std::size_t(Id)].Cost != Cost)
			{
				continue;
			}
			bComplete = bComplete && Nodes.size() < Limit;
			Nodes[std::size_t(Id)].bExpanded = true;
			const State S = Nodes[std::size_t(Id)].S;
			if (IsFinished(S.Quests[std::size_t(Root)]) && !P.Quests[std::size_t(Root)].bRepeatable)
			{
				continue;
			}
			if (Nodes[std::size_t(Id)].bForced)
			{
				bTime = true;
				Doing = {0, 0, 0};
				Try(Id, Cost + 1, true, S, [&] { M.Advance(S.NowMs, 1); });
				bTime = false;
				continue;
			}
			if (std::any_of(S.Deadlines.begin(), S.Deadlines.end(), [](std::int64_t D) { return D != TimerOff; }))
			{
				State Later = S;
				++Later.NowMs;
				bTime = true;
				Doing = {1, 0, 0};
				Arrive(Id, Cost, true, Later);
				bTime = false;
			}
			for (int Slot = 0; Slot < MaxPlayers; ++Slot)
			{
				const bool bHere = (S.Present >> Slot & 1) != 0;
				for (int E = 0; E < int(P.Events.size()); ++E)
				{
					const Event& Mine = P.Events[std::size_t(E)];
					if (!Mine.bBuiltIn && (Mine.bWorld ? Slot == 0 : bHere))
					{
						Doing = {2, E, Slot};
						Try(Id, Cost + 1, !Mine.bChance, S, [&] { M.Raise(E, Slot); });
					}
				}
				for (int F = 0; F < int(P.Facts.size()); ++F)
				{
					const Fact& Mine = P.Facts[std::size_t(F)];
					for (int V = Mine.Low; V <= Mine.High && Mine.bWorld && (Mine.bPlayer ? bHere : Slot == 0); ++V)
					{
						const bool bFree = Mine.Direction == 0 && !Mine.bChance;
						Doing = {3 + V - Mine.Low, F, Slot};
						Try(Id, Cost + (bFree ? 0 : 1), !Mine.bChance, S, [&] { M.SetFact(F, Mine.bPlayer ? Slot : None, V); });
					}
				}
				if (bHere && std::popcount(S.Present) > P.MinPlayers)
				{
					Doing = {-1, 0, Slot};
					Try(Id, Cost + 1, false, S, [&] { M.RemovePlayer(Slot); });
				}
			}
			if (std::popcount(S.Present) < P.MaxParty)
			{
				Doing = {-2, 0, 0};
				Try(Id, Cost + 1, false, S, [&] { M.AddPlayer(""); });
			}
		}
		States = Nodes.size();
		std::vector<std::vector<int>> Before(Nodes.size());
		std::vector<int> Open;
		for (int Id = 0; Id < int(Nodes.size()); ++Id)
		{
			const QuestStatus Status = Nodes[std::size_t(Id)].S.Quests[std::size_t(Root)];
			for (const auto& [To, bReliable] : Nodes[std::size_t(Id)].To)
			{
				if (bReliable || Status == QuestStatus::Waiting)
				{
					Before[std::size_t(To)].push_back(Id);
				}
			}
			if (Status == QuestStatus::Completed)
			{
				Nodes[std::size_t(Id)].bAlive = true;
				Open.push_back(Id);
			}
		}
		while (!Open.empty())
		{
			const int Id = Open.back();
			Open.pop_back();
			for (const int From : Before[std::size_t(Id)])
			{
				if (!Nodes[std::size_t(From)].bAlive)
				{
					Nodes[std::size_t(From)].bAlive = true;
					Open.push_back(From);
				}
			}
		}
		for (std::size_t Id = 0; Id < Nodes.size(); ++Id)
		{
			if (!Nodes[Id].bAlive && !Nodes[Id].bForced && !IsFinished(Nodes[Id].S.Quests[std::size_t(Root)]))
			{
				DeadCost = std::min(DeadCost, Nodes[Id].Cost);
			}
		}
		for (int I = 0; I < int(P.Steps.size()); ++I)
		{
			if (P.Steps[std::size_t(I)].Quest == Root)
			{
				if (Seen.Steps[std::size_t(I)] >> int(StepStatus::Running) & 1) { Running.insert(I); }
				if (Seen.Steps[std::size_t(I)] >> int(StepStatus::Done) & 1) { Done.insert(I); }
			}
		}
	}
};

// ---------------------------------------------------------------------- playing back a trace

class Told final : public Chooser
{
public:
	std::int32_t Roll(int F, int Slot) override
	{
		for (std::size_t I = 0; I < Rolls.size(); ++I)
		{
			if (Rolls[I].Fact == F && Rolls[I].Player == Slot)
			{
				const std::int32_t Value = Rolls[I].Value;
				Rolls.erase(Rolls.begin() + std::ptrdiff_t(I));
				return Value;
			}
		}
		return 0;
	}
	std::int32_t Reveal(int, int) override { return 0; }
	std::vector<FactValue> Rolls;
};

/** Plays the trace of a problem in a real game from the beginning. False if any step of it could not happen as told. */
inline bool Play(const std::shared_ptr<const Program>& P, const Problem& Mine, Machine& Game)
{
	const std::vector<TraceStep>& Trace = Mine.Trace;
	Told Luck;
	Game = Machine(P);
	Game.SetChooser(&Luck);
	bool bFits = true;
	for (std::size_t I = 0; I < Trace.size(); ++I)
	{
		const TraceStep& Step = Trace[I];
		Luck.Rolls.insert(Luck.Rolls.end(), Step.Rolls.begin(), Step.Rolls.end());
		// Timers that run out at the same moment do so in one call.
		for (std::size_t J = I + 1; J < Trace.size() && Step.Kind == Act::Timer && Trace[J].Kind == Act::Timer && Trace[J].AtMs == Step.AtMs; ++J)
		{
			Luck.Rolls.insert(Luck.Rolls.end(), Trace[J].Rolls.begin(), Trace[J].Rolls.end());
		}
		if (Step.Kind == Act::Begin)
		{
			Game.SetState(Machine::Fresh(*P));
			Game.Restart();
			for (int N = 0; N < Step.Value; ++N)
			{
				Game.AddPlayer("");
			}
			continue;
		}
		if (Step.Kind == Act::Timer)
		{
			const bool bDue = Game.Get().Deadlines[std::size_t(Step.Index)] == Step.AtMs;
			const bool bTied = I > 0 && Trace[I - 1].Kind == Act::Timer && Trace[I - 1].AtMs == Step.AtMs;
			bFits = bFits && (bDue || bTied);
			if (bDue)
			{
				Game.Advance(Step.AtMs);
			}
			Luck.Rolls.clear();
			continue;
		}
		const State Before = Game.Get();
		Game.Advance(Step.AtMs);
		// No timer may come in between unannounced, except in another quest that has no influence.
		const Quest& Its = P->Quests[std::size_t(Mine.Quest)];
		for (int S = Its.FirstStep; S < Its.FirstStep + Its.NumSteps; ++S)
		{
			const std::size_t At = std::size_t(S);
			bFits = bFits && Before.Steps[At] == Game.Get().Steps[At] && Before.Crowds[At] == Game.Get().Crowds[At] &&
				Before.Deadlines[At * 2] == Game.Get().Deadlines[At * 2] && Before.Deadlines[At * 2 + 1] == Game.Get().Deadlines[At * 2 + 1];
		}
		if (Step.Kind == Act::Wait)
		{
			continue;
		}
		Result Outcome = Result::Applied;
		for (int N = 0; N < Step.Times; ++N)
		{
			Outcome = Step.Kind == Act::Event ? Game.Raise(Step.Index, Step.Player) :
				Step.Kind == Act::SetFact ? Game.SetFact(Step.Index, Step.Player, Step.Value) :
				Step.Kind == Act::Join ? (Game.AddPlayer("") == Step.Player ? Result::Applied : Result::Invalid) :
				Game.RemovePlayer(Step.Player) ? Result::Applied : Result::Invalid;
			// Who comes second in a race may find nothing left to do.
			bFits = bFits && (Outcome == Result::Applied || (Mine.Kind == Problem::What::Race && I + 1 == Trace.size()));
		}
		Luck.Rolls.clear();
	}
	Game.SetChooser(nullptr);
	return bFits;
}

// ---------------------------------------------------------------------- random quests

enum class Size
{
	Small, // so that every state can be walked through
	Wide,  // few steps too, but up to three players and the rarer ways to combine things
	Big
};

/** Writes quests that use every part of the format, right by construction. */
class Writer
{
public:
	Writer(std::uint64_t Seed, Size InSize) : D(Seed), bBig(InSize == Size::Big), bWide(InSize == Size::Wide) {}

	std::string Write()
	{
		const int Most = bBig ? 1 + D.Roll(4) : 1 + D.Roll(bWide ? 3 : 2);
		const int Least = D.Chance(70) ? 1 : 1 + D.Roll(Most);
		Text = "players " + std::to_string(Least) + (Most > Least ? ".." + std::to_string(Most) : "") + "\n";
		const int NumFacts = 1 + D.Roll(bBig ? 5 : 2), NumWorld = D.Roll(bBig ? 4 : 3), NumEvents = 2 + D.Roll(bBig ? 5 : 2);
		for (int I = 0; I < NumFacts; ++I)
		{
			AddFact("f" + std::to_string(I), false);
		}
		for (int I = 0; I < NumWorld; ++I)
		{
			AddFact("w" + std::to_string(I), true);
		}
		for (int I = 0; I < NumEvents; ++I)
		{
			const bool bWorld = I > 0 && D.Chance(25);
			const std::string Name = "e" + std::to_string(I);
			Text += (bWorld && D.Chance(40) ? "chance " : "") + std::string(bWorld ? "world " : "") + "event " + Name;
			Text += D.Chance(25) ? " if " + Condition(!bWorld, 1) + "\n" : "\n";
			(bWorld ? WorldEvents : PlayerEvents).push_back(Name);
		}
		for (int I = D.Roll(3); I > 0; --I)
		{
			const bool bLeft = D.Chance(50);
			const bool bWorld = !bLeft && !WorldEvents.empty() && D.Chance(30);
			Text += "rule on " + (bLeft ? std::string(D.Chance(70) ? "player_left" : "player_joined") : D.Pick(bWorld ? WorldEvents : PlayerEvents));
			Text += (D.Chance(60) ? " if " + Condition(!bWorld, 1) : "") + " do " + Effect(!bWorld);
			Text += (Wide(40) ? ", " + Effect(!bWorld) : "") + "\n";
		}
		const int NumQuests = D.Chance(bBig ? 50 : 20) ? 2 : 1;
		for (int Q = 0; Q < NumQuests; ++Q)
		{
			AddQuest("q" + std::to_string(Q));
		}
		return Text;
	}

private:
	struct Known
	{
		std::string Name;
		bool bPlayer, bWorld;
		int Kind; // 0 bool, 1 number, 2 choice
	};

	void AddFact(const std::string& Name, bool bWorld)
	{
		Known F{Name, D.Chance(35), bWorld, D.Roll(3)};
		if (F.Kind == 1 && D.Chance(40))
		{
			F.Kind = 0;
		}
		Text += (bWorld && D.Chance(25) ? "chance " : "") + std::string(bWorld ? "world " : "") + (F.bPlayer ? "player " : "") + "fact " + Name + ": ";
		Text += F.Kind == 0 ? "bool" : F.Kind == 1 ? "0..3" : "a | b | c";
		if (D.Chance(30))
		{
			Text += " = " + Value(F.Kind);
		}
		if (bWorld && F.Kind != 2 && D.Chance(40))
		{
			Text += D.Chance(50) ? " only rises" : " only falls";
		}
		Text += "\n";
		Facts.push_back(F);
	}

	std::string Value(int Kind)
	{
		return Kind == 0 ? (D.Chance(50) ? "true" : "false") : Kind == 1 ? std::to_string(D.Roll(4)) : std::string(1, char('a' + D.Roll(3)));
	}

	std::string Atom(bool bActor)
	{
		const Known& F = D.Pick(Facts);
		std::string Part = (F.bPlayer ? "player." : "") + F.Name;
		if (F.Kind == 0)
		{
			Part = (D.Chance(35) ? "not " : "") + Part;
		}
		else if (F.Kind == 1)
		{
			static const std::vector<std::string> Signs{"==", "!=", "<", "<=", ">", ">="};
			Part += " " + D.Pick(Signs) + " " + std::to_string(D.Roll(4));
		}
		else
		{
			Part += (D.Chance(70) ? " == " : " != ") + Value(2);
			for (const Known& Other : Facts)
			{
				if (Other.Kind == 2 && Other.Name != F.Name && !Other.bPlayer && D.Chance(20))
				{
					Part = (F.bPlayer ? "player." : "") + F.Name + " == " + Other.Name;
				}
			}
		}
		if (F.bPlayer && !bActor)
		{
			const int Way = D.Roll(4);
			return Way == 0 ? "all(" + Part + ")" : Way == 1 ? "count(" + Part + ") >= " + std::to_string(1 + D.Roll(2)) :
				Way == 2 ? "count(" + Part + ") == players" : "any(" + Part + ")";
		}
		return Part;
	}

	bool Wide(int Percent) { return bWide && D.Chance(Percent); }

	std::string Condition(bool bActor, int Depth)
	{
		if (Wide(8))
		{
			static const std::vector<std::string> Words{"done(", "active(", "failed("};
			return (D.Chance(30) ? "not " : "") + D.Pick(Words) + "q0)";
		}
		if (Wide(4))
		{
			static const std::vector<std::string> Others{"players < 2", "players == 2", "players == 3", "players != 1"};
			return D.Pick(Others);
		}
		if (Depth > 0 && D.Chance(35))
		{
			return "(" + Condition(bActor, Depth - 1) + (D.Chance(50) ? " and " : " or ") + Condition(bActor, Depth - 1) + ")";
		}
		if (!StepNames.empty() && D.Chance(10))
		{
			return (D.Chance(70) ? "done(" : "active(") + D.Pick(StepNames) + ")";
		}
		if (D.Chance(5))
		{
			return "players >= " + std::to_string(1 + D.Roll(2));
		}
		return Atom(bActor);
	}

	std::string Effect(bool bActor)
	{
		for (int Try = 0; Try < 5 && bActor && Wide(25); ++Try)
		{
			const Known& F = D.Pick(Facts);
			if (F.bPlayer && !F.bWorld)
			{
				return "everyone." + F.Name + " = " + Value(F.Kind) + ", player." + F.Name + " = " + Value(F.Kind); // it changes hands
			}
		}
		for (int Try = 0; Try < 20; ++Try)
		{
			const Known& F = D.Pick(Facts);
			if (!F.bWorld)
			{
				const std::string Name = (F.bPlayer ? (bActor && D.Chance(70) ? "player." : "everyone.") : "") + F.Name;
				return F.Kind == 1 && D.Chance(60) ? Name + (D.Chance(70) ? " += " : " -= ") + std::to_string(1 + D.Roll(2)) :
					Name + " = " + (D.Chance(12) ? "random" : Value(F.Kind));
			}
		}
		return "f0 = f0";
	}

	std::string Duration() { return "0.00" + std::to_string(1 + D.Roll(4)) + "s"; }

	void AddQuest(const std::string& Name)
	{
		Text += "quest " + Name + "\n";
		const bool bByEvent = D.Chance(25);
		const bool bByOther = bByEvent && Wide(40);
		static const std::vector<std::string> BuiltIn{"player_joined", "player_left"};
		Text += bByOther ? "  start on " + D.Pick(WorldEvents.empty() || D.Chance(40) ? BuiltIn : WorldEvents) + "\n" :
			bByEvent ? "  start on " + D.Pick(PlayerEvents) + "\n" : D.Chance(15) ? "  start when " + Condition(false, 0) + "\n" : "";
		Text += bByEvent && D.Chance(40) ? "  repeatable\n" : "";
		Text += D.Chance(15) ? "  fail when " + Condition(false, 1) + "\n" : "";
		Text += D.Chance(15) ? "  reward prize\n" : "";
		if (Wide(25))
		{
			AddFact("own_" + Name, false);
		}
		const int NumSteps = bBig ? 3 + D.Roll(7) : 2 + D.Roll(3);
		std::vector<std::string> Mine;
		std::vector<int> bReplaced;
		for (int I = 0; I < NumSteps; ++I)
		{
			const std::string Step = "s" + std::to_string(I);
			Text += "  step " + Step + "\n";
			Text += I > 0 && D.Chance(15) ? "    optional\n" : "";
			const bool bInstead = I > 0 && D.Chance(12) && !bReplaced[std::size_t(I - 1)];
			if (bInstead)
			{
				Text += "    instead of " + Mine.back() + " when " + Condition(false, 0) + "\n";
			}
			else if (I > 0 && D.Chance(75))
			{
				Text += "    after " + D.Pick(Mine);
				Text += D.Chance(20) ? " or " + D.Pick(Mine) : "";
				Text += D.Chance(20) ? ", " + D.Pick(Mine) : "";
				Text += "\n";
			}
			bReplaced.push_back(bInstead);
			Text += !bInstead && D.Chance(20) ? "    choice c0\n" : "";
			Text += D.Chance(15) ? "    only if " + Condition(false, bWide) + "\n" : "";
			Text += D.Chance(8) ? "    skip when " + Condition(false, 0) + "\n" : "";
			const int Way = D.Roll(10);
			bool bActor = false, bWaits = false;
			if (Way < 6)
			{
				const bool bWorld = !WorldEvents.empty() && D.Chance(20);
				Text += "    on " + D.Pick(bWorld ? WorldEvents : PlayerEvents);
				bActor = !bWorld;
				if (D.Chance(20))
				{
					Text += " " + std::to_string(2 + D.Roll(2)) + " times";
				}
				else if (!bWorld && D.Chance(25))
				{
					static const std::vector<std::string> Crowds{" by all players", " by 2 players", " by 2 or all players"};
					const std::string Crowd = D.Pick(Crowds);
					Text += Crowd + ((bBig || bWide) && Crowd != Crowds[1] && D.Chance(40) ? " except " + Condition(true, 0) : "");
					Text += D.Chance(50) ? " within " + Duration() : "";
					bActor = false;
				}
				Text += D.Chance(35) ? " if " + Condition(!bWorld, 1) + "\n" : "\n";
			}
			else if (Way < 8)
			{
				Text += "    when " + Condition(false, 1) + "\n";
			}
			else
			{
				Text += "    wait " + Duration() + "\n";
				bWaits = true;
			}
			bool bFails = false;
			if (!bWaits && D.Chance(25))
			{
				Text += "    limit " + Duration() + "\n";
				bFails = true;
			}
			if (D.Chance(12))
			{
				Text += "    fail when " + Condition(false, 0) + "\n";
				bFails = true;
			}
			if (D.Chance(12))
			{
				const bool bOther = Wide(30);
				Text += "    fail on " + (bOther ? D.Pick(WorldEvents.empty() ? BuiltIn : WorldEvents) : D.Pick(PlayerEvents)) + (!bOther && D.Chance(40) ? " if " + Condition(true, 0) : "") + "\n";
				bFails = true;
			}
			if (bFails)
			{
				static const std::vector<std::string> Ways{"retry", "skip", "ends quest"};
				Text += "    failure " + (D.Chance(30) ? "retry from " + (Wide(70) && I > 0 ? D.Pick(Mine) : Step) : D.Pick(Ways)) + (D.Chance(30) ? " do " + Effect(false) : "") + "\n";
			}
			Text += D.Chance(60) ? "    do " + Effect(bActor) + (D.Chance(30) ? ", " + Effect(bActor) : "") + "\n" : "";
			Text += D.Chance(20) ? "    reward " + std::string(D.Chance(50) ? "prize" : "points 50") + (bActor && D.Chance(50) ? " to player" : "") + "\n" : "";
			Mine.push_back(Step);
			StepNames.push_back(Name + "." + Step);
		}
	}

	Dice D;
	bool bBig, bWide;
	std::string Text;
	std::vector<Known> Facts;
	std::vector<std::string> PlayerEvents, WorldEvents, StepNames;
};
}
