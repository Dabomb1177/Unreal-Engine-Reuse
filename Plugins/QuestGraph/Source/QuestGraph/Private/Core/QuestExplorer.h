#pragma once

#include "Core/QuestChecker.h"

#include <algorithm>
#include <bit>
#include <deque>
#include <map>
#include <optional>
#include <set>
#include <tuple>
#include <unordered_map>
#include <utility>

/** How the checker walks through everything that can happen. */
namespace reuse::questgraph
{
inline constexpr int MaxOutcomes = 4096;         // of one action that chance decides
inline constexpr int MaxRaceOutcomes = 256;      // the same for two events at the same moment
inline constexpr std::int32_t MaxValues = 4096;  // of one fact that is followed value by value
inline constexpr std::int32_t NoBound = 1 << 29; // larger than any difference between two timers
inline constexpr std::size_t MaxPieces = 200;    // into which the times left in one state may fall
inline constexpr int NoCost = 1 << 30;
inline constexpr std::uint32_t EdgesPerAction = 50; // that can be followed in the time one action takes
inline constexpr int MostStates = 100'000'000;
inline constexpr std::int64_t ActionsPerState = 40; // on average; quests need about 15

template <class T> std::size_t Ix(T Index) { return std::size_t(Index); }

/** Keeps each different thing once and gives it a number, from 0 on. */
template <class T> class Collection
{
public:
	std::uint32_t Add(const T& Item)
	{
		const auto [It, bNew] = Ids.try_emplace(Item, std::uint32_t(Items.size()));
		if (bNew)
		{
			Items.push_back(&It->first);
		}
		return It->second;
	}
	const T& operator[](std::uint32_t Id) const { return *Items[Id]; }

private:
	std::map<T, std::uint32_t> Ids;
	std::vector<const T*> Items;
};

// ---------------------------------------------------------------------- values that make a difference

/**
 * The values of a fact that conditions can tell apart. If conditions only ask whether a round is at least 10, then
 * 1 to 9 are one class and 10 and above another, and trying one value of each class tries them all.
 */
struct Classes
{
	std::vector<std::int32_t> Lows; // the lowest value of each class, rising. For a Choice, one member of each class
	bool bTooMany = false;

	int Of(std::int32_t Value) const
	{
		return int(std::upper_bound(Lows.begin(), Lows.end(), Value) - Lows.begin()) - 1;
	}
	std::int32_t Highest(int Class, const Fact& F) const
	{
		return Ix(Class) + 1 < Lows.size() ? Lows[Ix(Class) + 1] - 1 : F.High;
	}
};

inline std::vector<Classes> FindClasses(const Program& P)
{
	std::vector<std::set<std::int32_t>> Cuts(P.Facts.size());
	std::vector<bool> bAll(P.Facts.size());
	for (const Node& N : P.Nodes)
	{
		if (N.Kind == Op::Pair)
		{
			bAll[Ix(N.A)] = bAll[Ix(N.B)] = true;
		}
		else if (N.Kind == Op::Value)
		{
			std::set<std::int32_t>& Mine = Cuts[Ix(N.A)];
			if (N.Compare == Cmp::Eq || N.Compare == Cmp::Ne || N.Compare == Cmp::Lt || N.Compare == Cmp::Ge)
			{
				Mine.insert(N.Number);
			}
			if (N.Compare != Cmp::Lt && N.Compare != Cmp::Ge)
			{
				Mine.insert(N.Number + 1);
			}
		}
	}
	const auto NoteAdds = [&](const std::vector<Effect>& Effects)
	{
		for (const Effect& E : Effects)
		{
			bAll[Ix(E.Fact)] = bAll[Ix(E.Fact)] || E.How == Change::Add;
		}
	};
	for (const Rule& R : P.Rules)
	{
		NoteAdds(R.Effects);
	}
	for (const Step& S : P.Steps)
	{
		NoteAdds(S.Effects);
		NoteAdds(S.FailEffects);
	}
	std::vector<Classes> Result(P.Facts.size());
	for (std::size_t F = 0; F < P.Facts.size(); ++F)
	{
		const Fact& Mine = P.Facts[F];
		Classes& C = Result[F];
		C.bTooMany = bAll[F] && Mine.High - Mine.Low >= MaxValues;
		C.Lows.push_back(Mine.Low);
		if (bAll[F] && !C.bTooMany)
		{
			for (std::int32_t Value = Mine.Low + 1; Value <= Mine.High; ++Value)
			{
				C.Lows.push_back(Value);
			}
			continue;
		}
		for (const std::int32_t Cut : Cuts[F])
		{
			if (Cut > Mine.Low && Cut <= Mine.High)
			{
				C.Lows.push_back(Cut);
			}
		}
	}
	return Result;
}

// ---------------------------------------------------------------------- time

/**
 * All the ways the running timers can stand to each other: bounds on the differences between the times they have
 * left, in milliseconds (a difference bound matrix). Entry (I, J) is the most that timer I can have left beyond
 * timer J; row and column 0 stand for zero. This decides exactly which timer can run out first.
 */
class Zone
{
public:
	explicit Zone(std::vector<int> InTimers = {}, std::int32_t Each = 0)
		: Timers(std::move(InTimers)), Size(Timers.size() + 1), Most(Size * Size, Each)
	{
		for (std::size_t I = 0; I < Size; ++I)
		{
			Bound(I, I) = Bound(0, I) = 0;
		}
	}

	std::int32_t& Bound(std::size_t I, std::size_t J) { return Most[I * Size + J]; }
	std::int32_t Bound(std::size_t I, std::size_t J) const { return Most[I * Size + J]; }
	void Cut(std::size_t I, std::size_t J, std::int32_t Limit) { Bound(I, J) = std::min(Bound(I, J), Limit); }
	std::size_t PlaceOf(int Timer) const { return Ix(std::find(Timers.begin(), Timers.end(), Timer) - Timers.begin()) + 1; }

	/** Makes every bound as narrow as the others imply. False if nothing satisfies them all. */
	bool Tighten()
	{
		for (std::size_t K = 0; K < Size; ++K)
		{
			for (std::size_t I = 0; I < Size; ++I)
			{
				for (std::size_t J = 0; J < Size; ++J)
				{
					Cut(I, J, Bound(I, K) + Bound(K, J));
				}
			}
		}
		for (std::size_t I = 0; I < Size; ++I)
		{
			if (Bound(I, I) < 0)
			{
				return false;
			}
		}
		return true;
	}

	/** Any amount of time passes, up to the moment the first timer runs out. */
	void Pass()
	{
		for (std::size_t I = 1; I < Size; ++I)
		{
			Bound(0, I) = 0;
		}
		Tighten();
	}

	/** Every timer has some time left. */
	bool Unforce()
	{
		for (std::size_t I = 1; I < Size; ++I)
		{
			Cut(0, I, -1);
		}
		return Tighten();
	}

	/** Leaves only what this timer running out allows, or, for None, anything else that happens. */
	bool Narrow(int Expired)
	{
		const std::size_t Place = Expired == None ? Size : PlaceOf(Expired);
		for (std::size_t I = 1; I < Size; ++I)
		{
			// Timers that run out at the same moment do so in their order in the file, and before anything else.
			Cut(0, I, I < Place ? -1 : 0);
		}
		if (Expired != None)
		{
			Cut(Place, 0, 0);
		}
		return Tighten();
	}

	bool Contains(const Zone& Other) const
	{
		return std::equal(Most.begin(), Most.end(), Other.Most.begin(), [](std::int32_t Mine, std::int32_t Its) { return Mine >= Its; });
	}
	bool operator<(const Zone& Other) const { return std::tie(Timers, Most) < std::tie(Other.Timers, Other.Most); }

	std::vector<int> Timers;
	std::size_t Size;
	std::vector<std::int32_t> Most;
};

/** Takes Part out of each of the Pieces. False if that leaves too many. */
inline bool Subtract(std::vector<Zone>& Pieces, const Zone& Part)
{
	std::vector<Zone> Rest;
	for (Zone& Piece : Pieces)
	{
		bool bLeft = true;
		for (std::size_t I = 0; I < Part.Size && bLeft; ++I)
		{
			for (std::size_t J = 0; J < Part.Size && bLeft; ++J)
			{
				if (Part.Bound(I, J) < Piece.Bound(I, J))
				{
					Zone Outside = Piece;
					Outside.Cut(J, I, -Part.Bound(I, J) - 1);
					if (Outside.Tighten())
					{
						Rest.push_back(std::move(Outside));
					}
					Piece.Cut(I, J, Part.Bound(I, J));
					bLeft = Piece.Tighten();
				}
			}
		}
	}
	Pieces = std::move(Rest);
	return Pieces.size() <= MaxPieces;
}

// ---------------------------------------------------------------------- trying every outcome of chance

/** Answers every question of the machine, and counts through all combinations of answers. */
class Script final : public Chooser
{
public:
	explicit Script(const std::vector<Classes>& InClasses) : AllClasses(InClasses) {}

	void Restart(std::vector<std::int32_t> Given = {})
	{
		Picks.clear();
		for (const std::int32_t Pick : Given)
		{
			Picks.push_back({Pick, 0});
		}
		Rewind();
	}
	void Rewind()
	{
		At = 0;
		Reveals.clear();
		Rolls.clear();
	}
	/** Moves on to the next combination. False when there is none left. */
	bool Next()
	{
		Picks.resize(At);
		while (!Picks.empty() && ++Picks.back().first >= Picks.back().second)
		{
			Picks.pop_back();
		}
		Rewind();
		return !Picks.empty();
	}
	std::vector<std::int32_t> Answers() const
	{
		std::vector<std::int32_t> Result;
		for (std::size_t I = 0; I < At; ++I)
		{
			Result.push_back(Picks[I].first);
		}
		return Result;
	}

	std::int32_t Roll(int F, int Slot) override
	{
		const Classes& C = AllClasses[Ix(F)];
		const std::int32_t Value = C.Lows[Ix(Pick(int(C.Lows.size())))];
		Rolls.push_back({F, Slot, Value});
		return Value;
	}
	std::int32_t Reveal(int F, int Slot) override
	{
		const Classes& C = AllClasses[Ix(F)];
		const std::int32_t Value = C.Lows[Ix(Pick(int(C.Lows.size())))];
		Reveals.push_back({F, Slot, Value});
		return Value;
	}

	std::vector<FactValue> Reveals;
	std::vector<FactValue> Rolls;

private:
	std::int32_t Pick(int Count)
	{
		if (At == Picks.size())
		{
			Picks.push_back({0, Count});
		}
		Picks[At].second = Count;
		return Picks[At++].first;
	}

