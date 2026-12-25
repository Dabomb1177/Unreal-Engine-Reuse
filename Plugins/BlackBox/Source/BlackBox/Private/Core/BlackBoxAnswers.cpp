#include "Core/BlackBoxAnswers.h"

#include <algorithm>
#include <cmath>
#include <set>

namespace reuse::blackbox
{
std::string_view KindName(Kind K)
{
	static constexpr std::string_view Names[] = {"nothing", "int", "number", "bool", "text", "entity", "event", "position"};
	return Names[std::size_t(K)];
}

double Percentile(std::vector<std::pair<double, double>>& ValuesAndWeights, double Percent)
{
	std::sort(ValuesAndWeights.begin(), ValuesAndWeights.end());
	double Total = 0;
	for (const auto& [V, Weight] : ValuesAndWeights)
	{
		Total += Weight;
	}
	const double Target = Percent * Total / 100;
	double Below = 0;
	for (const auto& [V, Weight] : ValuesAndWeights)
	{
		Below += Weight;
		if (Below >= Target)
		{
			return V;
		}
	}
	return ValuesAndWeights.empty() ? 0 : ValuesAndWeights.back().first;
}

std::string Answerer::Run(Recording* Other)
{
	Out.Open('{').Key("ok").Bool(true);
	switch (Asked.Is)
	{
	case Query::What::Info: Info(); break;
	case Query::What::Types: Types(); break;
	case Query::What::Entities: Entities(); break;
	case Query::What::Events: Events(); break;
	case Query::What::Stats: Stats(); break;
	case Query::What::Why: Why(); break;
	case Query::What::Explain: Explain(Scan.ResolveOne(Asked.Of)); break;
	case Query::What::Trace: Trace(); break;
	case Query::What::Outliers: Outliers(); break;
	case Query::What::Changes: Changes(); break;
	case Query::What::Compare: Compare(Other); break;
	}
	if (Scan.Error)
	{
		return {};
	}
	for (const Recording* R : {&From, Other})
	{
		if (R)
		{
			Warnings.insert(Warnings.end(), R->Problems.begin(), R->Problems.end());
			if (R->DamagedChunks)
			{
				Warnings.push_back(std::to_string(R->DamagedChunks) + " damaged parts of the recording were skipped");
			}
		}
	}
	if (!Warnings.empty())
	{
		Out.Key("warnings").Open('[');
		for (const std::string& Warning : Warnings)
		{
			Out.String(Warning);
		}
		Out.Close(']');
	}
	Out.Key("chunks").Open('{').Key("read").Number(Scan.ChunksRead).Key("of").Number(std::uint64_t(From.Chunks.size())).Close('}');
	Out.Close('}');
	return std::move(Out.Text);
}

/** Events that never reached the recording make every count of their type too low, so say so. */
void Answerer::NoteLost(const Plan& Of)
{
	Plan Losses;
	Losses.Selected.assign(From.Types.size(), 0);
	for (std::size_t T = 0; T < From.Types.size(); ++T)
	{
		Losses.Selected[T] = From.Types[T].Name == "bb_lost" && From.Types[T].Fields.size() == 2;
	}
	Losses.From = Of.From;
	Losses.To = Of.To;
	std::map<std::string_view, std::int64_t> Counts;
	Scan.Visit(Losses, [&](const Row& At)
	{
		if (At.Field(0).Type == Kind::Text && At.Field(1).Type == Kind::Int)
		{
			Counts[At.Field(0).Text] += At.Field(1).Int;
		}
		return true;
	});
	for (const auto& [Name, Count] : Counts)
	{
		bool bSelected = false;
		for (std::size_t T = 0; T < From.Types.size(); ++T)
		{
			bSelected |= Of.Selected[T] && From.Types[T].Name == Name;
		}
		if (bSelected)
		{
			Warnings.push_back(std::to_string(Count) + " " + std::string(Name)
				+ " events of this time are missing: a buffer was full or a file could not be written");
		}
	}
}

void Answerer::Info()
{
	Out.Key("recordings").Open('[');
	for (std::size_t P = 0; P < From.Parts.size(); ++P)
	{
		const Part& Mine = From.Parts[P];
		Out.Open('{').Key("source").String(Scan.SourceOf(std::uint64_t(P) << PartShift)).Key("app").String(Mine.App);
		Out.Key("started_utc_ms").Number(Mine.StartedUtcMs).Key("files").Number(Mine.Files);
		Out.Key("ended").String(Mine.bEndedCleanly ? "properly" : "cut short");
		if (From.Parts.size() > 1)
		{
			Out.Key("aligned_by").String(Mine.AlignedBy).Key("clock_offset_s").Number(-Mine.Offset / 1e6);
		}
		Out.Close('}');
	}
	Out.Close(']').Key("from").String(Clock(From.First)).Key("to").String(Clock(From.Last));
	struct Counts
	{
		std::uint64_t Events = 0, Weighted = 0;
	};
	std::map<std::string, Counts> ByType;
	std::uint64_t Total = 0;
	for (const ChunkRead& C : From.Chunks)
	{
		for (std::size_t T = 0; T < C.Types.size(); ++T)
		{
			if (From.Types[C.Types[T]].Name.starts_with("bb_"))
			{
				continue;
			}
			Counts& Mine = ByType[From.Types[C.Types[T]].Name];
			Mine.Events += C.Contents.Types[T].Events;
			Mine.Weighted += C.Contents.Types[T].Weighted;
			Total += C.Contents.Types[T].Events;
		}
	}
	Out.Key("events").Number(Total).Key("types").Open('{');
	for (const auto& [Name, Mine] : ByType)
	{
		Out.Key(Name).Number(Mine.Weighted);
	}
	Out.Close('}').Key("sampled_types").Open('[');
	for (const auto& [Name, Mine] : ByType)
	{
		if (Mine.Weighted != Mine.Events)
		{
			Out.String(Name);
		}
	}
	std::map<std::string_view, std::int64_t> Kinds;
	for (const auto& [Id, Entity] : From.Entities)
	{
		++Kinds[Entity.TypeName];
	}
	Out.Close(']').Key("entities").Open('{');
	for (const auto& [Name, Count] : Kinds)
	{
		Out.Key(Name).Number(Count);
	}
	Out.Close('}');
	Plan Everything;
	Everything.Selected.assign(From.Types.size(), 1);
	Everything.From = From.First;
	Everything.To = From.Last;
	NoteLost(Everything);
}

void Answerer::Types()
{
	std::vector<std::uint64_t> Events(From.Types.size());
	for (const ChunkRead& C : From.Chunks)
	{
		for (std::size_t T = 0; T < C.Types.size(); ++T)
		{
			Events[C.Types[T]] += C.Contents.Types[T].Weighted;
		}
	}
	Out.Key("types").Open('[');
	for (std::size_t T = 0; T < From.Types.size(); ++T)
	{
		const Schema& Type = From.Types[T];
		if (Type.Name.starts_with("bb_"))
		{
			continue;
		}
		Out.Open('{').Key("type").String(Type.Name).Key("important").Bool(Type.Keep == Lane::Main);
		Out.Key("decision").Bool(Type.bDecision).Key("events").Number(Events[T]).Key("fields").Open('{');
		for (const Field& F : Type.Fields)
		{
			Out.Key(F.Name).String(KindName(F.Type));
		}
		Out.Close('}').Close('}');
	}
	Out.Close(']');
}

void Answerer::Entities()
{
	std::vector<EntityId> Wanted;
	if (Asked.Events.For && !Scan.ResolveEntities(*Asked.Events.For, Wanted))
	{
		return;
	}
	if (!Asked.Events.For)
	{
		for (const auto& [Id, Entity] : From.Entities)
		{
			Wanted.push_back(Id);
		}
	}
	Out.Key("total").Number(std::uint64_t(Wanted.size())).Key("entities").Open('[');
	for (std::size_t I = 0; I < std::min(Wanted.size(), Limit(50)); ++I)
	{
		Scan.WriteEntity(Out, Wanted[I], true);
	}
	Out.Close(']');
}

namespace
{
struct Ranked
{
	Value Key;
	std::size_t Number;
};

/** Empty keys come last in both directions, and equal keys keep their order. */
void Rank(std::vector<Ranked>& List, bool bDescending)
{
	std::stable_sort(List.begin(), List.end(), [&](const Ranked& A, const Ranked& B)
	{
		if ((A.Key.Type == Kind::None) != (B.Key.Type == Kind::None))
		{
			return B.Key.Type == Kind::None;
		}
		const int Result = Order(A.Key, B.Key);
		return bDescending ? Result > 0 : Result < 0;
	});
}
}

void Answerer::Events()
{
	Plan Mine;
	Operand OrderField;
	if (!Scan.Resolve(Asked.Events, Mine))
	{
		return;
	}
	const bool bOrder = !Asked.Events.OrderBy.empty();
	if (bOrder)
	{
		if (!Asked.Events.OrderField)
		{
			Scan.Fail("single events cannot be ordered by '" + Asked.Events.OrderBy + "'", Asked.Events.OrderAt, "use stats for this");
			return;
		}
		OrderField = *Asked.Events.OrderField;
		if (!Scan.Resolve(OrderField, Mine))
		{
			return;
		}
	}
	std::uint64_t Rows = 0, Weighted = 0;
	std::map<std::string_view, std::uint64_t> ByType;
	std::vector<Ranked> Keys;
	std::vector<EventId> Ids;
	Json Shown;
	Shown.Open('[');
	Scan.Visit(Mine, [&](const Row& At)
	{
		++Rows;
		Weighted += std::uint64_t(1) << At.Event->Shift;
		++ByType[From.Types[At.Event->Type].Name];
		if (bOrder)
		{
			Keys.push_back({Scan.Evaluate(OrderField, At, Mine), Ids.size()});
			Ids.push_back(At.Event->Id);
		}
		else if (Rows <= Limit(50))
		{
			Scan.WriteEvent(Shown, At);
			Shown.Close('}');
		}
		return true;
	});
	Rank(Keys, Asked.Events.bDescending);
	for (std::size_t I = 0; I < std::min(Keys.size(), Limit(50)); ++I)
	{
		if (const FoundEvent Found = Scan.Find(Ids[Keys[I].Number]))
		{
			Scan.WriteEvent(Shown, Found.Get());
			Shown.Close('}');
		}
	}
	Shown.Close(']');
	Out.Key("matched").Number(Rows);
	if (Weighted != Rows)
	{
		Out.Key("matched_estimate").Number(Weighted);
	}
	Out.Key("by_type").Open('{');
	for (const auto& [Name, Count] : ByType)
	{
		Out.Key(Name).Number(Count);
	}
	Out.Close('}').Key("events").Raw(Shown.Text);
	NoteLost(Mine);
}

namespace
{
struct ValueLess
{
	bool operator()(const Value& A, const Value& B) const { return Order(A, B) < 0; }
	bool operator()(const std::vector<Value>& A, const std::vector<Value>& B) const
	{
		return std::lexicographical_compare(A.begin(), A.end(), B.begin(), B.end(), *this);
	}
};

struct Accumulator
{
	double Sum = 0;
	double Weight = 0;
	Value Least, Most;
	std::vector<std::pair<double, double>> Samples;
	std::set<Value, ValueLess> Seen;

