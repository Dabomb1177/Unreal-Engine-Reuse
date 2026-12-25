#include "Core/BlackBoxAnswers.h"

#include <algorithm>
#include <cmath>
#include <set>

/** Questions about what is unusual. The statistics are robust: a few wild values cannot hide each other. */
namespace reuse::blackbox
{
namespace
{
double Median(std::vector<double> Values)
{
	std::sort(Values.begin(), Values.end());
	const std::size_t Half = Values.size() / 2;
	return Values.size() % 2 ? Values[Half] : (Values[Half - 1] + Values[Half]) / 2;
}

double Mean(const std::vector<double>& Values)
{
	double Sum = 0;
	for (const double V : Values)
	{
		Sum += V;
	}
	return Sum / double(Values.size());
}

double DistanceCm(const Value& A, const Value& B)
{
	double Sum = 0;
	for (std::size_t Axis = 0; Axis < 3; ++Axis)
	{
		const double D = (double(A.Tenths[Axis]) - double(B.Tenths[Axis])) / 10;
		Sum += D * D;
	}
	return std::sqrt(Sum);
}

/** What one entity did with one field. */
struct Movement
{
	int Count = 0;
	Value Now, Anchor;
	TimeUs First = 0, Last = 0, AnchorAt = 0;
	double Path = 0;
	TimeUs LongestStill = 0;

