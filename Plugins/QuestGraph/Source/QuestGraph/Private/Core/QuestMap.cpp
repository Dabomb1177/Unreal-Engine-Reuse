#include "Core/QuestMap.h"

#include <algorithm>
#include <set>

namespace reuse::questgraph
{
namespace
{
template <class T> std::vector<std::string> NamesOfAll(const std::vector<T>& Things)
{
	std::vector<std::string> Names;
	for (const T& Mine : Things)
	{
		Names.push_back(Mine.Name);
	}
	return Names;
}

bool IsListenedTo(const Event& E) { return !E.bBuiltIn && !E.Listeners.empty(); }

bool NeedsTrigger(const Event& E) { return IsListenedTo(E) && !E.bWorld && !E.bFromCode; }

bool NeedsTrigger(const Fact& F) { return F.bWorld && F.bPlayer && !F.bFromCode; }

/** Calls Visit(fact, value) for each value that a place on the map has to give. A number is one place: value None. */
template <class V> void ForEachPlace(const Program& P, V&& Visit)
{
	const std::vector<bool> bRead = FactsThatAreRead(P);
	for (int F = 0; F < int(P.Facts.size()); ++F)
	{
		const Fact& Mine = P.Facts[std::size_t(F)];
		if (!bRead[std::size_t(F)] || !NeedsTrigger(Mine))
		{
			continue;
		}
		for (std::int32_t Value = Mine.Low; Value <= Mine.High && Mine.Type != FactType::Int; ++Value)
		{
			if (Value != Mine.Default)
			{
				Visit(F, Value);
			}
		}
		if (Mine.Type == FactType::Int)
		{
			Visit(F, None);
		}
	}
}

std::string OnLine(int Line) { return " (line " + std::to_string(Line) + ")"; }
}

std::vector<bool> FactsThatAreRead(const Program& P)
{
	std::vector<bool> bRead(P.Facts.size());
	for (const Node& N : P.Nodes)
	{
		if (N.Kind == Op::Value || N.Kind == Op::Pair)
		{
			bRead[std::size_t(N.A)] = true;
			bRead[std::size_t(N.Kind == Op::Pair ? N.B : N.A)] = true;
		}
	}
	return bRead;
}

std::vector<std::string> NeedsOf(const Program& P)
{
	std::vector<std::string> Needs;
	for (const Event& E : P.Events)
	{
		if (NeedsTrigger(E))
		{
			Needs.push_back("trigger with Event = " + E.Name);
		}
	}
	ForEachPlace(P, [&](int F, std::int32_t Value)
	{
		const Fact& Mine = P.Facts[std::size_t(F)];
		Needs.push_back("trigger with Fact = " + Mine.Name + (Value == None ? "" :
			", ValueInside = " + P.ValueText(F, Value) + ", ValueOutside = " + P.ValueText(F, Mine.Default)));
	});
	for (const Event& E : P.Events)
	{
		if (IsListenedTo(E) && !NeedsTrigger(E))
		{
			Needs.push_back("code that calls RaiseEvent: " + E.Name);
		}
	}
	const std::vector<bool> bRead = FactsThatAreRead(P);
	for (std::size_t F = 0; F < P.Facts.size(); ++F)
	{
		if (bRead[F] && P.Facts[F].bWorld && !NeedsTrigger(P.Facts[F]))
		{
			Needs.push_back("code that calls SetFact: " + P.Facts[F].Name + (P.Facts[F].bPlayer ? " (for a player)" : ""));
		}
	}
	std::set<std::string> Named;
	for (const Reward& R : P.Rewards)
	{
		const std::string Text = R.Name + (R.Amount != 0 ? " (amount)" : "");
		if (Named.insert(Text).second)
		{
			Needs.push_back("code bound to OnReward: " + Text);
		}
	}
	return Needs;
}

std::vector<std::string> CompareMap(const Program& P, const std::vector<MapTrigger>& Triggers)
{
	std::vector<std::string> Problems;
	std::set<int> Raised, Set;
	std::set<std::pair<int, std::int32_t>> Places;
	for (const MapTrigger& T : Triggers)
	{
		const std::string Who = "trigger " + T.Name;
		if (T.Event.empty() && T.Fact.empty())
		{
			Problems.push_back(Who + " has neither an Event nor a Fact, so it does nothing");
		}
		if (const int E = P.FindEvent(T.Event); E != None)
		{
			Raised.insert(E);
			if (P.Events[std::size_t(E)].bBuiltIn)
			{
				Problems.push_back(Who + " raises event " + T.Event + ", which happens by itself and cannot be raised");
			}
		}
		else if (!T.Event.empty())
		{
			Problems.push_back(Who + " raises event " + T.Event + ", which the quest file does not have" + Suggest(T.Event, NamesOfAll(P.Events)));
		}
		if (T.Fact.empty())
		{
			continue;
		}
		const int F = P.FindFact(T.Fact);
		if (F == None)
		{
			Problems.push_back(Who + " sets fact " + T.Fact + ", which the quest file does not have" + Suggest(T.Fact, NamesOfAll(P.Facts)));
			continue;
		}
		const Fact& Mine = P.Facts[std::size_t(F)];
		if (!Mine.bWorld || !Mine.bPlayer)
		{
			Problems.push_back(Who + " sets fact " + T.Fact + ", which is not a `world player` fact, so a trigger cannot keep it for each player");
			continue;
		}
		Set.insert(F);
		for (const std::string* Text : {&T.Inside, &T.Outside})
		{
			std::int32_t Value = 0;
			if (!P.ParseValue(F, *Text, Value))
			{
				Problems.push_back(Who + " sets fact " + T.Fact + " to " + (Text->empty() ? "nothing" : *Text) + ", which is none of its values" +
					Suggest(*Text, Mine.Values));
			}
			else
			{
				Places.insert({F, Value});
			}
		}
	}
	for (int I = 0; I < int(P.Events.size()); ++I)
	{
		const Event& E = P.Events[std::size_t(I)];
		if (!NeedsTrigger(E) || Raised.count(I))
		{
			continue;
		}
		const auto Step = std::find_if(E.Listeners.begin(), E.Listeners.end(), [](const Listener& L) { return L.Kind == Reacts::StepDone; });
		Problems.push_back("no trigger on the map raises event " + E.Name + OnLine(E.Line) +
			(Step == E.Listeners.end() ? "" : ", which step " + P.Steps[std::size_t(Step->Index)].Name + " waits for") +
			". Place one, or write `from code` behind the event if code raises it");
	}
	ForEachPlace(P, [&](int F, std::int32_t Value)
	{
		if (Value == None ? !Set.count(F) : !Places.count({F, Value}))
		{
			const Fact& Mine = P.Facts[std::size_t(F)];
			Problems.push_back("no trigger on the map sets fact " + Mine.Name + OnLine(Mine.Line) + (Value == None ? "" : " to " + P.ValueText(F, Value)) +
				". Place one, or write `from code` behind the fact if code sets it");
		}
	});
	return Problems;
}
}