	const std::vector<Classes>& AllClasses;
	std::vector<std::pair<std::int32_t, std::int32_t>> Picks; // the answer, and how many there are
	std::size_t At = 0;
};

// ---------------------------------------------------------------------- exploring

struct Action
{
	Act Kind = Act::Begin;
	int Index = None, Player = None;
	std::int32_t Value = 0;
	bool bReliable = true; // players can count on it, or bring it about
	int Cost = 1;
	std::uint32_t ScriptId = 0;
};

/** What matters from here on, which depends only on how far quests and steps have come. */
struct Phase
{
	std::vector<int> DeadQuests, DeadShared, DeadPrivate, FreeShared, FreePrivate, SameAsSkipped;
	std::vector<bool> bRewardMatters;
	std::vector<int> Events;     // that something may react to now
	std::vector<int> WorldFacts; // whose change may matter now or later
	bool bPlayersMatter = false;
};

/**
 * Explores one quest and whatever influences it. States that no future can tell apart are kept once:
 * - players are interchangeable, so they are sorted;
 * - facts that nothing will read again are forgotten, and with them finished steps and unrelated quests;
 * - facts that the game changes freely stay unknown until something looks at them;
 * - values that no condition tells apart are tried once;
 * - "20 times" is one action that costs 20, when nothing else listens.
 * None of these loses or invents a way of playing, and the shortest way keeps its length.
 */
class Explorer
{
public:
	Explorer(std::shared_ptr<const Program> InOriginal, int InRoot, int InMaxStates, int InMaxMegabytes)
		: Original(std::move(InOriginal)), Root(InRoot), MaxStates(std::clamp(InMaxStates, 1, MostStates)),
		  MaxActions(MaxStates * ActionsPerState), RaceBudget(MaxActions),
		  MaxMegabytes(std::max(1, InMaxMegabytes))
	{
		std::shared_ptr<Program> Copy = std::make_shared<Program>(*Original);
		FoldCounts(*Copy);
		AllClasses = FindClasses(*Copy);
		for (std::size_t F = 0; F < Copy->Facts.size(); ++F)
		{
			// One value stands for each class everywhere, so that equal states are found to be equal.
			Fact& Mine = Copy->Facts[F];
			const Classes& C = AllClasses[F];
			Mine.Default = Mine.bWorld && !C.bTooMany ? C.Lows[Ix(C.Of(Mine.Default))] : Mine.Default;
		}
		Model = Copy;
		P = Model.get();
		Seen.Conditions.assign(P->Nodes.size(), 0);
		Seen.Steps.assign(P->Steps.size(), 0);
		M = Machine(Model);
		Blank = Machine::Fresh(*P);
		M.SetLog(&Seen);
		M.KeepOutputs(false);
		std::map<std::string, std::vector<int>> ByName;
		for (std::size_t R = 0; R < P->Rewards.size(); ++R)
		{
			if (P->Rewards[R].Amount == 0 && P->Rewards[R].Quest == Root)
			{
				ByName[P->Rewards[R].Name].push_back(int(R));
			}
		}
		for (auto& [Name, Lines] : ByName)
		{
			if (Lines.size() > 1)
			{
				SameReward.push_back(std::move(Lines));
			}
		}
		Scripts.Add({});
		Zones.Add(Zone());
		Turns.Add({None});
		LayOut();
	}

	// ------------------------------------------------------------------ results

	struct Info
	{
		int Cost = NoCost;
		std::uint32_t Parent = 0;
		Action How;
		std::uint32_t FirstEdge = 0, NumEdges = 0;
		std::uint32_t Zone = 0;
		bool bExpanded = false;
		bool bAlive = false;  // the quest can still be completed
		bool bCanFail = false;
		QuestStatus Status = QuestStatus::Waiting;
	};
	static constexpr std::uint32_t NoNode = 0xFFFFFFFF;

	std::vector<Info> Nodes;
	std::set<std::string> Limits;
	std::int64_t NumActions = 0;
	SeenLog Seen;
	/** Where something went wrong during an action: the state before it and the action, cheapest first. */
	struct Incident
	{
		int Cost = NoCost;
		std::uint32_t From = NoNode;
		Action How;
	};
	std::map<int, Incident> HeldBack; // by reward
	Incident Endless;
	std::map<std::uint32_t, Zone> TooLate; // states that are dead only if the timers stand like this

	// ------------------------------------------------------------------ driving

	void BeginAll()
	{
		for (int Players = P->MinPlayers; Players <= P->MaxParty; ++Players)
		{
			Action How;
			How.Value = Players;
			How.Cost = 0;
			TryAll(NoNode, How);
		}
	}

	void BeginFrom(const Machine& Now)
	{
		Live = &Now;
		bOnlyReliable = true;
		Action How;
		How.Cost = 0;
		Arrive(NoNode, How, Beginning(), Zone());
	}

	/** Visits states, cheapest first. Stops early when Visit returns true. */
	template <class F> void Explore(F&& Visit)
	{
		for (std::size_t Cost = 0; Cost < Buckets.size(); ++Cost)
		{
			for (std::size_t I = 0; I < Buckets[Cost].size(); ++I)
			{
				const std::uint32_t Id = Buckets[Cost][I];
				if (Nodes[Id].bExpanded || Nodes[Id].Cost != int(Cost))
				{
					continue;
				}
				if (Visit(Id))
				{
					return;
				}
				if (Nodes.size() >= Ix(MaxStates))
				{
					Limits.insert("more than " + std::to_string(MaxStates) + " states");
					return;
				}
				if (Packed.size() * sizeof(Packed[0]) + PhaseBytes > Ix(MaxMegabytes) << 20)
				{
					Limits.insert("more than " + std::to_string(MaxMegabytes) + " MB");
					return;
				}
				Expand(Id);
				if (NumActions >= MaxActions)
				{
					Limits.insert("more than " + std::to_string(MaxActions) + " actions");
					return;
				}
			}
			std::vector<std::uint32_t>().swap(Buckets[Cost]);
		}
	}

	State StateOf(std::uint32_t Id) const
	{
		State Result = Blank;
		Unpack(Id, Result);
		return Result;
	}

	/** Marks the states from which the quest can be completed. States not explored to the end count as if it could. */
	void FindAlive()
	{
		std::vector<std::uint32_t> First(Nodes.size() + 2, 0), From(Edges.size()), Way(Edges.size());
		for (const std::uint32_t Edge : Edges)
		{
			++First[(Edge >> 1) + 2];
		}
		for (std::size_t I = 2; I < First.size(); ++I)
		{
			First[I] += First[I - 1];
		}
		for (std::uint32_t Id = 0; Id < Nodes.size(); ++Id)
		{
			for (std::uint32_t E = Nodes[Id].FirstEdge; E < Nodes[Id].FirstEdge + Nodes[Id].NumEdges; ++E)
			{
				// Before a quest starts nobody is stuck in it, so chance may still bring its beginning.
				const bool bUsable = (Edges[E] & 1) != 0 || Nodes[Id].Status == QuestStatus::Waiting;
				std::uint32_t& Place = First[(Edges[E] >> 1) + 1];
				From[Place] = Id << 1 | std::uint32_t(bUsable);
				Way[Place++] = E;
			}
		}
		const auto ForEachBefore = [&](std::uint32_t Id, auto&& Visit)
		{
			for (std::uint32_t I = First[Id]; I < First[Id + 1]; ++I)
			{
				if (From[I] & 1)
				{
					Visit(From[I] >> 1, Way[I]);
				}
			}
		};
		const auto Spread = [&](bool Info::* Mark, auto&& Starts)
		{
			std::vector<std::uint32_t> Open;
			const auto Reach = [&](std::uint32_t Id, std::uint32_t)
			{
				if (!(Nodes[Id].*Mark))
				{
					Nodes[Id].*Mark = true;
					Open.push_back(Id);
				}
			};
			for (std::uint32_t Id = 0; Id < Nodes.size(); ++Id)
			{
				if (Starts(Nodes[Id]))
				{
					Reach(Id, 0);
				}
			}
			while (!Open.empty())
			{
				const std::uint32_t Id = Open.back();
				Open.pop_back();
				ForEachBefore(Id, Reach);
			}
		};
		const auto IsGoal = [](const Info& I) { return I.Status == QuestStatus::Completed || !I.bExpanded; };
		Spread(&Info::bAlive, IsGoal);
		Spread(&Info::bCanFail, [](const Info& I) { return I.Status == QuestStatus::Failed; });

		// A state stands for many ways the timers can stand to each other, and only some of them may still lead to
		// the end. Going backwards from the end collects exactly these.
		std::vector<std::vector<Zone>> Good(Nodes.size());
		std::vector<std::pair<std::uint32_t, Zone>> Open;
		bool bTooMany = false;
		const auto IsTimed = [&](std::uint32_t Id) { return Nodes[Id].bAlive && Nodes[Id].Zone != 0 && !IsGoal(Nodes[Id]); };
		const auto GoBack = [&](std::uint32_t Id, const Zone& Now)
		{
			ForEachBefore(Id, [&](std::uint32_t Before, std::uint32_t Edge)
			{
				Zone New;
				std::vector<Zone>& Mine = Good[Before];
				if (!IsTimed(Before) || !Rewind(Zones[Nodes[Before].Zone], Turns[EdgeTurns[Edge]], Now, New) ||
					std::any_of(Mine.begin(), Mine.end(), [&](const Zone& Known) { return Known.Contains(New); }))
				{
					return;
				}
				std::erase_if(Mine, [&](const Zone& Known) { return New.Contains(Known); });
				bTooMany |= Mine.size() >= MaxPieces;
				if (Mine.size() < MaxPieces)
				{
					Mine.push_back(New);
					Open.push_back({Before, std::move(New)});
				}
			});
		};
		for (std::uint32_t Id = 0; Id < Nodes.size(); ++Id)
		{
			if (Nodes[Id].bAlive && !IsTimed(Id))
			{
				GoBack(Id, Zones[Nodes[Id].Zone]);
			}
			while (!Open.empty())
			{
				const auto [At, Now] = std::move(Open.back());
				Open.pop_back();
				GoBack(At, Now);
			}
		}
		for (std::uint32_t Id = 0; Id < Nodes.size() && !bTooMany; ++Id)
		{
			std::vector<Zone> Rest;
			if (IsTimed(Id))
			{
				Rest.push_back(Zones[Nodes[Id].Zone]);
				Rest.resize(Rest[0].Unforce() ? 1 : 0);
			}
			for (std::size_t I = 0; I < Good[Id].size() && !Rest.empty(); ++I)
			{
				bTooMany |= !Subtract(Rest, Good[Id][I]);
			}
			if (!Rest.empty() && !bTooMany)
			{
				TooLate.emplace(Id, Rest[0]);
			}
		}
		if (bTooMany)
		{
			TooLate.clear();
			Limits.insert("timers can stand to each other in too many ways");
		}
	}

	bool IsDead(std::uint32_t Id) const { return !Nodes[Id].bAlive && !IsFinished(Nodes[Id].Status); }

	/** Whether the quest fails if from now on nothing happens but timers running out, whatever chance decides. */
	bool FailsByItself(std::uint32_t Id, Zone Now, int Depth = 0)
	{
		if (IsFinished(Nodes[Id].Status) || Now.Timers.empty() || !Nodes[Id].bExpanded || Depth > 1000)
		{
			return Nodes[Id].Status == QuestStatus::Failed;
		}
		Now.Pass();
		// While it is being looked into, the answer is no: whoever comes back to it goes round in circles.
		const auto [It, bNew] = Dooms.try_emplace({Id, Zones.Add(Now)}, false);
		if (!bNew)
		{
			return It->second;
		}
		bool bAny = false, bAll = true;
		for (std::uint32_t E = Nodes[Id].FirstEdge; E < Nodes[Id].FirstEdge + Nodes[Id].NumEdges && bAll; ++E)
		{
			const std::vector<std::int32_t>& Turn = Turns[EdgeTurns[E]];
			Zone Then = Now;
			if (Turn[0] != None && Then.Narrow(Turn[0]))
			{
				const std::uint32_t To = Edges[E] >> 1;
				bAny = true;
				bAll = FailsByItself(To, Continue(Then, Zones[Nodes[To].Zone].Timers, Turn), Depth + 1);
			}
		}
		return It->second = bAny && bAll;
	}

	Zone ZoneOf(std::uint32_t Id) const { return Zones[Nodes[Id].Zone]; }

	// ------------------------------------------------------------------ races

	/** An event as one player can raise it in some state, with what the game and chance have to add to it. */
	struct Move
	{
		int Event = None, Player = None;
		std::vector<FactValue> Reveals;
		std::vector<FactValue> Rolls;
	};
	struct Race
	{
		std::uint32_t At = NoNode;
		Move First, Second; // in the order that is worse
		State AfterBad, AfterGood;
		State KeptBad, KeptGood; // the same without what no longer matters
		bool bRuins = false;
	};