	void Add(const Aggregate& How, const Value& V, double W)
	{
		if (V.Type == Kind::None)
		{
			return;
		}
		Weight += W;
		switch (How.Is)
		{
		case Aggregate::What::Sum:
		case Aggregate::What::Average: Sum += W * AsNumber(V); break;
		case Aggregate::What::Least: Least = Least.Type == Kind::None || Order(V, Least) < 0 ? V : Least; break;
		case Aggregate::What::Most: Most = Most.Type == Kind::None || Order(V, Most) > 0 ? V : Most; break;
		case Aggregate::What::Percentile: Samples.emplace_back(AsNumber(V), W); break;
		case Aggregate::What::Distinct: Seen.insert(V); break;
		default: break;
		}
	}

	Value Result(const Aggregate& How)
	{
		switch (How.Is)
		{
		case Aggregate::What::Sum: return Value::OfFloat(Sum);
		case Aggregate::What::Average: return Weight > 0 ? Value::OfFloat(Sum / Weight) : Value();
		case Aggregate::What::Least: return Least;
		case Aggregate::What::Most: return Most;
		case Aggregate::What::Percentile: return Samples.empty() ? Value() : Value::OfFloat(Percentile(Samples, How.Percent));
		case Aggregate::What::Distinct: return Value::OfInt(std::int64_t(Seen.size()));
		default: return {};
		}
	}
};

struct Group
{
	std::uint64_t Weighted = 0;
	double Uncertainty = 0; // variance of the weighted count that sampling causes
	std::vector<Accumulator> Results;
	std::vector<Value> Columns; // of Results, once complete
};
}

void Answerer::Stats()
{
	Plan Mine;
	if (!Scan.Resolve(Asked.Events, Mine))
	{
		return;
	}
	std::vector<Operand> Keys = Asked.Events.By;
	std::vector<Aggregate> Aggregates = Asked.Aggregates;
	const bool bNothing = std::none_of(Mine.Selected.begin(), Mine.Selected.end(), [](char S) { return S != 0; });
	for (Operand& Key : Keys)
	{
		if (!bNothing && !Scan.Resolve(Key, Mine))
		{
			return;
		}
	}
	for (Aggregate& A : Aggregates)
	{
		if (A.Is == Aggregate::What::Count || bNothing)
		{
			continue;
		}
		if (!Scan.Resolve(A.Of, Mine))
		{
			return;
		}
		if (A.Is != Aggregate::What::Distinct && !(A.Of.Classes & (ClassNumber | ClassBool)))
		{
			Scan.Fail("'" + A.Label + "' needs a number, and '" + A.Of.Label + "' is not one", A.Of.At, "count and distinct work with everything");
			return;
		}
	}
	const std::string& OrderBy = Asked.Events.OrderBy;
	std::size_t OrderColumn = 0; // keys first, then aggregates
	if (!OrderBy.empty())
	{
		std::string Known;
		while (OrderColumn < Keys.size() + Aggregates.size())
		{
			const std::string& Label = OrderColumn < Keys.size() ? Keys[OrderColumn].Label : Aggregates[OrderColumn - Keys.size()].Label;
			if (SameText(Label, OrderBy))
			{
				break;
			}
			Known += (Known.empty() ? "order by one of: " : ", ") + Label;
			++OrderColumn;
		}
		if (OrderColumn == Keys.size() + Aggregates.size())
		{
			Scan.Fail("the answer has no column '" + OrderBy + "'", Asked.Events.OrderAt, Known);
			return;
		}
	}

	std::map<std::vector<Value>, Group, ValueLess> Groups;
	if (Keys.empty())
	{
		Groups[{}].Results.resize(Aggregates.size());
	}
	std::vector<Value> Key(Keys.size());
	Scan.Visit(Mine, [&](const Row& At)
	{
		for (std::size_t K = 0; K < Keys.size(); ++K)
		{
			Key[K] = Scan.Evaluate(Keys[K], At, Mine);
		}
		Group& G = Groups[Key];
		G.Results.resize(Aggregates.size());
		const double Weight = At.Event->Weight();
		G.Weighted += std::uint64_t(1) << At.Event->Shift;
		G.Uncertainty += Weight * (Weight - 1);
		for (std::size_t A = 0; A < Aggregates.size(); ++A)
		{
			if (Aggregates[A].Is != Aggregate::What::Count)
			{
				const Value V = Scan.Evaluate(Aggregates[A].Of, At, Mine);
				const bool bUsable = Aggregates[A].Is == Aggregate::What::Distinct || IsNumber(V) || V.Type == Kind::Bool;
				G.Results[A].Add(Aggregates[A], bUsable ? V : Value(), Weight);
			}
		}
		return true;
	});

	std::vector<std::pair<const std::vector<Value>*, Group*>> List;
	std::vector<Ranked> Ranking;
	for (auto& [GroupKey, G] : Groups)
	{
		for (std::size_t A = 0; A < Aggregates.size(); ++A)
		{
			const bool bCount = Aggregates[A].Is == Aggregate::What::Count;
			G.Columns.push_back(bCount ? Value::OfInt(std::int64_t(G.Weighted)) : G.Results[A].Result(Aggregates[A]));
		}
		const Value By = OrderColumn < Keys.size() ? GroupKey[OrderColumn]
			: G.Columns.empty() ? Value() : G.Columns[OrderColumn - Keys.size()];
		Ranking.push_back({By, List.size()});
		List.emplace_back(&GroupKey, &G);
	}
	if (!OrderBy.empty())
	{
		Rank(Ranking, Asked.Events.bDescending);
	}
	if (!Keys.empty())
	{
		Out.Key("total_groups").Number(std::uint64_t(List.size()));
		Out.Key("groups").Open('[');
	}
	else
	{
		Out.Key("result");
	}
	for (std::size_t I = 0; I < std::min(List.size(), Keys.empty() ? std::size_t(1) : Limit(50)); ++I)
	{
		const auto& [GroupKey, G] = List[Ranking[I].Number];
		Out.Open('{');
		for (std::size_t K = 0; K < Keys.size(); ++K)
		{
			Out.Key(Keys[K].Label);
			if (Keys[K].Is == Operand::What::Bucket)
			{
				Out.String(Clock(ToTime((*GroupKey)[K].Float)));
			}
			else
			{
				Scan.WriteValue(Out, (*GroupKey)[K]);
			}
		}
		for (std::size_t A = 0; A < Aggregates.size(); ++A)
		{
			Out.Key(Aggregates[A].Label);
			Scan.WriteValue(Out, G->Columns[A]);
		}
		if (G->Uncertainty > 0)
		{
			Out.Key("count_error").Number(std::sqrt(G->Uncertainty));
		}
		Out.Close('}');
	}
	if (!Keys.empty())
	{
		Out.Close(']');
	}
	NoteLost(Mine);
}

/** The chain of causes that ends with this event, oldest first. */
void Answerer::WriteCauses(const FoundEvent& Of)
{
	constexpr std::size_t MaxChain = 100;
	if (!Of)
	{
		return;
	}
	std::vector<FoundEvent> Chain = {Of};
	EventId Missing = 0;
	while (const EventId Cause = Chain.back().Get().Event->Cause)
	{
		const FoundEvent Next = Scan.Find(Cause);
		const bool bLoop = Next && std::any_of(Chain.begin(), Chain.end(), [&](const FoundEvent& F) { return F.Get().Event->Id == Cause; });
		if (!Next || bLoop || Chain.size() == MaxChain)
		{
			Missing = Cause;
			break;
		}
		Chain.push_back(Next);
	}
	Out.Key("causes").Open('[');
	for (std::size_t I = Chain.size(); I-- > 0;)
	{
		const Row At = Chain[I].Get();
		Scan.WriteEvent(Out, At);
		if (I + 1 < Chain.size())
		{
			Out.Key("after_s").Number(double(At.Event->Time - Chain[I + 1].Get().Event->Time) / 1e6);
		}
		Out.Close('}');
	}
	Out.Close(']');
	if (Missing)
	{
		Out.Key("earlier_cause").Open('{').Key("id");
		Scan.WriteId(Out, Missing);
		Out.Key("note").String("not in the recording: sampled out, lost, or deleted with old files").Close('}');
	}
}

void Answerer::Trace()
{
	const FoundEvent Start = Scan.ResolveOne(Asked.Of);
	if (!Start)
	{
		return;
	}
	WriteCauses(Start);

	const EventRead& Root = *Start.Get().Event;
	Plan Later;
	Later.Selected.assign(From.Types.size(), 1);
	Later.From = Root.Time;
	Later.To = From.Last;
	std::unordered_map<EventId, std::vector<EventId>> Effects;
	Scan.Visit(Later, [&](const Row& At)
	{
		if (At.Event->Cause)
		{
			Effects[At.Event->Cause].push_back(At.Event->Id);
		}
		return true;
	});
	struct Effect
	{
		EventId Id;
		int Steps;
	};
	std::vector<Effect> Found = {{Root.Id, 0}};
	std::unordered_set<EventId> Seen = {Root.Id};
	for (std::size_t I = 0; I < Found.size(); ++I)
	{
		const Effect Of = Found[I];
		for (const EventId Id : Effects[Of.Id])
		{
			if (Seen.insert(Id).second)
			{
				Found.push_back({Id, Of.Steps + 1});
			}
		}
	}
	Out.Key("effects_total").Number(std::uint64_t(Found.size() - 1)).Key("effects").Open('[');
	for (std::size_t I = 1; I < std::min(Found.size(), std::size_t(51)); ++I)
	{
		if (const FoundEvent Next = Scan.Find(Found[I].Id))
		{
			Scan.WriteEvent(Out, Next.Get());
			Out.Key("steps").Number(Found[I].Steps).Close('}');
		}
	}
	Out.Close(']');
}

std::string Ask(Recording& From, std::string_view Question, Recording* Other)
{
	Query Asked;
	Problem Error = Parse(ValidText(Question), Asked);
	std::string Answer;
	if (!Error)
	{
		Answerer Mine(From, Asked);
		Answer = Mine.Run(Other);
		if (Answer.empty())
		{
			Error = Mine.Reason();
		}
	}
	if (!Answer.empty())
	{
		return Answer;
	}
	Json Out;
	Out.Open('{').Key("ok").Bool(false).Key("error").String(Error.Message);
	if (Error.At)
	{
		Out.Key("at").Number(Error.At);
	}
	if (!Error.Hint.empty())
	{
		Out.Key("hint").String(Error.Hint);
	}
	Out.Close('}');
	return Out.Text;
}
}
