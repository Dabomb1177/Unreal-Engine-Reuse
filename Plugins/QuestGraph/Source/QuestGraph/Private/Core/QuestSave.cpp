#include "Core/QuestMachine.h"

#include <algorithm>
#include <bit>
#include <charconv>
#include <set>

/** Saves as text with names, so that a save still loads after the quest file has been edited. */
namespace reuse::questgraph
{
namespace
{
constexpr std::string_view SaveHeader = "questgraph-save 1";
constexpr std::string_view StepWords[] = {"open", "running", "done", "skipped", "closed"};
constexpr std::string_view QuestWords[] = {"waiting", "active", "completed", "failed"};

std::size_t Idx(int Index) { return std::size_t(Index); }

/** Words separated by spaces. A word in quotes can contain spaces. */
std::vector<std::string_view> SplitWords(std::string_view Text)
{
	std::vector<std::string_view> Words;
	while (!Text.empty())
	{
		const bool bQuoted = Text.front() == '"';
		const std::size_t From = bQuoted ? 1 : 0;
		const std::size_t End = std::min(Text.find(bQuoted ? '"' : ' ', From), Text.size());
		if (End > From || bQuoted)
		{
			Words.push_back(Text.substr(From, End - From));
		}
		Text.remove_prefix(std::min(End + 1, Text.size()));
	}
	return Words;
}

template <class T> bool ReadWhole(std::string_view Text, T& Number)
{
	const auto [End, Error] = std::from_chars(Text.data(), Text.data() + Text.size(), Number);
	return Error == std::errc() && End == Text.data() + Text.size();
}

template <std::size_t N> int WordIndex(const std::string_view (&Words)[N], std::string_view Word)
{
	const auto It = std::find(std::begin(Words), std::end(Words), Word);
	return It == std::end(Words) ? None : int(It - std::begin(Words));
}

/** By its present name, or else by the name it says it had. */
template <class T, class F> int FindRenamed(const std::vector<T>& Items, std::string_view Name, F&& Fits)
{
	int Former = None;
	for (std::size_t I = 0; I < Items.size(); ++I)
	{
		if (Fits(Items[I]) && Items[I].Name == Name)
		{
			return int(I);
		}
		Former = Fits(Items[I]) && !Items[I].Was.empty() && Items[I].Was == Name ? int(I) : Former;
	}
	return Former;
}

/** Quest, step and name. The second line with the same name in a step is name#2, and so on. */
std::string RewardText(const Program& P, int Index)
{
	const Reward& R = P.Rewards[Idx(Index)];
	const auto Before = std::count_if(P.Rewards.begin(), P.Rewards.begin() + Index, [&](const Reward& Other)
		{ return Other.Quest == R.Quest && Other.Step == R.Step && Other.Name == R.Name; });
	return P.Quests[Idx(R.Quest)].Name + " " + (R.Step == None ? "-" : P.Steps[Idx(R.Step)].Name) + " " + R.Name +
		(Before > 0 ? "#" + std::to_string(Before + 1) : "");
}

/** The line that gives this reward now. The same thing in another step of the quest counts, an amount does not. */
int FindReward(const Program& P, int Quest, std::string_view StepName, std::string_view Name)
{
	const int Step = StepName == "-" ? None : FindRenamed(P.Steps, StepName, [&](const questgraph::Step& S) { return S.Quest == Quest; });
	int Elsewhere = None, Before = 0;
	if (const std::size_t Mark = Name.find('#'); Mark != Name.npos)
	{
		if (!ReadWhole(Name.substr(Mark + 1), Before) || --Before < 0)
		{
			return None;
		}
		Name = Name.substr(0, Mark);
	}
	for (std::size_t R = 0; R < P.Rewards.size(); ++R)
	{
		const Reward& Mine = P.Rewards[R];
		if (Mine.Quest == Quest && Mine.Name == Name)
		{
			if (Mine.Step == Step && (Step != None || StepName == "-") && Before-- == 0)
			{
				return int(R);
			}
			Elsewhere = Mine.Amount == 0 ? int(R) : Elsewhere;
		}
	}
	return Elsewhere;
}
}

std::string Machine::Save() const
{
	if (!P)
	{
		return "";
	}
	std::string Text(SaveHeader);
	const auto Add = [&Text](auto&&... Parts) { Text += '\n'; ((Text += Parts), ...); };
	const auto LeftMs = [this](int Timer)
	{
		return std::to_string(S.Deadlines[Idx(Timer)] == TimerOff ? 0 : std::max<std::int64_t>(1, S.Deadlines[Idx(Timer)] - S.NowMs));
	};
	Add("now ", std::to_string(S.NowMs));
	Add("random ", std::to_string(S.Random));
	for (const int F : P->SharedFacts)
	{
		Add("fact ", P->Facts[Idx(F)].Name, " ", P->ValueText(F, Value(F, None)));
	}
	for (int Slot = 0; Slot < MaxPlayers; ++Slot)
	{
		if (IsPresent(Slot))
		{
			Add("player ", std::to_string(Slot), " \"", Keys[Idx(Slot)], "\"");
			for (const int F : P->PrivateFacts)
			{
				Add("own ", std::to_string(Slot), " ", P->Facts[Idx(F)].Name, " ", P->ValueText(F, Value(F, Slot)));
			}
		}
	}
	for (std::size_t Q = 0; Q < P->Quests.size(); ++Q)
	{
		Add("quest ", P->Quests[Q].Name, " ", std::string(QuestWords[std::size_t(S.Quests[Q])]), " ", std::to_string(S.Runs[Q]));
	}
	for (std::size_t I = 0; I < P->Steps.size(); ++I)
	{
		Add("step ", P->Quests[Idx(P->Steps[I].Quest)].Name, " ", P->Steps[I].Name, " ",
			std::string(StepWords[std::size_t(S.Steps[I])]), " ", std::to_string(S.Counts[I]), " ",
			std::to_string(S.Crowds[I]), " ", LeftMs(int(I) * 2), " ", LeftMs(int(I) * 2 + 1));
	}
	for (std::size_t R = 0; R < P->Rewards.size(); ++R)
	{
		if (S.Given[R] != 0)
		{
			Add("given ", RewardText(*P, int(R)), " ", std::to_string(S.Given[R]));
		}
	}
	for (const Absent& Memory : Left)
	{
		for (const int R : Memory.Given)
		{
			Add("left \"", Memory.Key, "\" ", RewardText(*P, R));
		}
	}
	for (const Kept& Mine : KeptRewards)
	{
		Add("owed \"", Mine.Key, "\" ", RewardText(*P, Mine.Reward));
	}
	Text += '\n';
	return Text;
}

bool Machine::Load(std::string_view Text, std::vector<std::string>& Notes)
{
	if (!P || !Text.starts_with(SaveHeader))
	{
		return false;
	}
	Machine New;
	New.P = P;
	New.S = Fresh(*P);
	New.Marked.assign(Marked.size(), 0);
	State& N = New.S;
	std::vector<bool> bStepKnown(P->Steps.size());
	std::vector<std::array<std::int64_t, 2>> LeftMs(P->Steps.size(), {0, 0});
	const auto FindQuest = [&](std::string_view Name) { return FindRenamed(P->Quests, Name, [](const Quest&) { return true; }); };

	const auto ReadLine = [&](const std::vector<std::string_view>& W) -> bool
	{
		const auto Is = [&W](std::string_view Word, std::size_t Count) { return W[0] == Word && W.size() == Count; };
		if (Is("now", 2))
		{
			return ReadWhole(W[1], N.NowMs) && N.NowMs >= 0 && N.NowMs < (1LL << 60);
		}
		if (Is("random", 2))
		{
			return ReadWhole(W[1], N.Random);
		}
		if (Is("player", 3))
		{
			int Slot = None;
			if (!ReadWhole(W[1], Slot) || Slot < 0 || Slot >= MaxPlayers)
			{
				return false;
			}
			N.Present |= 1u << Slot;
			New.Keys[Idx(Slot)] = CleanKey(W[2]);
			return true;
		}
		if (Is("fact", 3) || Is("own", 4))
		{
			const bool bOwn = W[0] == "own";
			int Slot = 0;
			if (bOwn && (!ReadWhole(W[1], Slot) || Slot < 0 || Slot >= MaxPlayers))
			{
				return false;
			}
			const std::string Name(W[bOwn ? 2 : 1]);
			const std::string_view Word = W.back();
			const int F = FindRenamed(P->Facts, Name, [&](const Fact& Other) { return Other.bPlayer == bOwn; });
			std::int32_t Number = 0;
			if (F == None)
			{
				Notes.push_back("fact " + Name + " no longer exists; its value is dropped");
			}
			else if (!P->ParseValue(F, Word, Number))
			{
				Notes.push_back("fact " + Name + " cannot be " + std::string(Word) + " any more; it is " +
					P->ValueText(F, P->Facts[Idx(F)].Default) + " again");
			}
			else
			{
				const int Index = P->Facts[Idx(F)].Index;
				(bOwn ? N.Private[Idx(Slot * P->NumPrivate + Index)] : N.Shared[Idx(Index)]) = Number;
				if (P->Facts[Idx(F)].Type == FactType::Int && P->ValueText(F, Number) != Word)
				{
					Notes.push_back("fact " + Name + " cannot be " + std::string(Word) + " any more; it is " + P->ValueText(F, Number) + " now");
				}
			}
			return true;
		}
		if (Is("quest", 4))
		{
			const int Status = WordIndex(QuestWords, W[2]);
			std::int32_t Runs = 0;
			if (Status == None || !ReadWhole(W[3], Runs) || Runs < 0)
			{
				return false;
			}
			const int Q = FindQuest(W[1]);
			if (Q == None)
			{
				Notes.push_back("quest " + std::string(W[1]) + " no longer exists");
				return true;
			}
			N.Quests[Idx(Q)] = QuestStatus(Status);
			N.Runs[Idx(Q)] = std::max(Runs, QuestStatus(Status) == QuestStatus::Active ? 1 : 0);
			return true;
		}
		if (Is("step", 8))
		{
			const int Status = WordIndex(StepWords, W[3]);
			std::int32_t Count = 0;
			std::uint32_t Crowd = 0;
			std::int64_t Main = 0, Window = 0;
			if (Status == None || !ReadWhole(W[4], Count) || !ReadWhole(W[5], Crowd) || !ReadWhole(W[6], Main) ||
				!ReadWhole(W[7], Window) || Count < 0 || Main < 0 || Window < 0)
			{
				return false;
			}
			const int Q = FindQuest(W[1]);
			const int I = FindRenamed(P->Steps, W[2], [&](const Step& Other) { return Other.Quest == Q; });
			if (I == None)
			{
				if (Q != None)
				{
					Notes.push_back("step " + std::string(W[1]) + "." + std::string(W[2]) + " no longer exists");
				}
				return true;
			}
			bStepKnown[Idx(I)] = true;
			const Step& Mine = P->Steps[Idx(I)];
			N.Steps[Idx(I)] = StepStatus(Status);
			if (StepStatus(Status) == StepStatus::Running)
			{
				N.Counts[Idx(I)] = Mine.Done == Trigger::Event ? std::min(Count, Mine.Times - 1) : 0;
				N.Crowds[Idx(I)] = Mine.Crowd > 0 ? Crowd : 0;
				LeftMs[Idx(I)] = {Main, Window};
			}
			return true;
		}
		if (Is("owed", 5))
		{
			const int Q = FindQuest(W[2]);
			const int R = Q == None ? None : FindReward(*P, Q, W[3], W[4]);
			New.Keep(W[1], R);
			if (R == None)
			{
				Notes.push_back("reward " + std::string(W[4]) + " of " + std::string(W[2]) + " no longer exists; " + std::string(W[1]) +
					" is still owed it and will not get it");
			}
			return !CleanKey(W[1]).empty();
		}
		if (Is("given", 5) || Is("left", 5))
		{
			const bool bLeft = W[0] == "left";
			const std::size_t Names = bLeft ? 2 : 1;
			std::uint32_t To = 0;
			if ((!bLeft && !ReadWhole(W[4], To)) || (bLeft && CleanKey(W[1]).empty()))
			{
				return false;
			}
			const int Q = FindQuest(W[Names]);
			const int R = Q == None ? None : FindReward(*P, Q, W[Names + 1], W[Names + 2]);
			if (R != None && !bLeft)
			{
				N.Given[Idx(R)] |= To;
			}
			else if (R != None)
			{
				const std::string Key = CleanKey(W[1]);
				const auto Known = std::find_if(New.Left.begin(), New.Left.end(), [&](const Absent& A) { return A.Key == Key; });
				if (Known == New.Left.end() && New.Left.size() >= MaxRemembered)
				{
					return true;
				}
				(Known != New.Left.end() ? *Known : New.Left.emplace_back(Absent{Key, {}})).Given.push_back(R);
			}
			return true;
		}
		return false;
	};

	Text.remove_prefix(SaveHeader.size());
	int LineNo = 1;
	while (!Text.empty())
	{
		const std::size_t End = std::min(Text.find('\n'), Text.size());
		std::string_view LineText = Text.substr(0, End);
		Text.remove_prefix(std::min(End + 1, Text.size()));
		if (LineText.ends_with('\r'))
		{
			LineText.remove_suffix(1);
		}
		const std::vector<std::string_view> Words = SplitWords(LineText);
		if (!Words.empty() && !ReadLine(Words))
		{
			Notes.push_back("line " + std::to_string(LineNo) + " of the save is damaged and was left out");
		}
		++LineNo;
	}

	// Steps the save does not know. Players who are past such a step are not sent back to it.
	for (std::size_t I = 0; I < P->Steps.size(); ++I)
	{
		const Step& Mine = P->Steps[I];
		if (bStepKnown[I] || N.Runs[Idx(Mine.Quest)] == 0 || N.Quests[Idx(Mine.Quest)] != QuestStatus::Active)
		{
			continue;
		}
		const std::string Name = P->Quests[Idx(Mine.Quest)].Name + "." + Mine.Name;
		if (std::any_of(Mine.Rivals.begin(), Mine.Rivals.end(), [&](int Rival) { return N.Steps[Idx(Rival)] == StepStatus::Done; }))
		{
			N.Steps[I] = StepStatus::Closed;
			Notes.push_back("step " + Name + " is new, but another choice was already made");
			continue;
		}
		std::vector<int> Open{int(I)};
		std::set<int> Seen{int(I)};
		while (!Open.empty() && !IsResolved(N.Steps[I]))
		{
			const std::vector<int>& Followers = P->Steps[Idx(Open.back())].Followers;
			Open.pop_back();
			for (const int Follower : Followers)
			{
				if (bStepKnown[Idx(Follower)] && N.Steps[Idx(Follower)] == StepStatus::Done)
				{
					N.Steps[I] = StepStatus::Skipped;
				}
				if (Seen.insert(Follower).second)
				{
					Open.push_back(Follower);
				}
			}
		}
		Notes.push_back("step " + Name + (IsResolved(N.Steps[I]) ? " is new and lies behind the players, so it is skipped" : " is new"));
	}

	// Make the pieces fit each other whatever the save said.
	for (int Slot = 0; Slot < MaxPlayers; ++Slot)
	{
		for (const int F : P->PrivateFacts)
		{
			std::int32_t& Cell = N.Private[Idx(Slot * P->NumPrivate + P->Facts[Idx(F)].Index)];
			Cell = New.IsPresent(Slot) ? Cell : P->Facts[Idx(F)].Default;
		}
		New.Keys[Idx(Slot)] = New.IsPresent(Slot) ? New.Keys[Idx(Slot)] : "";
	}
	for (std::uint32_t& Mask : N.Given)
	{
		Mask &= N.Present;
	}
	for (std::size_t I = 0; I < P->Steps.size(); ++I)
	{
		const Step& Mine = P->Steps[I];
		if (N.Steps[I] != StepStatus::Running)
		{
			continue;
		}
		if (N.Quests[Idx(Mine.Quest)] != QuestStatus::Active)
		{
			New.ClearProgress(int(I));
			N.Steps[I] = StepStatus::Open;
			continue;
		}
		const auto Remaining = [&](std::int64_t Saved, std::int64_t Whole)
		{
			return Whole <= 0 ? TimerOff : N.NowMs + (Saved > 0 ? std::min(Saved, Whole) : Whole);
		};
		N.Crowds[I] &= N.Present;
		N.Deadlines[I * 2] = Remaining(LeftMs[I][0], Mine.Done == Trigger::Wait ? Mine.WaitMs : Mine.LimitMs);
		N.Deadlines[I * 2 + 1] = N.Crowds[I] != 0 ? Remaining(LeftMs[I][1], Mine.WindowMs) : TimerOff;
	}
	New.Chance = Chance;
	New.Log = Log;
	New.bKeepOutputs = bKeepOutputs;
	New.Restart();
	New.bChanged = true;
	*this = std::move(New);
	return true;
}
}