	/**
	 * Two different players act in this state, in both orders. Calls Found for each pair whose order matters for
	 * good: one order ruins the quest, or neither outcome can still turn into the other.
	 */
	template <class W, class F> void FindRaces(std::uint32_t Id, W&& Wanted, F&& Found)
	{
		if (RaceBudget <= 0 || !ZoneOf(Id).Unforce() || !Nodes[Id].bExpanded ||
			(IsFinished(Nodes[Id].Status) && !P->Quests[Ix(Root)].bRepeatable))
		{
			return;
		}
		State Base = StateOf(Id);
		const Phase& Ph = PhaseOf(Base);
		if (P->MaxParty >= 2 && std::popcount(Base.Present) < 2)
		{
			if (Ph.bPlayersMatter)
			{
				return;
			}
			Base.Present = 3;
		}
		std::vector<Move> All;
		Script Answers(AllClasses);
		const auto Kept = [&](State S)
		{
			Forget(S); // without sorting the players: which of them has something can be all that changes
			return S;
		};
		MarkCounts(Base);
		const std::vector<std::uint64_t> Before = Pack(Kept(Base));
		const int Players = std::popcount(Base.Present);
		for (const int Event : Ph.Events)
		{
			for (int Player = 0; Player < Players && !P->Events[Ix(Event)].bWorld; ++Player)
			{
				// Of players who are alike the first two are enough.
				if (Player >= 2 && SamePlayer(Base, Player, Player - 1) && SamePlayer(Base, Player, Player - 2))
				{
					continue;
				}
				Move E;
				E.Event = Event;
				E.Player = Player;
				Action How{Act::Event, Event, Player};
				Answers.Restart();
				int Outcomes = 0;
				do
				{
					if (!SpendOnRaces())
					{
						return;
					}
					if (RunAction(Base, How, Answers) && !M.WasEndless() &&
						(M.Get().Counts != Base.Counts || Pack(Kept(M.Get())) != Before))
					{
						E.Reveals = Answers.Reveals;
						E.Rolls = Answers.Rolls;
						All.push_back(E);
					}
				} while (++Outcomes < MaxRaceOutcomes && Answers.Next());
				if (Outcomes >= MaxRaceOutcomes)
				{
					LimitRaces();
				}
			}
		}
		for (std::size_t I = 0; I < All.size(); ++I)
		{
			for (std::size_t J = I + 1; J < All.size(); ++J)
			{
				const Move &A = All[I], &B = All[J];
				const bool bAgree = std::none_of(A.Reveals.begin(), A.Reveals.end(), [&](const FactValue& R)
				{
					return std::any_of(B.Reveals.begin(), B.Reveals.end(), [&](const FactValue& O)
						{ return O.Fact == R.Fact && O.Player == R.Player && O.Value != R.Value; });
				});
				if (A.Player != B.Player && bAgree && Wanted(A.Event, B.Event))
				{
					FindRacesOf(Id, Base, A, B, Found);
				}
			}
		}
	}

	/** False when no more time is left for races. */
	bool SpendOnRaces()
	{
		if (--RaceBudget <= 0)
		{
			Limits.insert("too many events can happen at the same moment");
		}
		return RaceBudget > 0;
	}

	void LimitRaces()
	{
		Limits.insert("two events at the same moment have more than " + std::to_string(MaxRaceOutcomes) + " outcomes");
	}

	template <class F> void FindRacesOf(std::uint32_t Id, State& Base, const Move& A, const Move& B, F&& Found)
	{
		std::vector<std::pair<Move, Move>> Open{{A, B}};
		for (int Outcomes = 0; !Open.empty(); ++Outcomes)
		{
			if (Outcomes == MaxRaceOutcomes)
			{
				LimitRaces();
				return;
			}
			if (!SpendOnRaces())
			{
				return;
			}
			Race R;
			R.At = Id;
			std::tie(R.First, R.Second) = std::move(Open.back());
			Open.pop_back();
			State Known = Base;
			for (const std::vector<FactValue>* Reveals : {&R.First.Reveals, &R.Second.Reveals})
			{
				for (const FactValue& Mine : *Reveals)
				{
					Cell(Known, Mine.Fact, Mine.Player) = Mine.Value;
				}
			}
			bool bLostB = false, bLostA = false, bDoneByA = false, bDoneByB = false;
			std::optional<FactValue> Asked;
			if (!RunPair(Known, R.First, R.Second, R.AfterBad, bLostB, bDoneByA, Asked) ||
				!RunPair(Known, R.Second, R.First, R.AfterGood, bLostA, bDoneByB, Asked))
			{
				continue;
			}
			if (Asked)
			{
				// Only the second one had to look at this, so it was not decided yet.
				for (const std::int32_t Value : AllClasses[Ix(Asked->Fact)].Lows)
				{
					Open.push_back({R.First, R.Second});
					Open.back().first.Reveals.push_back({Asked->Fact, Asked->Player, Value});
				}
				continue;
			}
			R.KeptBad = R.AfterBad;
			R.KeptGood = R.AfterGood;
			Normalize(R.KeptBad);
			Normalize(R.KeptGood);
			if (Pack(R.KeptBad) == Pack(R.KeptGood))
			{
				continue;
			}
			const std::uint32_t FoundAB = Find(Base, R.AfterBad), FoundBA = Find(Base, R.AfterGood);
			if (FoundAB == NoNode || FoundBA == NoNode)
			{
				Limits.insert("two events at the same moment lead to where the search did not get");
				continue;
			}
			const bool bRuinedAB = !bDoneByA && IsRuined(FoundAB), bRuinedBA = !bDoneByB && IsRuined(FoundBA);
			R.bRuins = bRuinedAB != bRuinedBA;
			// Coming second and changing nothing is how "first come, first served" looks.
			if (!R.bRuins && (bLostA || bLostB || CanBecome(FoundAB, FoundBA) || CanBecome(FoundBA, FoundAB) || RaceBudget <= 0))
			{
				continue;
			}
			if (bRuinedBA)
			{
				std::swap(R.First, R.Second);
				std::swap(R.AfterBad, R.AfterGood);
				std::swap(R.KeptBad, R.KeptGood);
			}
			Found(std::move(R));
		}
	}

	// ------------------------------------------------------------------ traces

	/** What a trace has after the way to a state. */
	struct Ending
	{
		const Action* Last; // one more action
		const Zone* Timers; // how the timers have to stand in the end
		const Race* Both;   // two more events at the same moment
	};

	/**
	 * Turns the way to a state into things a real game can go through: names the players, sets the facts that were
	 * left open, and finds times that let every timer run out when it should. End becomes the game after all of it.
	 */
	std::vector<TraceStep> BuildTrace(std::uint32_t Id, Machine& End, const Ending& After)
	{
		std::vector<Action> Way;
		for (std::uint32_t At = Id; At != NoNode; At = Nodes[At].Parent)
		{
			Way.push_back(Nodes[At].How);
		}
		std::reverse(Way.begin(), Way.end());
		if (Live)
		{
			Way.erase(Way.begin()); // the game is already at the first state
		}
		if (After.Last)
		{
			Way.push_back(*After.Last);
		}
		std::int64_t EndMs = 0;
		std::array<int, MaxPlayers> Who{}; // the person in each slot in the end
		const std::vector<Walked> Walk = WalkAgain(Way, After, Who, EndMs);

		std::map<int, int> SlotOf; // of each person in the real game
		ReplayChooser Chance(Original->Facts);
		std::vector<TraceStep> Trace;
		End = Live ? *Live : Machine(Original);
		const std::int64_t StartMs = End.Get().NowMs;
		End.SetChooser(&Chance);
		for (int Slot = 0; Live && Slot < MaxPlayers; ++Slot)
		{
			if (End.IsPresent(Slot))
			{
				SlotOf[Slot] = Slot;
			}
		}
		const auto Add = [&](TraceStep Step)
		{
			const bool bLater = !Trace.empty() && Trace.back().AtMs < Step.AtMs && Step.Kind != Act::Wait;
			Step.Text = (bLater ? "after " + Duration(Step.AtMs - Trace.back().AtMs) + ": " : "") + StepText(Step);
			Trace.push_back(std::move(Step));
		};
		const auto FindSlot = [&](int Person, std::int64_t AtMs)
		{
			if (!SlotOf.count(Person))
			{
				TraceStep Join;
				Join.Kind = Act::Join;
				Join.AtMs = AtMs;
				PlayStep(End, Join);
				SlotOf[Person] = Join.Player;
				Add(Join);
			}
			return SlotOf[Person];
		};
		const auto InGame = [&](FactValue R)
		{
			const auto It = SlotOf.find(R.Player);
			R.Player = It == SlotOf.end() ? None : It->second;
			return R;
		};
		const auto SetFact = [&](const FactValue& R, int Slot, std::int64_t AtMs)
		{
			TraceStep Set;
			Set.Kind = Act::SetFact;
			Set.Index = R.Fact;
			Set.Player = Slot;
			Set.Value = R.Value;
			Set.AtMs = AtMs;
			if (End.Value(R.Fact, Slot) != R.Value)
			{
				PlayStep(End, Set);
				Add(Set);
			}
		};
		for (std::size_t I = 0; I < Walk.size();)
		{
			// Timers that run out at the same moment do so within one call, so they are prepared together.
			std::size_t Until = I + 1;
			while (Walk[I].How.Kind == Act::Timer && Until < Walk.size() && Walk[Until].How.Kind == Act::Timer &&
				Walk[Until].AtMs == Walk[I].AtMs)
			{
				++Until;
			}
			for (int Slot = 0; Walk[I].How.Kind == Act::Begin && Slot < Walk[I].How.Value; ++Slot)
			{
				SlotOf[Slot] = Slot;
			}
			if (Walk[I].How.Kind == Act::Join)
			{
				SlotOf[Walk[I].Person] = std::countr_one(End.Get().Present);
			}
			std::vector<FactValue> Rolls;
			for (std::size_t J = I; J < Until; ++J)
			{
				for (const FactValue& R : Walk[J].Rolls)
				{
					Rolls.push_back(InGame(R));
				}
			}
			Chance.Set(Rolls);
			const std::int64_t AtMs = StartMs + Walk[I].AtMs;
			const std::int64_t BeforeMs = AtMs - (Walk[I].How.Kind == Act::Timer ? 1 : 0);
			if (Walk[I].How.Kind != Act::Begin)
			{
				End.Advance(BeforeMs);
			}
			for (std::size_t J = I; J < Until; ++J)
			{
				for (const FactValue& R : Walk[J].Reveals)
				{
					SetFact(R, R.Player == None ? None : FindSlot(R.Player, BeforeMs), BeforeMs);
				}
			}
			for (; I < Until; ++I)
			{
				const Walked& Mine = Walk[I];
				TraceStep Step;
				Step.Kind = Mine.How.Kind;
				Step.Index = Mine.How.Index;
				Step.Value = Mine.How.Value;
				Step.AtMs = AtMs;
				for (const FactValue& R : Mine.Rolls)
				{
					Step.Rolls.push_back(InGame(R));
				}
				Step.Times = Step.Kind == Act::Event ? 0 : 1;
				if (Step.Kind == Act::Begin)
				{
					End.SetState(Machine::Fresh(*Original));
					End.Restart();
				}
				else if (Step.Kind != Act::Join && Mine.Person != None)
				{
					Step.Player = FindSlot(Mine.Person, AtMs);
				}
				PlayStep(End, Step);
				if (Step.Kind == Act::Leave)
				{
					SlotOf.erase(Mine.Person);
				}
				Add(Step);
			}
		}
		if (StartMs + EndMs > End.Get().NowMs)
		{
			TraceStep Wait;
			Wait.Kind = Act::Wait;
			Wait.AtMs = StartMs + EndMs;
			Wait.Value = std::int32_t(Wait.AtMs - End.Get().NowMs);
			PlayStep(End, Wait);
			Add(Wait);
		}
		if (After.Both)
		{
			const std::int64_t AtMs = End.Get().NowMs;
			std::array<TraceStep, 2> Steps;
			for (const Move* Mine : {&After.Both->First, &After.Both->Second})
			{
				TraceStep& Step = Steps[Mine == &After.Both->Second];
				Step.Kind = Act::Event;
				Step.Index = Mine->Event;
				Step.Player = FindSlot(Who[Ix(Mine->Player)], AtMs);
				Step.AtMs = AtMs;
				for (FactValue R : Mine->Rolls)
				{
					R.Player = R.Player == None ? None : Who[Ix(R.Player)];
					Step.Rolls.push_back(InGame(R));
				}
				for (const FactValue& R : Mine->Reveals)
				{
					SetFact(R, R.Player == None ? None : FindSlot(Who[Ix(R.Player)], AtMs), AtMs);
				}
			}
			for (TraceStep Early : Steps)
			{
				// What has to happen several times is about to happen for the last time.
				Early.Times = TimesLeft(End, Early.Index) - 1;
				Early.Rolls.clear();
				if (Early.Times > 0)
				{
					PlayStep(End, Early);
					Add(Early);
				}
			}
			for (TraceStep& Step : Steps)
			{
				Chance.Set(Step.Rolls);
				PlayStep(End, Step);
				Add(Step);
			}
		}
		End.SetChooser(nullptr);
		return Trace;
	}

private:
	/** Feeds the outcomes of a trace to a real machine. */
	class ReplayChooser final : public Chooser
	{
	public:
		explicit ReplayChooser(const std::vector<Fact>& InFacts) : Facts(InFacts) {}
		void Set(const std::vector<FactValue>& Rolls) { Left = Rolls; }
		std::int32_t Roll(int F, int Slot) override
		{
			const auto It = std::find_if(Left.begin(), Left.end(), [&](const FactValue& R) { return R.Fact == F && R.Player == Slot; });
			if (It == Left.end())
			{
				return Facts[Ix(F)].Low; // something this quest does not depend on
			}
			const std::int32_t Value = It->Value;
			Left.erase(It);
			return Value;
		}
		std::int32_t Reveal(int F, int Slot) override
		{
			Asked = Asked ? Asked : FactValue{F, Slot, 0};
			return Facts[Ix(F)].Default;
		}