	void Add(TimeUs Time, const Value& V)
	{
		if (Count++ == 0)
		{
			First = AnchorAt = Time;
			Anchor = V;
		}
		else
		{
			Path += DistanceCm(Now, V);
		}
		if (DistanceCm(Anchor, V) > 50)
		{
			Anchor = V;
			AnchorAt = Time;
		}
		LongestStill = std::max(LongestStill, Time - AnchorAt);
		Now = V;
		Last = Time;
	}
};

struct Life
{
	bool bSeen = false;
	TimeUs First = 0, Last = 0;
	std::map<std::string, double> Counts;                    // weighted events, by type
	std::map<std::string, std::pair<double, double>> Totals; // weighted sum and weight, by type.field
	std::map<std::string, int> Samples;
	std::map<std::string, Movement> Movements;
};

struct Finding
{
	EntityId Entity;
	std::string Metric;
	double Value, Middle, Score;
	std::size_t Peers;
};
}

TimeUs Answerer::CoveredFrom(const Recording& In, std::string_view TypeName) const
{
	TimeUs Result = In.Last;
	for (const Schema& Type : In.Types)
	{
		Result = Type.Name == TypeName ? std::min(Result, In.LaneFirst[Type.Keep == Lane::Main]) : Result;
	}
	return Result;
}

void Answerer::Outliers()
{
	constexpr std::size_t MinPeers = 8;
	constexpr double MinScore = 3.5; // the usual limit for this score
	Plan Mine;
	if (!Scan.Resolve(Asked.Events, Mine))
	{
		return;
	}
	std::map<EntityId, Life> Lives;
	Scan.Visit(Mine, [&](const Row& At)
	{
		const EventRead& E = *At.Event;
		if (!E.Entity)
		{
			return true;
		}
		const Schema& Type = From.Types[E.Type];
		Life& L = Lives[E.Entity];
		L.First = L.bSeen ? L.First : E.Time;
		L.Last = E.Time;
		L.bSeen = true;
		L.Counts[Type.Name] += E.Weight();
		for (std::size_t F = 0; F < Type.Fields.size(); ++F)
		{
			const Value& V = At.Field(F);
			const std::string Name = Type.Name + "." + Type.Fields[F].Name;
			if (IsNumber(V))
			{
				auto& [Sum, Weight] = L.Totals[Name];
				Sum += E.Weight() * AsNumber(V);
				Weight += E.Weight();
				++L.Samples[Name];
			}
			else if (V.Type == Kind::Position)
			{
				L.Movements[Name].Add(E.Time, V);
			}
		}
		return true;
	});

	struct Measured
	{
		EntityId Entity;
		double Value;
	};
	std::map<std::pair<std::string_view, std::string>, std::vector<Measured>> Metrics; // by kind and metric
	std::map<std::string_view, std::vector<EntityId>> Kinds;
	std::map<std::string_view, std::set<std::string>> TypesOfKind;
	for (const auto& [Id, L] : Lives)
	{
		const auto Named = From.Entities.find(Id);
		if (Named == From.Entities.end() || L.Last - L.First < 5'000'000)
		{
			continue; // too short to have a rate
		}
		const std::string_view KindOf = Named->second.TypeName;
		Kinds[KindOf].push_back(Id);
		for (const auto& [Name, Count] : L.Counts)
		{
			TypesOfKind[KindOf].insert(Name);
		}
		for (const auto& [Name, Total] : L.Totals)
		{
			if (L.Samples.at(Name) >= 3)
			{
				Metrics[{KindOf, "avg " + Name}].push_back({Id, Total.first / Total.second});
			}
		}
		for (const auto& [Name, M] : L.Movements)
		{
			if (M.Count >= 3 && M.Last > M.First)
			{
				Metrics[{KindOf, "speed of " + Name}].push_back({Id, M.Path / (double(M.Last - M.First) / 1e6)});
				Metrics[{KindOf, "longest stop of " + Name}].push_back({Id, double(M.LongestStill) / 1e6});
			}
		}
	}
	for (const auto& [KindOf, Members] : Kinds)
	{
		for (const std::string& Name : TypesOfKind[KindOf])
		{
			for (const EntityId Id : Members)
			{
				const Life& L = Lives[Id];
				const auto Count = L.Counts.find(Name);
				const double Minutes = double(L.Last - std::max(L.First, CoveredFrom(From, Name))) / 60e6;
				if (Minutes * 60 >= 5)
				{
					Metrics[{KindOf, Name + " per minute"}].push_back({Id, (Count == L.Counts.end() ? 0 : Count->second) / Minutes});
				}
			}
		}
	}

	std::vector<Finding> Findings;
	for (const auto& [Key, List] : Metrics)
	{
		if (List.size() < MinPeers)
		{
			continue;
		}
		std::vector<double> Values, Offsets;
		for (const Measured& M : List)
		{
			Values.push_back(M.Value);
		}
		const double Middle = Median(Values);
		for (const double V : Values)
		{
			Offsets.push_back(std::fabs(V - Middle));
		}
		// When more than half agree exactly the median offset is 0, and the mean offset takes over.
		const double MedianOffset = Median(Offsets);
		const double Unit = MedianOffset > 0 ? MedianOffset / 0.6745 : Mean(Offsets) * 1.253314;
		for (const Measured& M : List)
		{
			const double Off = M.Value - Middle;
			if (Unit > 0 && std::fabs(Off) >= MinScore * Unit && std::fabs(Off) >= 0.2 * std::fabs(Middle))
			{
				Findings.push_back({M.Entity, Key.second, M.Value, Middle, Off / Unit, List.size()});
			}
		}
	}
	std::sort(Findings.begin(), Findings.end(), [](const Finding& A, const Finding& B)
	{
		const double X = std::fabs(A.Score), Y = std::fabs(B.Score);
		return X != Y ? X > Y : A.Entity != B.Entity ? A.Entity < B.Entity : A.Metric < B.Metric;
	});
	Out.Key("compared").Open('{');
	for (const auto& [KindOf, Members] : Kinds)
	{
		Out.Key(KindOf).Number(std::uint64_t(Members.size()));
	}
	Out.Close('}').Key("total").Number(std::uint64_t(Findings.size())).Key("outliers").Open('[');
	for (std::size_t I = 0; I < std::min(Findings.size(), Limit(20)); ++I)
	{
		const Finding& F = Findings[I];
		Out.Open('{').Key("entity");
		Scan.WriteEntity(Out, F.Entity);
		Out.Key("metric").String(F.Metric).Key("value").Number(F.Value).Key("usual").Number(F.Middle);
		Out.Key("peers").Number(std::uint64_t(F.Peers)).Key("score").Number(F.Score).Close('}');
	}
	Out.Close(']');
	NoteLost(Mine);
}

void Answerer::Changes()
{
	constexpr std::size_t Buckets = 60;
	constexpr std::size_t MinSide = 3;
	constexpr double MinScore = 5, MinEvents = 10;
	Plan Mine;
	if (!Scan.Resolve(Asked.Events, Mine))
	{
		return;
	}
	const TimeUs Start = std::max(Mine.From, From.First), End = std::min(Mine.To, From.Last);
	const double Width = double(End - Start) / double(Buckets);
	struct Bucket
	{
		double Sum = 0, Weight = 0;
	};
	std::map<std::string, std::vector<Bucket>> Series;
	Scan.Visit(Mine, [&](const Row& At)
	{
		const EventRead& E = *At.Event;
		const Schema& Type = From.Types[E.Type];
		const std::size_t Number = Width > 0 ? std::min(Buckets - 1, std::size_t(double(E.Time - Start) / Width)) : 0;
		const auto Add = [&](const std::string& Name, double Sum, double Weight)
		{
			std::vector<Bucket>& List = Series[Name];
			List.resize(Buckets);
			List[Number].Sum += Sum;
			List[Number].Weight += Weight;
		};
		Add(Type.Name + " per minute", E.Weight(), 0);
		for (std::size_t F = 0; F < Type.Fields.size(); ++F)
		{
			if (IsNumber(At.Field(F)))
			{
				Add("avg " + Type.Name + "." + Type.Fields[F].Name, E.Weight() * AsNumber(At.Field(F)), E.Weight());
			}
		}
		return true;
	});
	struct Change
	{
		std::string Name;
		TimeUs At;
		double Before, After, Score;
	};
	std::vector<Change> Found;
	for (const auto& [Name, List] : Series)
	{
		const bool bRate = !Name.starts_with("avg ");
		const TimeUs Covered = bRate ? CoveredFrom(From, Name.substr(0, Name.find(' '))) : 0;
		std::vector<double> Values;
		std::vector<std::size_t> Numbers;
		for (std::size_t B = 0; B < Buckets; ++B)
		{
			if (bRate ? double(Start) + double(B) * Width >= double(Covered) : List[B].Weight > 0)
			{
				Values.push_back(bRate ? List[B].Sum / (Width / 60e6) : List[B].Sum / List[B].Weight);
				Numbers.push_back(B);
			}
		}
		if (Values.size() < 4 * MinSide || !(Width > 0))
		{
			continue;
		}
		// Neighbouring buckets differ by noise alone, except at the change itself, which a median ignores.
		std::vector<double> Steps;
		for (std::size_t I = 1; I < Values.size(); ++I)
		{
			Steps.push_back(std::fabs(Values[I] - Values[I - 1]));
		}
		const double MedianStep = Median(Steps);
		double Noise = MedianStep > 0 ? MedianStep / 0.9539 : Mean(Steps) / 1.1284;
		double Total = 0, Left = 0;
		for (const double V : Values)
		{
			Total += V;
		}
		if (bRate)
		{
			// Events that have nothing to do with each other vary by the root of their number.
			const double Minutes = Width / 60e6, Events = Total * Minutes;
			Noise = Events >= MinEvents ? std::max(Noise, std::sqrt(Events / double(Values.size())) / Minutes) : 0;
		}
		if (!(Noise > 0))
		{
			continue;
		}
		Change Best{Name, 0, 0, 0, 0};
		const double Count = double(Values.size());
		for (std::size_t I = 1; I < Values.size(); ++I)
		{
			Left += Values[I - 1];
			if (I < MinSide || I > Values.size() - MinSide)
			{
				continue;
			}
			const double N = double(I), Before = Left / N, After = (Total - Left) / (Count - N);
			const double Score = std::fabs(After - Before) * std::sqrt(N * (Count - N) / Count) / Noise;
			if (Score > Best.Score)
			{
				Best = {Name, Start + TimeUs(std::floor(double(Numbers[I]) * Width)), Before, After, Score};
			}
		}
		if (Best.Score >= MinScore)
		{
			Found.push_back(Best);
		}
	}
	std::stable_sort(Found.begin(), Found.end(), [](const Change& A, const Change& B) { return A.Score > B.Score; });
	Out.Key("precision_s").Number(Width / 1e6).Key("changes").Open('[');
	for (std::size_t I = 0; I < std::min(Found.size(), Limit(20)); ++I)
	{
		const Change& C = Found[I];
		Out.Open('{').Key("what").String(C.Name).Key("at").String(Clock(C.At)).Key("before").Number(C.Before);
		Out.Key("after").Number(C.After).Key("score").Number(C.Score).Close('}');
	}
	Out.Close(']');
	NoteLost(Mine);
}

namespace
{
/** One type or field in one recording. */
struct Summary
{
	double Rows = 0;
	double Weight = 0;
	double WeightSquared = 0;
	double Sum = 0;
	double SumSquared = 0;
	std::vector<std::pair<double, double>> Samples;