		std::optional<FactValue> Asked; // the first fact that was still open

	private:
		const std::vector<Fact>& Facts;
		std::vector<FactValue> Left;
	};

	// ------------------------------------------------------------------ preparing

	/** "on X 20 times" becomes "on X" at a cost of 20 where the 19 times before can change nothing else. */
	void FoldCounts(Program& Copy)
	{
		// For each step, the steps that must have been passed before it can start.
		std::vector<std::set<int>> Needs(Copy.Steps.size());
		std::vector<bool> bKnown(Copy.Steps.size());
		const auto Find = [&](auto&& Self, int S) -> const std::set<int>&
		{
			if (!bKnown[Ix(S)])
			{
				bKnown[Ix(S)] = true;
				for (const std::vector<int>& AnyOf : Copy.Steps[Ix(S)].After)
				{
					std::set<int> InAll;
					for (std::size_t I = 0; I < AnyOf.size(); ++I)
					{
						// A step that is skipped may have been so before anything that it comes after.
						const bool bSkips = Copy.Steps[Ix(AnyOf[I])].SkipWhen != None;
						std::set<int> Mine = bSkips ? std::set<int>() : Self(Self, AnyOf[I]);
						Mine.insert(AnyOf[I]);
						if (I > 0)
						{
							std::erase_if(Mine, [&](int Other) { return !InAll.count(Other); });
						}
						InAll = Mine;
					}
					Needs[Ix(S)].insert(InAll.begin(), InAll.end());
				}
			}
			return Needs[Ix(S)];
		};
		Weights.assign(Copy.Steps.size(), 1);
		std::vector<bool> bFold(Copy.Steps.size(), true);
		for (const Event& E : Copy.Events)
		{
			for (const Listener& L : E.Listeners)
			{
				if (L.Kind != Reacts::StepDone || Copy.Steps[Ix(L.Index)].Times == 1)
				{
					continue;
				}
				for (const Listener& Other : E.Listeners)
				{
					const bool bSameQuest = (Other.Kind == Reacts::QuestStart && Other.Index == Copy.Steps[Ix(L.Index)].Quest) ||
						((Other.Kind == Reacts::StepDone || Other.Kind == Reacts::StepFail) &&
							Copy.Steps[Ix(Other.Index)].Quest == Copy.Steps[Ix(L.Index)].Quest);
					const bool bNeverTogether = bSameQuest && (Other.Kind == Reacts::QuestStart ||
						Find(Find, Other.Index).count(L.Index) || Find(Find, L.Index).count(Other.Index));
					const bool bItself = Other.Kind == L.Kind && Other.Index == L.Index;
					bFold[Ix(L.Index)] = bFold[Ix(L.Index)] && (bItself || bNeverTogether);
				}
			}
		}
		for (std::size_t S = 0; S < Copy.Steps.size(); ++S)
		{
			if (bFold[S])
			{
				Weights[S] = std::exchange(Copy.Steps[S].Times, 1);
			}
		}
	}

	/** Decides how many bits each part of a state takes. Parts that never matter take none. */
	void LayOut()
	{
		const Phase& Start = PhaseOf(Blank);
		bQuestMatters.assign(P->Quests.size(), true);
		for (const int Q : Start.DeadQuests)
		{
			bQuestMatters[Ix(Q)] = false;
		}
		bRewardTracked = Start.bRewardMatters;
		const auto Bits = [](std::int64_t Values) { return int(std::bit_width(std::uint64_t(Values - 1))); };
		const auto FactBits = [&](const std::vector<int>& Facts, const std::vector<int>& Dead)
		{
			std::vector<int> Result;
			for (const int F : Facts)
			{
				const Fact& Mine = P->Facts[Ix(F)];
				const bool bDead = std::find(Dead.begin(), Dead.end(), Mine.Index) != Dead.end();
				Result.push_back(bDead ? 0 : Bits(std::int64_t(Mine.High) - Mine.Low + 2)); // and one for Unknown
				if (!bDead && AllClasses[Ix(F)].bTooMany)
				{
					Limits.insert("fact " + Mine.Name + " has too many values to follow; give it a smaller range");
				}
			}
			return Result;
		};
		SharedBits = FactBits(P->SharedFacts, Start.DeadShared);
		PrivateBits = FactBits(P->PrivateFacts, Start.DeadPrivate);
		int Total = 5;
		for (const int B : SharedBits)
		{
			Total += B;
		}
		int PerPlayer = 0;
		for (const int B : PrivateBits)
		{
			PerPlayer += B;
		}
		for (std::size_t Q = 0; Q < P->Quests.size(); ++Q)
		{
			Total += bQuestMatters[Q] ? 2 : 0;
		}
		for (const Step& S : P->Steps)
		{
			const bool bMatters = bQuestMatters[Ix(S.Quest)];
			StepBits.push_back(bMatters ? 3 : 0);
			CountBits.push_back(bMatters ? Bits(S.Times) : 0);
			Total += StepBits.back() + CountBits.back();
			PerPlayer += bMatters && S.Crowd > 0;
		}
		for (const bool bTracked : bRewardTracked)
		{
			PerPlayer += bTracked;
		}
		Words = Ix(Total + PerPlayer * P->MaxParty + 63) / 64;
		Table.assign(1 << 12, NoNode);
	}

	// ------------------------------------------------------------------ what still matters

	void ReadsOf(int Condition, std::vector<bool>& bFact, std::vector<bool>& bStep, std::vector<bool>& bQuest, bool& bPlayers) const
	{
		VisitCondition(*P, Condition, [&](const Node& N)
		{
			switch (N.Kind)
			{
			case Op::Pair: bFact[Ix(N.B)] = true; [[fallthrough]];
			case Op::Value: bFact[Ix(N.A)] = true; break;
			case Op::StepDone:
			case Op::StepActive: bStep[Ix(N.A)] = bQuest[Ix(P->Steps[Ix(N.A)].Quest)] = true; break;
			case Op::QuestDone:
			case Op::QuestActive:
			case Op::QuestFailed: bQuest[Ix(N.A)] = true; break;
			case Op::PlayerCount:
			case Op::Any:
			case Op::All:
			case Op::Count: bPlayers = true; break;
			default: break;
			}
		});
	}

	/** Steps that may be worked on now or later. */
	std::vector<bool> MayRun(const State& S) const
	{
		std::vector<bool> bMay(P->Steps.size());
		for (std::size_t I = 0; I < P->Steps.size(); ++I)
		{
			const Quest& Q = P->Quests[Ix(P->Steps[I].Quest)];
			const QuestStatus Status = S.Quests[Ix(P->Steps[I].Quest)];
			bMay[I] = Q.bRepeatable || Status == QuestStatus::Waiting ||
				(Status == QuestStatus::Active && !IsResolved(S.Steps[I]));
		}
		for (bool bMore = true; bMore;)
		{
			bMore = false;
			for (std::size_t I = 0; I < P->Steps.size(); ++I)
			{
				for (std::size_t R = 0; bMay[I] && R < P->Steps[I].Resets.size(); ++R)
				{
					bMore |= !bMay[Ix(P->Steps[I].Resets[R])];
					bMay[Ix(P->Steps[I].Resets[R])] = true;
				}
			}
		}
		return bMay;
	}

	const Phase& PhaseOf(const State& S)
	{
		PhaseKey.clear();
		for (const QuestStatus Status : S.Quests)
		{
			PhaseKey += char(Status);
		}
		for (const StepStatus Status : S.Steps)
		{
			PhaseKey += char(Status);
		}
		const auto [It, bNew] = Phases.try_emplace(PhaseKey);
		if (bNew)
		{
			It->second = MakePhase(S);
			PhaseBytes += PhaseKey.size() + It->second.bRewardMatters.size() / 8 + sizeof(Phase);
			for (const std::vector<int>* List : {&It->second.DeadQuests, &It->second.DeadShared, &It->second.DeadPrivate, &It->second.FreeShared,
				&It->second.FreePrivate, &It->second.SameAsSkipped, &It->second.Events, &It->second.WorldFacts})
			{
				PhaseBytes += List->size() * sizeof(int);
			}
		}
		return It->second;
	}

	bool MayStart(const State& S, int Q) const
	{
		return S.Quests[Ix(Q)] == QuestStatus::Waiting || P->Quests[Ix(Q)].bRepeatable;
	}

	Phase MakePhase(const State& S) const
	{
		const std::vector<bool> bMay = MayRun(S);
		std::vector<bool> bFact(P->Facts.size()), bStep(P->Steps.size()), bQuest(P->Quests.size()), bRule(P->Rules.size());
		bool bPlayers = false;
		bQuest[Ix(Root)] = true;
		const bool bOver = IsFinished(S.Quests[Ix(Root)]) && !P->Quests[Ix(Root)].bRepeatable;

		const auto Writes = [&](const std::vector<Effect>& Effects)
		{
			return std::any_of(Effects.begin(), Effects.end(), [&](const Effect& E) { return bFact[Ix(E.Fact)]; });
		};
		const auto CanReact = [&](const Listener& L, bool bNow)
		{
			switch (L.Kind)
			{
			case Reacts::Rule: return bool(bRule[Ix(L.Index)]);
			case Reacts::QuestStart: return bQuest[Ix(L.Index)] && MayStart(S, L.Index) &&
				(!bNow || S.Quests[Ix(L.Index)] != QuestStatus::Active);
			default: return bQuest[Ix(P->Steps[Ix(L.Index)].Quest)] &&
				(bNow ? S.Steps[Ix(L.Index)] == StepStatus::Running : bool(bMay[Ix(L.Index)]));
			}
		};
		// What matters makes whatever it reads matter, and so does whatever can change that, until nothing is added.
		const auto Size = [&]
		{
			std::int64_t Marks = bPlayers;
			for (const std::vector<bool>* Marked : {&bFact, &bStep, &bQuest, &bRule})
			{
				Marks += std::count(Marked->begin(), Marked->end(), true);
			}
			return Marks;
		};
		for (std::int64_t Before = -1; !bOver && Before != Size();)
		{
			Before = Size();
			for (int Q = 0; Q < int(P->Quests.size()); ++Q)
			{
				const Quest& Mine = P->Quests[Ix(Q)];
				if (IsFinished(S.Quests[Ix(Q)]) && !Mine.bRepeatable)
				{
					continue;
				}
				for (int I = Mine.FirstStep; I < Mine.FirstStep + Mine.NumSteps && !bQuest[Ix(Q)]; ++I)
				{
					bQuest[Ix(Q)] = bMay[Ix(I)] && (Writes(P->Steps[Ix(I)].Effects) || Writes(P->Steps[Ix(I)].FailEffects));
				}
				if (!bQuest[Ix(Q)])
				{
					continue;
				}
				ReadsOf(Mine.StartWhen, bFact, bStep, bQuest, bPlayers);
				ReadsOf(Mine.FailWhen, bFact, bStep, bQuest, bPlayers);
				for (int I = Mine.FirstStep; I < Mine.FirstStep + Mine.NumSteps; ++I)
				{
					const Step& T = P->Steps[Ix(I)];
					for (const int Condition : {T.SkipWhen, T.OnlyIf, T.When, T.FailWhen, T.Except})
					{
						ReadsOf(bMay[Ix(I)] ? Condition : None, bFact, bStep, bQuest, bPlayers);
					}
					bPlayers = bPlayers || (bMay[Ix(I)] && T.Crowd > 0);
				}
			}
			for (std::size_t R = 0; R < P->Rules.size(); ++R)
			{
				bRule[R] = bRule[R] || Writes(P->Rules[R].Effects);
			}
			for (const Event& E : P->Events)
			{
				for (const Listener& L : E.Listeners)
				{
					if (CanReact(L, false))
					{
						ReadsOf(E.If, bFact, bStep, bQuest, bPlayers);
						ReadsOf(L.If, bFact, bStep, bQuest, bPlayers);
						bPlayers = bPlayers || E.bBuiltIn;
					}
				}
			}
		}

		Phase Ph;
		Ph.bRewardMatters.assign(P->Rewards.size(), false);
		const auto MayGive = [&](const Reward& R)
		{
			return R.Quest == Root && !bOver && (R.Step == None || bMay[Ix(R.Step)]);
		};
		for (const std::vector<int>& Lines : SameReward)
		{
			// What one line has given keeps the others from giving it, and also itself.
			if (std::any_of(Lines.begin(), Lines.end(), [&](int R) { return MayGive(P->Rewards[Ix(R)]); }))
			{
				bPlayers = true;
				for (const int R : Lines)
				{
					Ph.bRewardMatters[Ix(R)] = true;
				}
			}
		}
		std::vector<bool> bWatched(P->Facts.size()), bIgnoredStep(P->Steps.size()), bIgnoredQuest(P->Quests.size());
		bool bIgnored = false;
		const auto Watch = [&](int Condition) { ReadsOf(Condition, bWatched, bIgnoredStep, bIgnoredQuest, bIgnored); };
		for (std::size_t Q = 0; Q < P->Quests.size(); ++Q)
		{
			const Quest& Mine = P->Quests[Q];
			if (!bQuest[Q])
			{
				Ph.DeadQuests.push_back(int(Q));
				continue;
			}
			if (!IsFinished(S.Quests[Q]))
			{
				Watch(Mine.FailWhen);
				Watch(S.Quests[Q] == QuestStatus::Waiting ? Mine.StartWhen : None);
			}
			for (int I = Mine.FirstStep; I < Mine.FirstStep + Mine.NumSteps; ++I)
			{
				const Step& T = P->Steps[Ix(I)];
				if (IsFinished(S.Quests[Q]) && !Mine.bRepeatable)
				{
					if (!bStep[Ix(I)])
					{
						Ph.SameAsSkipped.push_back(I);
					}
				}
				else if (IsResolved(S.Steps[Ix(I)]))
				{
					const bool bAsked = bMay[Ix(I)] || bStep[Ix(I)] ||
						std::any_of(T.Followers.begin(), T.Followers.end(), [&](int Follower) { return bool(bMay[Ix(Follower)]); });
					if (!bAsked && S.Steps[Ix(I)] != StepStatus::Skipped)
					{
						Ph.SameAsSkipped.push_back(I);
					}
				}
				else if (S.Quests[Q] == QuestStatus::Active)
				{
					Watch(T.SkipWhen);
					if (PathTo(T, S.Steps) == Path::Ready)
					{
						Watch(T.OnlyIf);
						Watch(T.FailWhen);
						Watch(S.Steps[Ix(I)] == StepStatus::Running ? T.When : None);
						Watch(S.Steps[Ix(I)] == StepStatus::Running ? T.Except : None);
					}
				}
			}
		}
		for (std::size_t F = 0; F < P->Facts.size(); ++F)
		{
			const Fact& Mine = P->Facts[F];
			const bool bFree = Mine.bWorld && Mine.Direction == 0 && !Mine.bChance && !AllClasses[F].bTooMany;
			if (!bFact[F])
			{
				(Mine.bPlayer ? Ph.DeadPrivate : Ph.DeadShared).push_back(Mine.Index);
				continue;
			}
			bPlayers = bPlayers || Mine.bPlayer;
			if (bFree && !bWatched[F])
			{
				(Mine.bPlayer ? Ph.FreePrivate : Ph.FreeShared).push_back(Mine.Index);
			}
			else if (Mine.bWorld)
			{
				Ph.WorldFacts.push_back(int(F));
			}
		}
		for (std::size_t E = 0; E < P->Events.size(); ++E)
		{
			const std::vector<Listener>& Listeners = P->Events[E].Listeners;
			if (!P->Events[E].bBuiltIn &&
				std::any_of(Listeners.begin(), Listeners.end(), [&](const Listener& L) { return CanReact(L, true); }))
			{
				Ph.Events.push_back(int(E));
			}
		}
		Ph.bPlayersMatter = bPlayers;
		return Ph;
	}

	// ------------------------------------------------------------------ states

	std::int32_t& Cell(State& S, int F, int Slot) const
	{
		const Fact& Mine = P->Facts[Ix(F)];
		return Mine.bPlayer ? S.Private[Ix(Slot * P->NumPrivate + Mine.Index)] : S.Shared[Ix(Mine.Index)];
	}

	/** Compares everything a player has. */
	int ComparePlayers(const State& S, int A, int B) const
	{
		for (int I = 0; I < P->NumPrivate; ++I)
		{
			const std::int32_t Mine = S.Private[Ix(A * P->NumPrivate + I)], Other = S.Private[Ix(B * P->NumPrivate + I)];
			if (Mine != Other)
			{
				return Mine < Other ? -1 : 1;
			}
		}
		for (const std::vector<std::uint32_t>* Masks : {&S.Crowds, &S.Given})
		{
			for (const std::uint32_t Mask : *Masks)
			{
				if ((Mask >> A & 1) != (Mask >> B & 1))
				{
					return (Mask >> A & 1) != 0 ? -1 : 1;
				}
			}
		}
		return 0;
	}
	bool SamePlayer(const State& S, int A, int B) const { return ComparePlayers(S, A, B) == 0; }

	/**
	 * Takes out what nothing depends on any more. bNoTime: another timer runs out at this same moment, so the game
	 * cannot change any fact before that.
	 */
	const Phase& Forget(State& S, bool bNoTime = false)
	{
		const Phase& Ph = PhaseOf(S);
		for (const int Q : Ph.DeadQuests)
		{
			const Quest& Mine = P->Quests[Ix(Q)];
			S.Quests[Ix(Q)] = QuestStatus::Failed;
			for (int I = Mine.FirstStep; I < Mine.FirstStep + Mine.NumSteps; ++I)
			{
				S.Steps[Ix(I)] = StepStatus::Open;
				S.Counts[Ix(I)] = 0;
				S.Crowds[Ix(I)] = 0;
				S.Deadlines[Ix(I * 2)] = S.Deadlines[Ix(I * 2 + 1)] = TimerOff;
			}
		}
		for (const int I : Ph.SameAsSkipped)
		{
			S.Steps[Ix(I)] = StepStatus::Skipped;
		}
		for (const int F : Ph.DeadShared)
		{
			S.Shared[Ix(F)] = Blank.Shared[Ix(F)];
		}
		for (std::size_t I = 0; I < Ph.FreeShared.size() && !bNoTime; ++I)
		{
			S.Shared[Ix(Ph.FreeShared[I])] = Unknown;
		}
		for (std::size_t R = 0; R < S.Given.size(); ++R)
		{
			S.Given[R] = Ph.bRewardMatters[R] ? S.Given[R] : 0;
		}
		S.Runs = Blank.Runs;
		S.Random = 0;
		for (int Slot = 0; Slot < MaxPlayers; ++Slot)
		{
			for (std::size_t I = 0; I < Ph.DeadPrivate.size() && (S.Present >> Slot & 1) != 0; ++I)
			{
				S.Private[Ix(Slot * P->NumPrivate + Ph.DeadPrivate[I])] = Blank.Private[Ix(Ph.DeadPrivate[I])];
			}
			for (std::size_t I = 0; I < Ph.FreePrivate.size() && !bNoTime && (S.Present >> Slot & 1) != 0; ++I)
			{
				S.Private[Ix(Slot * P->NumPrivate + Ph.FreePrivate[I])] = Unknown;
			}
		}
		return Ph;
	}

	/** Brings a state into the form in which it is stored. Order says which slot each player had before. */
	void Normalize(State& S, std::array<int, MaxPlayers>* Order = nullptr, bool bNoTime = false)
	{
		const Phase& Ph = Forget(S, bNoTime);
		std::array<int, MaxPlayers> Sorted{};
		int Players = 0;
		for (int Slot = 0; Slot < MaxPlayers; ++Slot)
		{
			if (S.Present >> Slot & 1)
			{
				Sorted[Ix(Players++)] = Slot;
			}
		}
		for (int I = 1; I < Players; ++I)
		{
			for (int J = I; J > 0 && ComparePlayers(S, Sorted[Ix(J)], Sorted[Ix(J - 1)]) < 0; --J)
			{
				std::swap(Sorted[Ix(J)], Sorted[Ix(J - 1)]);
			}
		}
		if (!Ph.bPlayersMatter)
		{
			Players = std::min(Players, P->MinPlayers);
		}
		bool bInPlace = std::popcount(S.Present) == Players;
		for (int I = 0; I < Players; ++I)
		{
			bInPlace = bInPlace && Sorted[Ix(I)] == I;
		}
		if (!bInPlace)
		{
			Scratch = S.Private;
			for (int Slot = 0; Slot < MaxPlayers; ++Slot)
			{
				for (int F = 0; F < P->NumPrivate; ++F)
				{
					S.Private[Ix(Slot * P->NumPrivate + F)] = Slot < Players ?
						Scratch[Ix(Sorted[Ix(Slot)] * P->NumPrivate + F)] : Blank.Private[Ix(F)];
				}
			}
			for (std::vector<std::uint32_t>* Masks : {&S.Crowds, &S.Given})
			{
				for (std::uint32_t& Mask : *Masks)
				{
					std::uint32_t Moved = 0;
					for (int I = 0; Mask != 0 && I < Players; ++I)
					{
						Moved |= (Mask >> Sorted[Ix(I)] & 1) << I;
					}
					Mask = Moved;
				}
			}
			S.Present = (1u << Players) - 1;
		}
		if (Order)
		{
			*Order = Sorted;
		}
	}

	std::vector<std::uint64_t> Pack(const State& S) const
	{
		std::vector<std::uint64_t> Result(Words);
		PackTo(S, Result.data());
		return Result;
	}

	void PackTo(const State& S, std::uint64_t* To) const
	{
		std::size_t Bit = 0;
		const auto Put = [&](std::uint64_t Value, int Bits)
		{
			if (Bits > 0)
			{
				To[Bit / 64] |= Value << (Bit % 64);
				if (Bit % 64 + Ix(Bits) > 64)
				{
					To[Bit / 64 + 1] |= Value >> (64 - Bit % 64);
				}
				Bit += Ix(Bits);
			}
		};
		const auto PutFact = [&](std::int32_t Value, int F, int Bits)
		{
			Put(Value == Unknown ? 0 : std::uint64_t(Value - P->Facts[Ix(F)].Low + 1), Bits);
		};
		const int Players = std::popcount(S.Present);
		Put(std::uint64_t(Players), 5);
		for (std::size_t I = 0; I < SharedBits.size(); ++I)
		{
			PutFact(S.Shared[I], P->SharedFacts[I], SharedBits[I]);
		}
		for (std::size_t Q = 0; Q < S.Quests.size(); ++Q)
		{
			Put(std::uint64_t(S.Quests[Q]), bQuestMatters[Q] ? 2 : 0);
		}
		for (std::size_t I = 0; I < S.Steps.size(); ++I)
		{
			Put(std::uint64_t(S.Steps[I]), StepBits[I]);
			Put(std::uint64_t(S.Counts[I]), CountBits[I]);
		}
		for (int Slot = 0; Slot < Players; ++Slot)
		{
			for (std::size_t I = 0; I < PrivateBits.size(); ++I)
			{
				PutFact(S.Private[Ix(Slot * P->NumPrivate) + I], P->PrivateFacts[I], PrivateBits[I]);
			}
			for (std::size_t I = 0; I < S.Crowds.size(); ++I)
			{
				Put(S.Crowds[I] >> Slot & 1, StepBits[I] > 0 && P->Steps[I].Crowd > 0);
			}
			for (std::size_t R = 0; R < S.Given.size(); ++R)
			{
				Put(S.Given[R] >> Slot & 1, bRewardTracked[R]);
			}
		}
	}