	double Average() const { return Sum / Weight; }
	double ErrorSquared() const { return std::max(0.0, SumSquared / Weight - Average() * Average()) / Rows; }
};
}

void Answerer::Compare(Recording* Other)
{
	if (!Other)
	{
		Scan.Fail("compare needs a second recording", 0, "blackbox.py takes it as --with <file or folder>");
		return;
	}
	Scanner Second(*Other);
	std::map<std::string, Summary> Sides[2];
	std::pair<TimeUs, TimeUs> Range[2];
	Scanner* const Scanners[] = {&Scan, &Second};
	for (std::size_t Side = 0; Side < 2; ++Side)
	{
		Scanner& Mine = *Scanners[Side];
		Plan Wanted;
		if (!Mine.Resolve(Asked.Events, Wanted, Side == 1))
		{
			Scan.Fail("in the second recording: " + Mine.Error.Message, Mine.Error.At, Mine.Error.Hint);
			return;
		}
		Mine.Visit(Wanted, [&](const Row& At)
		{
			const Schema& Type = Mine.From.Types[At.Event->Type];
			const double Weight = At.Event->Weight();
			const auto Add = [&](const std::string& Name, double V, bool bSample)
			{
				Summary& S = Sides[Side][Name];
				S.Rows += 1;
				S.Weight += Weight;
				S.WeightSquared += Weight * Weight;
				S.Sum += Weight * V;
				S.SumSquared += Weight * V * V;
				if (bSample)
				{
					S.Samples.emplace_back(V, Weight);
				}
			};
			Add(Type.Name, 0, false);
			for (std::size_t F = 0; F < Type.Fields.size(); ++F)
			{
				if (IsNumber(At.Field(F)))
				{
					Add(Type.Name + "." + Type.Fields[F].Name, AsNumber(At.Field(F)), true);
				}
			}
			return true;
		});
		Range[Side] = {std::max(Wanted.From, Mine.From.First), std::min(Wanted.To, Mine.From.Last)};
	}
	Scan.ChunksRead += Second.ChunksRead;
	const auto Minutes = [&](std::size_t Side, TimeUs Covered)
	{
		return std::max(1e6, double(Range[Side].second - std::max(Range[Side].first, Covered))) / 60e6;
	};
	const auto MinutesOf = [&](std::size_t Side, const std::string& Name)
	{
		return Minutes(Side, CoveredFrom(Scanners[Side]->From, Name));
	};

	struct Difference
	{
		std::string Name;
		double Score;
	};
	std::vector<Difference> List;
	std::set<std::string> Names;
	for (const auto& Side : Sides)
	{
		for (const auto& [Name, S] : Side)
		{
			Names.insert(Name);
		}
	}
	for (const std::string& Name : Names)
	{
		const Summary &A = Sides[0][Name], &B = Sides[1][Name];
		double Off, ErrorSquared;
		if (Name.find('.') == Name.npos)
		{
			const double M = MinutesOf(0, Name), N = MinutesOf(1, Name);
			Off = B.Weight / N - A.Weight / M;
			ErrorSquared = A.WeightSquared / (M * M) + B.WeightSquared / (N * N);
		}
		else if (A.Rows > 0 && B.Rows > 0)
		{
			Off = B.Average() - A.Average();
			ErrorSquared = A.ErrorSquared() + B.ErrorSquared();
		}
		else
		{
			continue; // the difference in how often the event happens already says it
		}
		List.push_back({Name, ErrorSquared > 0 ? Off / std::sqrt(ErrorSquared) : Off == 0 ? 0 : Off > 0 ? 1000 : -1000});
	}
	std::stable_sort(List.begin(), List.end(), [](const Difference& A, const Difference& B) { return std::fabs(A.Score) > std::fabs(B.Score); });
	Out.Key("minutes").Open('[').Number(Minutes(0, Range[0].first)).Number(Minutes(1, Range[1].first)).Close(']').Key("differences").Open('[');
	for (std::size_t I = 0; I < std::min(List.size(), Limit(30)); ++I)
	{
		const std::string& Name = List[I].Name;
		Summary* const Pair[] = {&Sides[0][Name], &Sides[1][Name]};
		const bool bRate = Name.find('.') == Name.npos;
		Out.Open('{').Key("what").String(bRate ? Name + " per minute" : "avg " + Name);
		const auto Both = [&](std::string_view Key, auto Get)
		{
			Out.Key(Key).Open('[').Number(Get(0)).Number(Get(1)).Close(']');
		};
		if (bRate)
		{
			Both("values", [&](std::size_t Side) { return Pair[Side]->Weight / MinutesOf(Side, Name); });
		}
		else
		{
			Both("values", [&](std::size_t Side) { return Pair[Side]->Average(); });
			Both("p50", [&](std::size_t Side) { return Percentile(Pair[Side]->Samples, 50); });
			Both("p95", [&](std::size_t Side) { return Percentile(Pair[Side]->Samples, 95); });
		}
		Out.Key("score").Number(List[I].Score).Close('}');
	}
	Out.Close(']');
}
}