	/** Timers that run are given the deadline 0, so that timers started later can be told from them. */
	void Unpack(std::uint32_t Id, State& S) const
	{
		const std::uint64_t* From = &Packed[Ix(Id) * (Words + 1)];
		std::size_t Bit = 0;
		const auto Take = [&](int Bits) -> std::uint64_t
		{
			if (Bits == 0)
			{
				return 0;
			}
			std::uint64_t Value = From[Bit / 64] >> (Bit % 64);
			if (Bit % 64 + Ix(Bits) > 64)
			{
				Value |= From[Bit / 64 + 1] << (64 - Bit % 64);
			}
			Bit += Ix(Bits);
			return Value & ((1ULL << Bits) - 1);
		};
		const auto TakeFact = [&](int F, int Bits)
		{
			const std::uint64_t Value = Take(Bits);
			return Bits == 0 ? P->Facts[Ix(F)].Default : Value == 0 ? Unknown : P->Facts[Ix(F)].Low + std::int32_t(Value) - 1;
		};
		S = Blank;
		const int Players = int(Take(5));
		S.Present = (1u << Players) - 1;
		for (std::size_t I = 0; I < SharedBits.size(); ++I)
		{
			S.Shared[I] = TakeFact(P->SharedFacts[I], SharedBits[I]);
		}
		for (std::size_t Q = 0; Q < S.Quests.size(); ++Q)
		{
			S.Quests[Q] = bQuestMatters[Q] ? QuestStatus(Take(2)) : QuestStatus::Failed;
		}
		for (std::size_t I = 0; I < S.Steps.size(); ++I)
		{
			S.Steps[I] = StepStatus(Take(StepBits[I]));
			S.Counts[I] = std::int32_t(Take(CountBits[I]));
		}
		for (int Slot = 0; Slot < Players; ++Slot)
		{
			for (std::size_t I = 0; I < PrivateBits.size(); ++I)
			{
				S.Private[Ix(Slot * P->NumPrivate) + I] = TakeFact(P->PrivateFacts[I], PrivateBits[I]);
			}
			for (std::size_t I = 0; I < S.Crowds.size(); ++I)
			{
				S.Crowds[I] |= std::uint32_t(Take(StepBits[I] > 0 && P->Steps[I].Crowd > 0)) << Slot;
			}
			for (std::size_t R = 0; R < S.Given.size(); ++R)
			{
				S.Given[R] |= std::uint32_t(Take(bRewardTracked[R])) << Slot;
			}
		}
		ForgetTimes(S);
	}

	/** Gives every running timer the deadline 0 and the state a clock at 1. */
	void ForgetTimes(State& S) const
	{
		S.NowMs = 1;
		for (std::size_t I = 0; I < P->Steps.size(); ++I)
		{
			const Step& T = P->Steps[I];
			S.Deadlines[I * 2] = S.Steps[I] == StepStatus::Running && (T.WaitMs > 0 || T.LimitMs > 0) ? 0 : TimerOff;
			S.Deadlines[I * 2 + 1] = S.Crowds[I] != 0 && T.WindowMs > 0 ? 0 : TimerOff;
		}
	}

	/** The running game as a first state: the clock at 0, and every timer with the time it has left. */
	State Beginning() const
	{
		State Raw = Live->Get();
		for (std::int64_t& Deadline : Raw.Deadlines)
		{
			Deadline = Deadline == TimerOff ? TimerOff : std::max<std::int64_t>(1, Deadline - Raw.NowMs);
		}
		for (std::size_t S = 0; S < P->Steps.size(); ++S)
		{
			Raw.Counts[S] = std::min(Raw.Counts[S], P->Steps[S].Times - 1); // folded counts start over
		}
		Raw.NowMs = 0;
		return Raw;
	}

	static std::vector<int> TimersOf(const State& S)
	{
		std::vector<int> Timers;
		for (std::size_t T = 0; T < S.Deadlines.size(); ++T)
		{
			if (S.Deadlines[T] != TimerOff)
			{
				Timers.push_back(int(T));
			}
		}
		return Timers;
	}

	// ------------------------------------------------------------------ time

	/** For each timer that runs: its whole time if it has just started, otherwise 0. The first entry is the timer that ran out. */
	static std::vector<std::int32_t> TurnOf(const State& Raw, const Action& How)
	{
		std::vector<std::int32_t> Turn{How.Kind == Act::Timer ? How.Index : None};
		for (const std::int64_t Deadline : Raw.Deadlines)
		{
			if (Deadline != TimerOff)
			{
				Turn.push_back(Deadline > 0 ? std::int32_t(Deadline - Raw.NowMs) : 0);
			}
		}
		return Turn;
	}

	/** Timers that ran before keep their relation, new ones start with their whole time, and then time passes. */
	static Zone Continue(const Zone& Before, const std::vector<int>& Timers, const std::vector<std::int32_t>& Turn)
	{
		Zone Z(Timers);
		const auto Whole = [&](std::size_t I) { return I == 0 ? 0 : Turn[I]; };
		const auto Place = [&](std::size_t I) { return I == 0 || Turn[I] > 0 ? 0 : Before.PlaceOf(Timers[I - 1]); };
		for (std::size_t I = 0; I < Z.Size; ++I)
		{
			for (std::size_t J = 0; J < Z.Size; ++J)
			{
				Z.Bound(I, J) = I == J ? 0 : Before.Bound(Place(I), Place(J)) + Whole(I) - Whole(J);
			}
		}
		Z.Pass();
		return Z;
	}

	/** The other way round: the part of Before from which an action can lead into After. False if there is none. */
	static bool Rewind(const Zone& Before, const std::vector<std::int32_t>& Turn, Zone After, Zone& Result)
	{
		for (std::size_t I = 1; I < After.Size; ++I)
		{
			if (Turn[I] > 0)
			{
				After.Cut(I, 0, Turn[I]);
				After.Cut(0, I, -Turn[I]);
			}
		}
		if (!After.Tighten())
		{
			return false;
		}
		Result = Zone(Before.Timers, NoBound);
		for (std::size_t I = 0; I < After.Size; ++I)
		{
			for (std::size_t J = 0; J < After.Size; ++J)
			{
				if (I != J && (I == 0 || Turn[I] == 0) && (J == 0 || Turn[J] == 0))
				{
					Result.Cut(I == 0 ? 0 : Before.PlaceOf(After.Timers[I - 1]), J == 0 ? 0 : Before.PlaceOf(After.Timers[J - 1]),
						After.Bound(I, J));
				}
			}
		}
		if (!Result.Narrow(Turn[0]))
		{
			return false;
		}
		for (std::size_t I = 1; I < Result.Size; ++I)
		{
			Result.Bound(I, 0) = NoBound; // any amount of time may have passed before
		}
		for (std::size_t I = 0; I < Result.Most.size(); ++I)
		{
			Result.Most[I] = std::min(Result.Most[I], Before.Most[I]);
		}
		return Result.Tighten();
	}

	/** A timer runs out right now, so nothing else can happen first. */
	bool IsForced(std::uint32_t ZoneId) const
	{
		const Zone& Z = Zones[ZoneId];
		for (std::size_t I = 1; I < Z.Size; ++I)
		{
			if (Z.Bound(I, 0) <= 0)
			{
				return true;
			}
		}
		return false;
	}

	/** Normalizes what an action left behind and returns its zone. */
	std::uint32_t Store(State& Raw, const Zone& Before, const Action& How, std::array<int, MaxPlayers>* Order = nullptr)
	{
		const bool bMayBeForced = std::any_of(Raw.Deadlines.begin(), Raw.Deadlines.end(), [](std::int64_t D) { return D != TimerOff; });
		Normalize(Raw, Order, bMayBeForced);
		const std::vector<int> Timers = TimersOf(Raw);
		const std::uint32_t ZoneId = Timers.empty() ? 0 : Zones.Add(Continue(Before, Timers, TurnOf(Raw, How)));
		if (bMayBeForced && !IsForced(ZoneId))
		{
			std::array<int, MaxPlayers> First = Order ? *Order : std::array<int, MaxPlayers>{};
			Normalize(Raw, Order);
			for (std::size_t I = 0; Order && I < MaxPlayers; ++I)
			{
				(*Order)[I] = First[Ix((*Order)[I])];
			}
		}
		return ZoneId;
	}

	/** An action of a trace, with people instead of slots, because players are sorted again after each action. */
	struct Walked
	{
		Action How;
		int Person = None;
		std::vector<FactValue> Reveals; // Slot is a person here
		std::vector<FactValue> Rolls;
		std::int64_t AtMs = 0;
	};

	/** One moment has to come at least so long after another; a negative time lets it come before. */
	struct TimeBound
	{
		std::size_t From, To;
		std::int64_t Least;
	};

	/** Moment 0 is the start, moment I + 1 the action I, and the last one the end of the trace. */
	std::vector<Walked> WalkAgain(const std::vector<Action>& Way, const Ending& After, std::array<int, MaxPlayers>& Who, std::int64_t& EndMs)
	{
		std::vector<Walked> Walk;
		std::vector<TimeBound> Bounds, Apart;
		std::map<int, std::pair<std::size_t, std::int64_t>> Running; // timer: the moment it started, and its length
		std::array<int, MaxPlayers> Order{};
		std::set<int> Here; // people in the game, also those who make no difference any more
		Script Answers(AllClasses);
		State Now = Blank;
		Zone Z;
		bool bForced = false;
		int People = 0;
		if (Live)
		{
			Now = Beginning();
			for (const int T : TimersOf(Now))
			{
				Running[T] = {0, Now.Deadlines[Ix(T)]};
			}
			const std::uint32_t ZoneId = Store(Now, Zone(), {}, &Who);
			Z = Zones[ZoneId];
			bForced = IsForced(ZoneId);
			ForgetTimes(Now);
			for (; People < MaxPlayers; ++People)
			{
				if (Live->IsPresent(People))
				{
					Here.insert(People);
				}
			}
		}
		for (std::size_t I = 0; I < Way.size(); ++I)
		{
			Walked Mine;
			Mine.How = Way[I];
			const bool bTimer = Mine.How.Kind == Act::Timer;
			if (Mine.How.Kind == Act::Begin)
			{
				Bounds.push_back({1, 0, 0});
				Answers.Restart(Scripts[Mine.How.ScriptId]);
				std::vector<int> Held;
				RunBegin(Mine.How.Value, Answers, Held);
				for (; People < Mine.How.Value; ++People)
				{
					Who[Ix(People)] = People;
					Here.insert(People);
				}
			}
			else
			{
				if (Mine.How.Kind == Act::Join)
				{
					Who[Ix(std::popcount(Now.Present))] = People;
					Here.insert(People);
					Mine.Person = People++;
				}
				else if (Mine.How.Player != None)
				{
					Mine.Person = Who[Ix(Mine.How.Player)];
				}
				if (Mine.How.Kind == Act::Leave)
				{
					Here.erase(Mine.Person);
				}
				Answers.Restart(Scripts[Mine.How.ScriptId]);
				RunAction(Now, Mine.How, Answers);
				Z.Narrow(bTimer ? Mine.How.Index : None);
			}
			Mine.Reveals = Answers.Reveals;
			Mine.Rolls = Answers.Rolls;
			for (std::vector<FactValue>* Values : {&Mine.Reveals, &Mine.Rolls})
			{
				for (FactValue& R : *Values)
				{
					R.Player = R.Player == None ? None : Who[Ix(R.Player)];
				}
			}
			const std::size_t Moment = I + 1;
			for (const auto& [T, Since] : Running)
			{
				const bool bExpires = bTimer && Mine.How.Index == T, bMayTie = bTimer && T > Mine.How.Index;
				Bounds.push_back({Moment, Since.first, (bExpires || bMayTie ? 0 : 1) - Since.second});
				if (bExpires)
				{
					Bounds.push_back({Since.first, Moment, Since.second});
				}
			}
			Bounds.push_back({I, Moment, 0});
			if (bTimer && I > 0 && Way[I - 1].Kind == Act::Timer && !bForced)
			{
				Apart.push_back({I, Moment, 1});
			}

			State Raw = M.Get();
			std::map<int, std::pair<std::size_t, std::int64_t>> Next;
			const State Before = Raw;
			const std::uint32_t ZoneId = Store(Raw, Z, Mine.How, &Order);
			for (const int T : TimersOf(Raw))
			{
				const std::int64_t Deadline = Before.Deadlines[Ix(T)];
				Next[T] = Deadline > 0 ? std::pair(Moment, Deadline - Before.NowMs) : Running[T];
			}
			Running = std::move(Next);
			std::array<int, MaxPlayers> Sorted{};
			for (std::size_t Slot = 0; Slot < MaxPlayers; ++Slot)
			{
				Sorted[Slot] = Who[Ix(Order[Slot])];
			}
			Who = Sorted;
			Z = Zones[ZoneId];
			bForced = IsForced(ZoneId);
			Now = std::move(Raw);
			ForgetTimes(Now);
			Walk.push_back(std::move(Mine));
		}
		// Where players make no difference only the fewest are kept, but a race needs two.
		for (int Slot = std::popcount(Now.Present); After.Both && Slot < 2; ++Slot)
		{
			const auto Idle = std::find_if(Here.begin(), Here.end(), [&](int Person) { return Slot == 0 || Person != Who[0]; });
			Who[Ix(Slot)] = Idle == Here.end() ? People++ : *Idle;
		}
		const std::size_t Last = Way.size() + 1;
		Bounds.push_back({Last - 1, Last, 0});
		const Zone* Final = After.Timers;
		for (std::size_t I = 0; Final && I < Final->Size; ++I)
		{
			for (std::size_t J = 0; J < Final->Size; ++J)
			{
				const auto A = I == 0 ? std::pair(Last, std::int64_t(0)) : Running[Final->Timers[I - 1]];
				const auto B = J == 0 ? std::pair(Last, std::int64_t(0)) : Running[Final->Timers[J - 1]];
				Bounds.push_back({A.first, B.first, A.second - B.second - Final->Bound(I, J)});
			}
		}
		// Timers run out one after the other in a trace, unless they have to do so at the same moment.
		std::vector<TimeBound> Strict = Bounds;
		Strict.insert(Strict.end(), Apart.begin(), Apart.end());
		std::vector<std::int64_t> Times(Last + 1);
		if (!FindTimes(Strict, Times))
		{
			FindTimes(Bounds, Times);
		}
		for (std::size_t I = 0; I < Walk.size(); ++I)
		{
			Walk[I].AtMs = Times[I + 1] - Times[0];
		}
		EndMs = Times[Last] - Times[0];
		return Walk;
	}

	/** The earliest times that keep all bounds. False if there are none. */
	static bool FindTimes(const std::vector<TimeBound>& Bounds, std::vector<std::int64_t>& Times)
	{
		std::fill(Times.begin(), Times.end(), 0);
		bool bMore = true;
		for (std::size_t Round = 0; bMore && Round <= Times.size(); ++Round)
		{
			bMore = false;
			for (const TimeBound& B : Bounds)
			{
				if (Times[B.To] < Times[B.From] + B.Least)
				{
					Times[B.To] = Times[B.From] + B.Least;
					bMore = true;
				}
			}
		}
		return !bMore;
	}

	// ------------------------------------------------------------------ acting

	/** Lets the model start with this many players. False if it never comes to rest. Held is given the rewards held back. */
	bool RunBegin(int Players, Script& Answers, std::vector<int>& Held)
	{
		M.SetChooser(&Answers);
		M.SetState(Blank);
		M.Restart();
		bool bRests = !M.WasEndless();
		for (int I = 0; I < Players; ++I)
		{
			M.AddPlayer("");
			bRests = bRests && !M.WasEndless();
			Held.insert(Held.end(), M.HeldBack().begin(), M.HeldBack().end());
		}
		return bRests;
	}

	/** Leaves the outcome in M. False if nothing happened. */
	bool RunAction(const State& From, const Action& How, Script& Answers)
	{
		M.SetState(From);
		M.SetChooser(&Answers);
		switch (How.Kind)
		{
		case Act::Event: M.Raise(How.Index, How.Player); break;
		case Act::SetFact: M.SetFact(How.Index, How.Player, How.Value); break;
		case Act::Timer: M.Expire(How.Index); break;
		case Act::Join: M.AddPlayer(""); break;
		case Act::Leave: M.RemovePlayer(How.Player); break;
		default: return false;
		}
		return M.Changed();
	}

	/** Folded counts are never seen half full. A race needs to see that one is started anew. */
	void MarkCounts(State& S) const
	{
		for (std::size_t I = 0; I < P->Steps.size(); ++I)
		{
			S.Counts[I] = Weights[I] > 1 ? S.Steps[I] == StepStatus::Running : S.Counts[I];
		}
	}

	/**
	 * Both events one after the other, with the outcomes of chance they had alone. False if that cannot be. Asked is a
	 * fact that has to be decided first, if there is one. bDoneByFirst: the first event has finished the quest, so
	 * whatever happens to it when it starts again has nothing to do with the order.
	 */
	bool RunPair(const State& From, const Move& First, const Move& Second, State& End, bool& bSecondLost, bool& bDoneByFirst,
		std::optional<FactValue>& Asked)
	{
		ReplayChooser Chance(P->Facts);
		std::vector<FactValue> Rolls = First.Rolls;
		Rolls.insert(Rolls.end(), Second.Rolls.begin(), Second.Rolls.end());
		Chance.Set(Rolls);
		M.SetState(From);
		M.SetChooser(&Chance);
		M.Raise(First.Event, First.Player);
		if (M.WasEndless())
		{
			return false;
		}
		bDoneByFirst = From.Quests[Ix(Root)] != QuestStatus::Completed && M.Get().Quests[Ix(Root)] == QuestStatus::Completed;
		// A count that the first event has started anew only gets to 1 by the second.
		const std::vector<Listener>& Listeners = P->Events[Ix(Second.Event)].Listeners;
		bSecondLost = std::any_of(Listeners.begin(), Listeners.end(), [&](const Listener& L)
		{
			return L.Kind == Reacts::StepDone && Weights[Ix(L.Index)] > 1 && M.Get().Steps[Ix(L.Index)] == StepStatus::Running &&
				M.Get().Counts[Ix(L.Index)] == 0;
		});
		if (!bSecondLost)
		{
			M.Raise(Second.Event, Second.Player);
			bSecondLost = !M.Changed();
		}
		End = M.Get();
		for (std::size_t I = 0; I < P->Steps.size(); ++I)
		{
			End.Counts[I] = Weights[I] > 1 ? 0 : End.Counts[I];
		}
		Asked = Asked ? Asked : Chance.Asked;
		return !M.WasEndless();
	}

	/**
	 * The first of the explored states that are like this one but for the time. A fact that was unknown in Base may
	 * still be unknown there, if nothing had to look at it on the way.
	 */
	std::uint32_t Find(State Base, State S)
	{
		std::vector<std::pair<int, int>> Looked;
		for (std::size_t F = 0; F < P->Facts.size(); ++F)
		{
			for (int Slot = 0; Slot < (P->Facts[F].bPlayer ? MaxPlayers : 1); ++Slot)
			{
				if (Cell(Base, int(F), Slot) == Unknown && Cell(S, int(F), Slot) != Unknown && Looked.size() < 10)
				{
					Looked.push_back({int(F), Slot});
				}
			}
		}
		for (std::uint32_t Mask = 0; Mask < 1u << Looked.size(); ++Mask)
		{
			State Try = S;
			for (std::size_t I = 0; I < Looked.size(); ++I)
			{
				std::int32_t& Mine = Cell(Try, Looked[I].first, Looked[I].second);
				Mine = Mask >> I & 1 ? Unknown : Mine;
			}
			Normalize(Try);
			if (const auto It = ByState.find(Pack(Try)); It != ByState.end())
			{
				return It->second;
			}
		}
		return NoNode;
	}

	/** Whether the quest has failed or can no longer be finished, whatever the timers say. */
	bool IsRuined(std::uint32_t Id) const
	{
		if (Nodes[Id].Status == QuestStatus::Failed)
		{
			return !P->Quests[Ix(Root)].bRepeatable;
		}
		while (Id != NoNode && IsDead(Id))
		{
			Id = SameState[Id];
		}
		return Id == NoNode;
	}

	/** Whether one state can still turn into another, whatever the timers say. Means nothing once RaceBudget is used up. */
	bool CanBecome(std::uint32_t From, std::uint32_t To)
	{
		const std::uint64_t* const Goal = &Packed[Ix(To) * (Words + 1)];
		++Round;
		std::vector<std::uint32_t> Open;
		for (std::uint32_t Id = From; Id != NoNode; Id = SameState[Id])
		{
			Open.push_back(Id);
		}
		for (std::size_t I = 0; I < Open.size(); ++I)
		{
			for (std::uint32_t E = Nodes[Open[I]].FirstEdge; E < Nodes[Open[I]].FirstEdge + Nodes[Open[I]].NumEdges; ++E)
			{
				if (E % EdgesPerAction == 0 && !SpendOnRaces())
				{
					return false;
				}
				const std::uint32_t Next = Edges[E] >> 1;
				if (Visited[Next] != Round)
				{
					Visited[Next] = Round;
					Open.push_back(Next);
					if (std::equal(Goal, Goal + Words, &Packed[Ix(Next) * (Words + 1)]))
					{
						return true;
					}
				}
			}
		}
		return false;
	}

public:
	/** Groups states that differ only in time. Call before FindRaces. */
	void IndexStates()
	{
		Visited.assign(Nodes.size(), 0);
		SameState.assign(Nodes.size(), NoNode);
		for (std::uint32_t Id = 0; Id < Nodes.size(); ++Id)
		{
			const std::uint64_t* From = &Packed[Ix(Id) * (Words + 1)];
			const auto [It, bNew] = ByState.try_emplace(std::vector<std::uint64_t>(From, From + Words), Id);
			SameState[Id] = bNew ? NoNode : std::exchange(It->second, Id);
		}
	}

private:
	void TryAll(std::uint32_t From, Action How, const State* Base = nullptr)
	{
		Zone Z = From == NoNode ? Zone() : Zones[Nodes[From].Zone];
		if (!Z.Narrow(How.Kind == Act::Timer ? How.Index : None))
		{
			return; // a timer comes first
		}
		Script Answers(AllClasses);
		int Outcomes = 0;
		do
		{
			if (NumActions >= MaxActions)
			{
				Limits.insert("more than " + std::to_string(MaxActions) + " actions");
				bCutShort = true;
				return;
			}
			++NumActions;
			std::vector<int> Held;
			bool bRests = From != NoNode || RunBegin(How.Value, Answers, Held);
			if (From != NoNode && !RunAction(*Base, How, Answers))
			{
				continue;
			}
			bRests = bRests && !M.WasEndless();
			How.ScriptId = Scripts.Add(Answers.Answers());
			const int Cost = (From == NoNode ? 0 : Nodes[From].Cost) + CostOf(How, Base);
			if (!bRests)
			{
				Endless = Cost < Endless.Cost ? Incident{Cost, From, How} : Endless;
				continue;
			}
			for (const int Reward : From == NoNode ? Held : M.HeldBack())
			{
				if (P->Rewards[Ix(Reward)].Quest == Root)
				{
					Incident& Known = HeldBack[Reward];
					Known = Cost < Known.Cost ? Incident{Cost, From, How} : Known;
				}
			}
			Arrive(From, How, M.Get(), Z, Base);
		} while (++Outcomes < MaxOutcomes && Answers.Next());
		if (Outcomes >= MaxOutcomes)
		{
			Limits.insert("one action has more than " + std::to_string(MaxOutcomes) + " outcomes");
			bCutShort = true;
		}
	}

	/** An event that a folded count waits for costs as much as the count. */
	int CostOf(const Action& How, const State* Before) const
	{
		int Cost = How.Cost;
		for (std::size_t L = 0; How.Kind == Act::Event && L < P->Events[Ix(How.Index)].Listeners.size(); ++L)
		{
			const Listener& Mine = P->Events[Ix(How.Index)].Listeners[L];
			if (Mine.Kind == Reacts::StepDone && Before->Steps[Ix(Mine.Index)] == StepStatus::Running)
			{
				Cost = std::max(Cost, Weights[Ix(Mine.Index)]);
			}
		}
		return Cost;
	}

	void Arrive(std::uint32_t From, const Action& How, State Raw, const Zone& Before, const State* Base = nullptr)
	{
		const std::uint32_t ZoneId = Store(Raw, Before, How);
		const std::size_t Offset = Packed.size();
		Packed.resize(Offset + Words + 1);
		PackTo(Raw, &Packed[Offset]);
		Packed[Offset + Words] = ZoneId;

		std::uint64_t Hash = 0x9E3779B97F4A7C15ULL;
		for (std::size_t I = 0; I <= Words; ++I)
		{
			Hash = (Hash ^ Packed[Offset + I]) * 0xFF51AFD7ED558CCDULL;
			Hash ^= Hash >> 32;
		}
		std::uint32_t Id = NoNode;
		std::size_t Place = Hash & (Table.size() - 1);
		for (; Table[Place] != NoNode; Place = (Place + 1) & (Table.size() - 1))
		{
			if (std::equal(&Packed[Offset], &Packed[Offset] + Words + 1, &Packed[Ix(Table[Place]) * (Words + 1)]))
			{
				Id = Table[Place];
				break;
			}
		}
		const int Cost = From == NoNode ? 0 : Nodes[From].Cost + CostOf(How, Base);
		if (Id == NoNode)
		{
			Id = std::uint32_t(Nodes.size());
			Table[Place] = Id;
			Hashes.push_back(Hash);
			Info New;
			New.Zone = ZoneId;
			New.Status = Raw.Quests[Ix(Root)];
			Nodes.push_back(New);
			GrowTable();
		}
		else
		{
			Packed.resize(Offset);
		}
		if (Id == From && ZoneId == 0)
		{
			return;
		}
		if (From != NoNode)
		{
			Edges.push_back(Id << 1 | std::uint32_t(How.bReliable));
			EdgeTurns.push_back(ZoneId == 0 && Nodes[From].Zone == 0 ? 0 : Turns.Add(TurnOf(Raw, How)));
			++Nodes[From].NumEdges;
		}
		if (Cost < Nodes[Id].Cost)
		{
			Nodes[Id].Cost = Cost;
			Nodes[Id].Parent = From;
			Nodes[Id].How = How;
			if (Ix(Cost) >= Buckets.size())
			{
				Buckets.resize(Ix(Cost) + 1);
			}
			Buckets[Ix(Cost)].push_back(Id);
		}
	}

	void GrowTable()
	{
		if (Nodes.size() * 2 < Table.size())
		{
			return;
		}
		Table.assign(Table.size() * 2, NoNode);
		for (std::uint32_t Id = 0; Id < Nodes.size(); ++Id)
		{
			std::size_t Place = Hashes[Id] & (Table.size() - 1);
			while (Table[Place] != NoNode)
			{
				Place = (Place + 1) & (Table.size() - 1);
			}
			Table[Place] = Id;
		}
	}

	/** Tries everything that can happen in a state. If that is cut short, the state does not count as explored. */
	void Expand(std::uint32_t Id)
	{
		bCutShort = false;
		TryEverything(Id);
		Nodes[Id].bExpanded = !bCutShort;
	}

	void TryEverything(std::uint32_t Id)
	{
		Nodes[Id].FirstEdge = std::uint32_t(Edges.size());
		if (IsFinished(Nodes[Id].Status) && (!P->Quests[Ix(Root)].bRepeatable || Live))
		{
			return;
		}
		State Base = Blank;
		Unpack(Id, Base);
		const Phase& Ph = PhaseOf(Base); // stays where it is when more phases are added
		const int Players = std::popcount(Base.Present);
		const auto IsRepeat = [&](int Player) { return Player > 0 && SamePlayer(Base, Player, Player - 1); };

		for (const int T : TimersOf(Base))
		{
			TryAll(Id, {Act::Timer, T}, &Base);
		}
		for (const int E : Ph.Events)
		{
			const Event& Mine = P->Events[Ix(E)];
			for (int Player = 0; Player < (Mine.bWorld ? 1 : Players); ++Player)
			{
				if (!(Mine.bChance && bOnlyReliable) && (Mine.bWorld || !IsRepeat(Player)))
				{
					TryAll(Id, {Act::Event, E, Mine.bWorld ? None : Player, 0, !Mine.bChance}, &Base);
				}
			}
		}
		for (const int F : Ph.WorldFacts)
		{
			const Fact& Mine = P->Facts[Ix(F)];
			const Classes& C = AllClasses[Ix(F)];
			for (int Player = 0; Player < (Mine.bPlayer ? Players : 1); ++Player)
			{
				const std::int32_t Now = Cell(Base, F, Player);
				if (Now == Unknown || (Mine.bPlayer && IsRepeat(Player)) || (Mine.bChance && bOnlyReliable))
				{
					continue;
				}
				const bool bFree = Mine.Direction == 0 && !Mine.bChance;
				const int Class = C.Of(Now);
				for (int Other = 0; Other < int(C.Lows.size()); ++Other)
				{
					if (Other != Class && (Mine.Direction == 0 || (Other > Class) == (Mine.Direction > 0)))
					{
						const std::int32_t Value = Mine.Direction < 0 ? C.Highest(Other, Mine) : C.Lows[Ix(Other)];
						TryAll(Id, {Act::SetFact, F, Mine.bPlayer ? Player : None, Value, !Mine.bChance, bFree ? 0 : 1}, &Base);
					}
				}
			}
		}
		if (Ph.bPlayersMatter && !bOnlyReliable)
		{
			if (Players < P->MaxParty)
			{
				TryAll(Id, {Act::Join, None, None, 0, false}, &Base);
			}
			for (int Player = 0; Player < Players && Players > P->MinPlayers; ++Player)
			{
				if (!IsRepeat(Player))
				{
					TryAll(Id, {Act::Leave, None, Player, 0, false}, &Base);
				}
			}
		}
	}

	// ------------------------------------------------------------------ words

	static std::string Duration(std::int64_t Ms)
	{
		if (Ms < 1000)
		{
			return std::to_string(Ms) + " ms";
		}
		const std::int64_t S = Ms / 1000;
		return S < 60 ? std::to_string(S) + " s" : std::to_string(S / 60) + " min" + (S % 60 ? " " + std::to_string(S % 60) + " s" : "");
	}

	std::string StepText(const TraceStep& Step) const
	{
		const std::string Player = "player " + std::to_string(Step.Player + 1);
		std::string Text;
		switch (Step.Kind)
		{
		case Act::Event:
			Text = (P->Events[Ix(Step.Index)].bWorld ? "the game: " : Player + ": ") + P->Events[Ix(Step.Index)].Name +
				(Step.Times > 1 ? ", " + std::to_string(Step.Times) + " times" : "");
			break;
		case Act::Begin: Text = std::to_string(Step.Value) + (Step.Value == 1 ? " player starts" : " players start"); break;
		case Act::SetFact:
			Text = "the game sets " + (Step.Player == None ? "" : Player + "'s ") + P->Facts[Ix(Step.Index)].Name + " to " +
				P->ValueText(Step.Index, Step.Value);
			break;
		case Act::Join: Text = Player + " joins"; break;
		case Act::Leave: Text = Player + " leaves"; break;
		case Act::Wait: Text = "nothing happens for " + Duration(Step.Value); break;
		default:
		{
			const questgraph::Step& T = P->Steps[Ix(Step.Index / 2)];
			Text = Step.Index % 2 == 1 ? "not enough players joined in on " + T.Name + " in time" :
				T.Done == Trigger::Wait ? "the wait of " + T.Name + " is over" : "the limit of " + T.Name + " runs out";
		}
		}
		const std::size_t Shown = std::min<std::size_t>(Step.Rolls.size(), 8);
		for (std::size_t I = 0; I < Shown; ++I)
		{
			const FactValue& R = Step.Rolls[I];
			Text += (I == 0 ? " (" : ", ") + (R.Player == None ? "" : "player " + std::to_string(R.Player + 1) + "'s ") +
				P->Facts[Ix(R.Fact)].Name + " becomes " + P->ValueText(R.Fact, R.Value);
		}
		return Text + (Shown < Step.Rolls.size() ? " and so on)" : Shown > 0 ? ")" : "");
	}

	/** How often a step that is being worked on still needs this event, if that was counted as one action. Otherwise 1. */
	int TimesLeft(const Machine& Game, int Event) const
	{
		for (const Listener& L : P->Events[Ix(Event)].Listeners)
		{
			if (L.Kind == Reacts::StepDone && Weights[Ix(L.Index)] > 1 && Game.Get().Steps[Ix(L.Index)] == StepStatus::Running)
			{
				return Weights[Ix(L.Index)] - Game.Get().Counts[Ix(L.Index)];
			}
		}
		return 1;
	}

	/** Does one step of a trace in a real game, and notes who joined. An event with 0 times happens as often as needed. */
	void PlayStep(Machine& Game, TraceStep& Step) const
	{
		switch (Step.Kind)
		{
		case Act::Event:
		{
			Step.Times = Step.Times == 0 ? std::max(1, TimesLeft(Game, Step.Index)) : Step.Times;
			for (int I = 0; I < Step.Times; ++I)
			{
				Game.Raise(Step.Index, Step.Player);
			}
			break;
		}
		case Act::SetFact: Game.SetFact(Step.Index, Step.Player, Step.Value); break;
		case Act::Timer:
		case Act::Wait: Game.Advance(Step.AtMs); break;
		case Act::Join: Step.Player = Game.AddPlayer(""); break;
		case Act::Leave: Game.RemovePlayer(Step.Player); break;
		case Act::Begin:
			for (int I = 0; I < Step.Value; ++I)
			{
				Game.AddPlayer("");
			}
		}
	}

	std::shared_ptr<const Program> Original, Model;
	const Program* P = nullptr;
	int Root;
	int MaxStates;
	std::int64_t MaxActions, RaceBudget;
	int MaxMegabytes;
	std::size_t PhaseBytes = 0;
	bool bCutShort = false;
	const Machine* Live = nullptr;
	bool bOnlyReliable = false;
	Machine M;
	State Blank; // the values every state starts from when it is unpacked
	std::vector<int> Weights;
	std::vector<Classes> AllClasses;
	std::vector<std::vector<int>> SameReward; // lines of the quest that give the same thing

	std::vector<bool> bQuestMatters, bRewardTracked;
	std::vector<int> SharedBits, PrivateBits, StepBits, CountBits;
	std::size_t Words = 0;
	std::vector<std::uint64_t> Packed; // Words for each state, then its zone
	std::vector<std::uint64_t> Hashes;
	std::vector<std::uint32_t> Table;
	std::vector<std::uint32_t> Edges;     // target * 2, plus 1 if the players can count on it
	std::vector<std::uint32_t> EdgeTurns; // what each of them does to the timers
	std::vector<std::vector<std::uint32_t>> Buckets;

	std::unordered_map<std::string, Phase> Phases;
	std::string PhaseKey;
	std::vector<std::int32_t> Scratch;
	Collection<std::vector<std::int32_t>> Scripts, Turns;
	Collection<Zone> Zones;
	std::map<std::pair<std::uint32_t, std::uint32_t>, bool> Dooms;
	std::map<std::vector<std::uint64_t>, std::uint32_t> ByState;
	std::vector<std::uint32_t> SameState, Visited;
	std::uint32_t Round = 0;
};
}
