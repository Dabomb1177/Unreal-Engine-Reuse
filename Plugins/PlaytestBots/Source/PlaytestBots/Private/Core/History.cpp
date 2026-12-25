#include "Core/History.h"

#include "Core/Detectors.h"
#include "Core/Recording.h"
#include "Core/Statistics.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace reuse::playtestbots
{
namespace
{
constexpr std::size_t MaxLines = 2000000;

template <class... Values>
void Append(std::string& To, const char* Format, Values... Args)
{
	char Buffer[400];
	std::snprintf(Buffer, sizeof Buffer, Format, Args...);
	To += Buffer;
}

/** Tabs and line ends separate fields and lines, so text has them escaped. */
std::string Escaped(std::string_view Text)
{
	std::string Result;
	for (const char Letter : Text)
	{
		if (Letter == '%' || std::uint8_t(Letter) < 32)
		{
			Append(Result, "%%%02x", unsigned(std::uint8_t(Letter)));
		}
		else
		{
			Result += Letter;
		}
	}
	return Result;
}

std::string Unescaped(std::string_view Text)
{
	std::string Result;
	for (std::size_t I = 0; I < Text.size(); ++I)
	{
		if (Text[I] == '%' && I + 2 < Text.size())
		{
			const char Code[3] = {Text[I + 1], Text[I + 2], 0};
			Result += char(std::strtol(Code, nullptr, 16));
			I += 2;
		}
		else
		{
			Result += Text[I];
		}
	}
	return Result;
}

struct Fields
{
	std::vector<std::string_view> Parts;
	std::size_t At = 1;
	bool bGood = true;

	explicit Fields(std::string_view Line)
	{
		for (std::size_t Begin = 0; Begin <= Line.size() && Parts.size() < 64;)
		{
			const std::size_t End = std::min(Line.find('\t', Begin), Line.size());
			Parts.push_back(Line.substr(Begin, End - Begin));
			Begin = End + 1;
		}
	}
	std::string_view Raw()
	{
		bGood &= At < Parts.size();
		return bGood ? Parts[At++] : std::string_view();
	}
	std::string Words() { return Unescaped(Raw()); }
	double Number(double Low = -1e15, double High = 1e15)
	{
		const std::string Copy(Raw());
		char* End = nullptr;
		const double Value = std::strtod(Copy.c_str(), &End);
		bGood &= !Copy.empty() && End == Copy.c_str() + Copy.size() && Value >= Low && Value <= High;
		return bGood ? Value : 0;
	}
	std::uint64_t Whole()
	{
		const std::string Copy(Raw());
		char* End = nullptr;
		const std::uint64_t Value = std::strtoull(Copy.c_str(), &End, 10);
		bGood &= !Copy.empty() && End == Copy.c_str() + Copy.size();
		return bGood ? Value : 0;
	}
	Vec3 Place()
	{
		Vec3 Result;
		Result.X = Number(-1e8, 1e8);
		Result.Y = Number(-1e8, 1e8);
		Result.Z = Number(-1e8, 1e8);
		return Result;
	}
};
}

bool IsSameRun(const RunRecord& A, const RunRecord& B)
{
	return A.StartedAt == B.StartedAt && A.Seed == B.Seed && A.Map == B.Map && A.Process == B.Process;
}

std::string WriteRun(const RunRecord& Run)
{
	std::string Text = "playtest-run\t1\n";
	Text += "map\t" + Escaped(Run.Map) + "\nbuild\t" + Escaped(Run.Build) + "\n";
	Append(Text, "started\t%lld\nseed\t%llu\nbots\t%d\nseconds\t%.1f\nfinished\t%d\ncovered\t%d\n", (long long)Run.StartedAt, (unsigned long long)Run.Seed, Run.Bots, Run.Seconds, int(Run.bFinished), int(Run.bCovered));
	Text += "sources\t" + Escaped(Run.Sources) + "\nprocess\t" + Escaped(Run.Process) + "\n";
	for (const auto& [Name, Value] : Run.Metrics)
	{
		if (std::fabs(Value) < 1e15)
		{
			Text += "metric\t" + Escaped(Name);
			Append(Text, "\t%.6g\n", Value);
		}
	}
	for (const auto& [Zone, Milliseconds] : Run.ZoneMs)
	{
		Append(Text, "zone\t%llu\t%.3f\n", (unsigned long long)Zone, Milliseconds);
	}
	for (const Finding& Each : Run.Findings)
	{
		Append(Text, "finding\t%s\t%.0f\t%.0f\t%.0f\t%.1f\t%d\t%d\t%d", Info(Each.Kind).Name, Each.Location.X, Each.Location.Y, Each.Location.Z, Each.Time, Each.Count, Each.ReplaysTried, Each.ReplaysShown);
		Text += "\t" + Escaped(Each.Id) + "\t" + Escaped(Each.Detail) + "\n";
		Append(Text, "start\t%.0f\t%.0f\t%.0f\n", Each.Repro.Start.X, Each.Repro.Start.Y, Each.Repro.Start.Z);
		for (const Segment& Part : Each.Repro.Segments)
		{
			Append(Text, "do\t%d\t%d\t%d\t%d\t%u\n", int(Part.Input.Move), int(Part.Input.Buttons), int(Part.Input.Yaw), int(Part.Input.Pitch), unsigned(Part.Steps));
		}
	}
	for (const BlindSpot& Each : Run.BlindSpots)
	{
		Text += "blind\t" + Escaped(Each.Id) + "\t" + Escaped(Each.Detail) + "\n";
	}
	return Text + "end\n";
}

bool ReadRun(std::string_view Text, RunRecord& Run)
{
	Run = {};
	bool bHeader = false;
	for (std::size_t Lines = 0; Lines < MaxLines && !Text.empty(); ++Lines)
	{
		const std::size_t End = std::min(Text.find('\n'), Text.size());
		std::string_view Line = Text.substr(0, End);
		Text.remove_prefix(std::min(End + 1, Text.size()));
		if (!Line.empty() && Line.back() == '\r')
		{
			Line.remove_suffix(1);
		}
		Fields In(Line);
		const std::string_view Kind = In.Parts.front();
		if (!bHeader)
		{
			if (Kind != "playtest-run" || In.Raw() != "1")
			{
				return false;
			}
			bHeader = true;
			continue;
		}
		if (Kind == "end")
		{
			return true;
		}
		if (Kind == "map") { Run.Map = In.Words(); }
		else if (Kind == "build") { Run.Build = In.Words(); }
		else if (Kind == "started") { Run.StartedAt = std::int64_t(In.Number(0)); }
		else if (Kind == "seed") { Run.Seed = In.Whole(); }
		else if (Kind == "bots") { Run.Bots = int(In.Number(0, 10000)); }
		else if (Kind == "seconds") { Run.Seconds = In.Number(0, 1e9); }
		else if (Kind == "finished") { Run.bFinished = In.Number(0, 1) != 0; }
		else if (Kind == "covered") { Run.bCovered = In.Number(0, 1) != 0; }
		else if (Kind == "sources") { Run.Sources = In.Words(); }
		else if (Kind == "process") { Run.Process = In.Words(); }
		else if (Kind == "metric")
		{
			const std::string Name = In.Words();
			Run.Metrics[Name] = In.Number();
		}
		else if (Kind == "zone")
		{
			const std::uint64_t Zone = In.Whole();
			Run.ZoneMs[std::int64_t(Zone)] = In.Number(0, 1e6);
		}
		else if (Kind == "finding")
		{
			Finding& New = Run.Findings.emplace_back();
			New.Kind = ProblemFromName(In.Raw());
			New.Location = In.Place();
			New.Time = In.Number(0, 1e9);
			New.Count = int(In.Number(0, 1e9));
			New.ReplaysTried = int(In.Number(0, 1e6));
			New.ReplaysShown = int(In.Number(0, 1e6));
			New.Id = In.Words();
			New.Detail = In.Words();
			In.bGood &= New.Kind != Problem::Count;
		}
		else if (Kind == "blind")
		{
			BlindSpot& New = Run.BlindSpots.emplace_back();
			New.Id = In.Words();
			New.Detail = In.Words();
		}
		else if (Kind == "start" && !Run.Findings.empty()) { Run.Findings.back().Repro.Start = In.Place(); }
		else if (Kind == "do" && !Run.Findings.empty())
		{
			Segment& Part = Run.Findings.back().Repro.Segments.emplace_back();
			Part.Input.Move = std::uint8_t(In.Number(0, 32));
			Part.Input.Buttons = std::uint8_t(In.Number(0, 255));
			Part.Input.Yaw = std::int16_t(In.Number(-32768, 32767));
			Part.Input.Pitch = std::int16_t(In.Number(-32768, 32767));
			Part.Steps = std::uint32_t(In.Number(0, 1e7));
		}
		if (!In.bGood)
		{
			return false;
		}
	}
	return false; // Cut off before the end.
}

// ---------------------------------------------------------------- many runs

namespace
{
/** Lowest share that is still likely (95%) given this many hits, so one lucky hit does not count as "always". */
double CautiousShare(int Hits, int Tries)
{
	if (Tries <= 0)
	{
		return 0;
	}
	const double Z = 1.64, N = Tries, P = double(Hits) / N;
	return std::max(0.0, (P + Z * Z / (2 * N) - Z * std::sqrt(P * (1 - P) / N + Z * Z / (4 * N * N))) / (1 + Z * Z / N));
}

bool HasProblem(const RunRecord& Run, const std::string& Id)
{
	return std::any_of(Run.Findings.begin(), Run.Findings.end(), [&](const Finding& Each) { return Each.Id == Id; });
}

std::uint64_t HashText(std::string_view Text)
{
	std::uint64_t Hash = 0xcbf29ce484222325ull;
	for (const char Letter : Text)
	{
		Hash = (Hash ^ std::uint8_t(Letter)) * 0x100000001b3ull;
	}
	return Hash;
}
}

History::History(std::vector<RunRecord> InRuns, std::span<const std::string> Accepted) : AllRuns(std::move(InRuns)), Fine(Accepted.begin(), Accepted.end())
{
	std::stable_sort(AllRuns.begin(), AllRuns.end(), [](const RunRecord& A, const RunRecord& B) { return std::tie(A.StartedAt, A.Seed) < std::tie(B.StartedAt, B.Seed); });
	std::set<std::string, std::less<>> Used;
	for (RunRecord& Run : AllRuns)
	{
		for (Finding& Each : Run.Findings)
		{
			std::size_t Match = All.size();
			double Closest = 1e18;
			for (std::size_t I = 0; I < All.size(); ++I)
			{
				const double Gap = Distance(Origins[I].Where, Each.Location);
				if (Origins[I].Map == Run.Map && SameProblem(All[I].Latest.Kind, Origins[I].Where, Each.Kind, Each.Location) && Gap < Closest)
				{
					Match = I;
					Closest = Gap;
				}
			}
			if (Match == All.size())
			{
				KnownProblem& New = All.emplace_back();
				Origins.push_back({Run.Map, Each.Location});
				New.Id = Each.Id;
				std::uint64_t Hash = Mix(HashText(Run.Map), std::uint64_t(Each.Kind));
				if (Info(Each.Kind).MergeRadius > 0)
				{
					Hash = Mix(Hash, Mix(std::uint64_t(std::llround(Each.Location.X / 200)), Mix(std::uint64_t(std::llround(Each.Location.Y / 200)), std::uint64_t(std::llround(Each.Location.Z / 200)))));
				}
				while (New.Id.empty() || Used.contains(New.Id))
				{
					New.Id = Info(Each.Kind).Name;
					Append(New.Id, "-%06x", unsigned(Hash & 0xffffff));
					Hash = Mix(Hash, 1);
				}
				Used.insert(New.Id);
				New.FirstBuild = Run.Build;
				New.FirstSeen = Run.StartedAt;
				New.Latest = Each;
			}
			KnownProblem& Same = All[Match];
			Each.Id = Same.Id;
			// Keep the best instructions found in this build: confirmed ones first, then the shortest. Those of another build
			// may no longer work.
			const bool bKeepOld = Same.LastBuild == Run.Build && Same.Latest.ReplaysShown > 0 && (Each.ReplaysShown == 0 || Same.Latest.Repro.Steps() < Each.Repro.Steps());
			Finding Before = std::move(Same.Latest);
			Same.Latest = Each;
			if (bKeepOld)
			{
				Same.Latest.Repro = std::move(Before.Repro);
				Same.Latest.ReplaysTried = Before.ReplaysTried;
				Same.Latest.ReplaysShown = Before.ReplaysShown;
			}
			Same.LastBuild = Run.Build;
			Same.LastSeen = Run.StartedAt;
		}
	}
	for (std::size_t I = 0; I < All.size(); ++I)
	{
		KnownProblem& Each = All[I];
		Each.bAccepted = IsAccepted(Each.Id);
		const auto Newest = std::find_if(AllRuns.rbegin(), AllRuns.rend(), [&](const RunRecord& Run) { return Run.Map == Origins[I].Map; });
		for (const RunRecord& Run : AllRuns)
		{
			if (Run.Map == Newest->Map && Run.Build == Newest->Build)
			{
				++Each.RunsTotal;
				Each.RunsSeen += HasProblem(Run, Each.Id);
			}
		}
		Each.Rank = Each.RunsSeen == 0 || Each.bAccepted ? 0 : Info(Each.Latest.Kind).Severity * (0.6 + 0.4 * CautiousShare(Each.RunsSeen, Each.RunsTotal));
	}
}

const RunRecord* History::FindRun(const RunRecord& Same) const
{
	const auto Found = std::find_if(AllRuns.begin(), AllRuns.end(), [&](const RunRecord& Run) { return IsSameRun(Run, Same); });
	return Found == AllRuns.end() ? nullptr : &*Found;
}

std::vector<KnownProblem> History::Problems(std::string_view Map) const
{
	std::vector<KnownProblem> Result;
	for (std::size_t I = 0; I < All.size(); ++I)
	{
		if (Origins[I].Map == Map)
		{
			Result.push_back(All[I]);
		}
	}
	std::stable_sort(Result.begin(), Result.end(), [](const KnownProblem& A, const KnownProblem& B) { return A.Rank != B.Rank ? A.Rank > B.Rank : A.Id < B.Id; });
	return Result;
}

std::string History::PreviousBuild(std::string_view Map, std::string_view Build) const
{
	std::string Previous;
	for (const RunRecord& Run : AllRuns)
	{
		if (Run.Map == Map && Run.Build == Build)
		{
			break;
		}
		if (Run.Map == Map)
		{
			Previous = Run.Build;
		}
	}
	return Previous;
}

std::vector<BuildChange> History::Compare(std::string_view Map, std::string_view Before, std::string_view After, double MaxChance) const
{
	std::vector<const RunRecord*> Old, New;
	std::vector<double> Lengths;
	for (const RunRecord& Run : AllRuns)
	{
		if (Run.Map == Map && (Run.Build == Before || Run.Build == After))
		{
			(Run.Build == After ? New : Old).push_back(&Run);
			if (Run.Build == After) { Lengths.push_back(Run.Seconds * Run.Bots); }
		}
	}
	// A long run finds more than a short one, so only runs of similar length are compared. Crashed ones always count.
	const double Typical = Median(Lengths);
	const auto Unlike = [&](const RunRecord* Run)
	{
		const double Length = Run->Seconds * Run->Bots;
		return Run->bFinished && (Length < Typical / 2 || Length > Typical * 2);
	};
	std::erase_if(Old, Unlike);
	std::erase_if(New, Unlike);
	std::vector<BuildChange> Result;
	if (Before == After || Old.empty() || New.empty())
	{
		return Result;
	}
	const int OldRuns = int(Old.size()), NewRuns = int(New.size());

	// Three kinds of question, each corrected for how many times it is asked, and then for there being three.
	const auto Keep = [&](std::vector<BuildChange>& Changes)
	{
		std::vector<double> Chances;
		for (const BuildChange& Each : Changes) { Chances.push_back(Each.Chance); }
		AdjustForMany(Chances);
		for (std::size_t I = 0; I < Changes.size(); ++I)
		{
			Changes[I].Chance = std::min(1.0, Chances[I] * 3);
			if (Changes[I].Chance <= MaxChance)
			{
				Result.push_back(std::move(Changes[I]));
			}
		}
	};

	std::vector<BuildChange> Changes;
	for (std::size_t I = 0; I < All.size(); ++I)
	{
		if (Origins[I].Map != Map)
		{
			continue;
		}
		const std::string& Id = All[I].Id;
		const auto Count = [&](const std::vector<const RunRecord*>& Runs) { return int(std::count_if(Runs.begin(), Runs.end(), [&](const RunRecord* Run) { return HasProblem(*Run, Id); })); };
		const int WasSeen = Count(Old), IsSeen = Count(New);
		if (WasSeen + IsSeen > 0)
		{
			BuildChange& Each = Changes.emplace_back();
			Each.What = Id;
			Append(Each.Detail, "seen in %d of %d runs before and %d of %d now", WasSeen, OldRuns, IsSeen, NewRuns);
			Each.Before = double(WasSeen) / OldRuns;
			Each.After = double(IsSeen) / NewRuns;
			Each.bWorse = Each.After > Each.Before;
			Each.Chance = std::min(1.0, 2 * (Each.bWorse ? FisherMore(WasSeen, OldRuns, IsSeen, NewRuns) : FisherMore(IsSeen, NewRuns, WasSeen, OldRuns)));
		}
	}
	Keep(Changes);

	Changes.clear();
	for (const char* Name : {"frame_ms_median", "frame_ms_p95", "deaths_per_hour_under_pressure", "area_covered_m2"})
	{
		const auto Values = [&](const std::vector<const RunRecord*>& Runs)
		{
			std::vector<double> Found;
			for (const RunRecord* Run : Runs)
			{
				if (const auto Metric = Run->Metrics.find(Name); Metric != Run->Metrics.end() && Run->bFinished) { Found.push_back(Metric->second); }
			}
			return Found;
		};
		const std::vector<double> Was = Values(Old), Is = Values(New);
		if (Was.empty() || Is.empty())
		{
			continue;
		}
		BuildChange Each;
		Each.What = Name;
		Each.Before = Median(Was);
		Each.After = Median(Is);
		const bool bHigher = Each.After > Each.Before;
		Each.bWorse = bHigher != (Each.What == "area_covered_m2");
		Each.Chance = std::min(1.0, 2 * (bHigher ? RankedHigher(Was, Is) : RankedHigher(Is, Was)));
		// A difference nobody would notice is not worth reporting, however certain it is.
		if (std::max(Each.Before, Each.After) < 1.1 * std::min(Each.Before, Each.After))
		{
			Each.Chance = 1;
		}
		Append(Each.Detail, "typically %.4g before and %.4g now", Each.Before, Each.After);
		Changes.push_back(std::move(Each));
	}
	Keep(Changes);

	// Places that became slower relative to the rest of the level: a slower machine slows all of them alike and does not count.
	struct Samples { std::vector<double> Was, Is; double Spread = 0; };
	std::map<std::int64_t, Samples> Zones;
	for (const auto* Group : {&Old, &New})
	{
		for (const RunRecord* Run : *Group)
		{
			std::vector<double> Logs;
			for (const auto& [Zone, Ms] : Run->ZoneMs) { Logs.push_back(std::log(std::max(Ms, 0.01))); }
			const double Middle = Median(Logs);
			for (const auto& [Zone, Ms] : Run->ZoneMs)
			{
				(Group == &Old ? Zones[Zone].Was : Zones[Zone].Is).push_back(std::log(std::max(Ms, 0.01)) - Middle);
			}
		}
	}
	const auto Mean = [](const std::vector<double>& Values) { double Sum = 0; for (const double V : Values) { Sum += V; } return Sum / double(Values.size()); };
	std::erase_if(Zones, [](const auto& Each) { return Each.second.Was.size() < 2 || Each.second.Is.size() < 2; });
	double SquaresOfAll = 0, FreedomOfAll = 0;
	for (auto& [Zone, Each] : Zones)
	{
		double Squares = 0;
		for (const std::vector<double>* Values : {&Each.Was, &Each.Is})
		{
			const double Middle = Mean(*Values);
			for (const double V : *Values) { Squares += (V - Middle) * (V - Middle); }
		}
		const double Freedom = double(Each.Was.size() + Each.Is.size()) - 2;
		Each.Spread = Squares / Freedom;
		SquaresOfAll += Squares;
		FreedomOfAll += Freedom;
	}
	Changes.clear();
	if (FreedomOfAll >= 60) // Fewer samples cannot tell how much runs differ by chance.
	{
		for (const auto& [Zone, Each] : Zones)
		{
			const double Difference = Mean(Each.Is) - Mean(Each.Was);
			const double Variance = std::max({Each.Spread, SquaresOfAll / FreedomOfAll, 1e-6});
			const double Z = std::fabs(Difference) / std::sqrt(Variance * (1.0 / double(Each.Was.size()) + 1.0 / double(Each.Is.size())));
			const Vec3 Where = FrameStats::ZoneCentre(Zone);
			BuildChange Change;
			Append(Change.What, "frame time near (%.0f, %.0f, %.0f)", Where.X, Where.Y, Where.Z);
			Change.Before = 1;
			Change.After = std::exp(Difference);
			Append(Change.Detail, "%.2f times as long as before, compared with the rest of the level", Change.After);
			Change.bWorse = Difference > 0;
			Change.Chance = std::fabs(Difference) < std::log(1.25) ? 1 : std::min(1.0, 2 * NormalTail(Z));
			Changes.push_back(std::move(Change));
		}
	}
	Keep(Changes);
	std::stable_sort(Result.begin(), Result.end(), [](const BuildChange& A, const BuildChange& B) { return A.bWorse != B.bWorse ? A.bWorse : A.Chance < B.Chance; });
	return Result;
}

// ---------------------------------------------------------------- reports

namespace
{
std::string Quoted(std::string_view Text)
{
	std::string Result = "\"";
	for (const char Letter : Text)
	{
		if (Letter == '"' || Letter == '\\')
		{
			Result += '\\';
			Result += Letter;
		}
		else if (std::uint8_t(Letter) < 32)
		{
			Append(Result, "\\u%04x", unsigned(std::uint8_t(Letter)));
		}
		else
		{
			Result += Letter;
		}
	}
	return Result + "\"";
}

/** A number JSON accepts. */
std::string Number(double Value)
{
	std::string Result;
	Append(Result, "%.6g", std::isfinite(Value) ? Value : 0);
	return Result;
}

std::string Place(const Vec3& Where)
{
	std::string Result;
	Append(Result, "[%.0f, %.0f, %.0f]", Where.X, Where.Y, Where.Z);
	return Result;
}

const char* Yes(bool bValue) { return bValue ? "true" : "false"; }

bool IsSerious(const KnownProblem& Each, const RunRecord& Run, const ReportOptions& Options)
{
	return !Each.bAccepted && Info(Each.Latest.Kind).Severity >= Options.SeriousSeverity && HasProblem(Run, Each.Id);
}

std::string Confidence(const Finding& Each)
{
	std::string Result;
	if (Each.ReplaysShown > 0)
	{
		Append(Result, "replayed: %d of %d times", Each.ReplaysShown, Each.ReplaysTried);
	}
	else if (Each.ReplaysTried > 0)
	{
		Append(Result, "%d replays did not show it again; the steps are the original recording", Each.ReplaysTried);
	}
	else
	{
		Result = "not replayed";
	}
	return Result;
}
}

int CountSerious(const RunRecord& Run, const History& Past, const ReportOptions& Options)
{
	const std::vector<KnownProblem> Problems = Past.Problems(Run.Map);
	return int(std::count_if(Problems.begin(), Problems.end(), [&](const KnownProblem& Each) { return IsSerious(Each, Run, Options); }));
}

const char* VerdictName(Verdict Which)
{
	constexpr const char* Names[] = {"passed", "not judged", "problems", "no result", "hung", "running"};
	return Names[std::size_t(Which)];
}

int ExitCode(Verdict Which)
{
	constexpr int Codes[] = {0, 11, 10, 12, 13, 12};
	return Codes[std::size_t(Which)];
}

std::string WriteOutcome(Verdict Which, std::string_view Message, int Serious, const std::vector<std::string>& Reports)
{
	std::string Text = "{\n\t\"outcome\": " + Quoted(VerdictName(Which)) + ",\n\t\"exit_code\": " + (Which == Verdict::Running ? "null" : std::to_string(ExitCode(Which)))
		+ ",\n\t\"serious\": " + std::to_string(Serious) + ",\n\t\"message\": " + Quoted(Message) + ",\n\t\"reports\": [";
	const char* Comma = "";
	for (const std::string& Each : Reports)
	{
		Text += Comma + Quoted(Each);
		Comma = ", ";
	}
	return Text + "]\n}\n";
}

Verdict Judge(const RunRecord& Run, const History& Past, const ReportOptions& Options)
{
	if (CountSerious(Run, Past, Options) > 0)
	{
		return Verdict::Problems;
	}
	const bool bSighted = std::all_of(Run.BlindSpots.begin(), Run.BlindSpots.end(), [&](const BlindSpot& Each) { return Past.IsAccepted(Each.Id); });
	return Run.bFinished && bSighted ? Verdict::Passed : Verdict::NotJudged;
}

namespace
{
/** What not even a run that saw everything can promise. The numbers are those of the tests DeadlyPlacesStandOutFromLuck and ADifficultySpikeIsNoSteadyClimb. */
std::vector<std::string> Limits(const RunRecord& Run)
{
	std::vector<std::string> Result;
	Result.push_back("Deadly areas and difficulty spikes are only reported when bad luck cannot explain them. In simulated games about one in four real ones went unnoticed, so none reported does not mean none there. Longer runs find more.");
	if (!Run.bCovered)
	{
		Result.push_back("Some places were not tried yet, so nothing is said about which places cannot be reached. A longer run or more bots would tell.");
	}
	if (Run.Seconds < 600)
	{
		Result.push_back("Memory leaks need a run of ten minutes or more to show.");
	}
	return Result;
}
}

std::string WriteJson(const RunRecord& Run, const History& Past, const ReportOptions& Options)
{
	std::string Text = "{\n\t\"map\": " + Quoted(Run.Map) + ",\n\t\"build\": " + Quoted(Run.Build) + ",\n\t\"verdict\": " + Quoted(VerdictName(Judge(Run, Past, Options)));
	Append(Text, ",\n\t\"seed\": %llu,\n\t\"started\": %lld,\n\t\"bots\": %d,\n\t\"minutes\": %.1f,\n\t\"finished\": %s,\n\t\"fully_explored\": %s,\n\t\"serious\": %d,\n\t\"not_judged\": [",
		(unsigned long long)Run.Seed, (long long)Run.StartedAt, Run.Bots, Run.Seconds / 60, Yes(Run.bFinished), Yes(Run.bCovered), CountSerious(Run, Past, Options));
	const char* Comma = "";
	for (const BlindSpot& Each : Run.BlindSpots)
	{
		Text += std::string(Comma) + "\n\t\t{\"id\": " + Quoted(Each.Id) + ", \"accepted\": " + Yes(Past.IsAccepted(Each.Id)) + ", \"detail\": " + Quoted(Each.Detail) + "}";
		Comma = ",";
	}
	Text += "],\n\t\"limits\": [";
	Comma = "";
	for (const std::string& Each : Limits(Run))
	{
		Text += std::string(Comma) + "\n\t\t" + Quoted(Each);
		Comma = ",";
	}
	Text += "],\n\t\"read_from_game\": " + Quoted(Run.Sources) + ",\n\t\"metrics\": {";
	Comma = "";
	for (const auto& [Name, Value] : Run.Metrics)
	{
		Text += Comma + Quoted(Name) + ": " + Number(Value);
		Comma = ", ";
	}
	Text += "},\n\t\"problems\": [";
	Comma = "";
	for (const KnownProblem& Each : Past.Problems(Run.Map))
	{
		const Finding& Latest = Each.Latest;
		Text += std::string(Comma) + "\n\t\t{\"id\": " + Quoted(Each.Id) + ", \"kind\": " + Quoted(Info(Latest.Kind).Name);
		Append(Text, ", \"rank\": %.1f, \"serious\": %s, \"in_this_run\": %s, \"accepted\": %s, \"location\": ", Each.Rank, Yes(IsSerious(Each, Run, Options)), Yes(HasProblem(Run, Each.Id)), Yes(Each.bAccepted));
		Text += Place(Latest.Location) + ",\n\t\t \"meaning\": " + Quoted(Info(Latest.Kind).Meaning) + ", \"detail\": " + Quoted(Latest.Detail);
		Append(Text, ",\n\t\t \"runs_seen\": %d, \"runs_of_latest_build\": %d", Each.RunsSeen, Each.RunsTotal);
		Text += ", \"first_build\": " + Quoted(Each.FirstBuild) + ", \"last_build\": " + Quoted(Each.LastBuild);
		Append(Text, ", \"first_seen\": %lld, \"last_seen\": %lld,\n\t\t \"replays_tried\": %d, \"replays_shown\": %d, \"start\": ", (long long)Each.FirstSeen, (long long)Each.LastSeen, Latest.ReplaysTried, Latest.ReplaysShown);
		Text += Place(Latest.Repro.Start) + ", \"steps\": [";
		const char* Between = "";
		for (const Segment& Part : Latest.Repro.Segments)
		{
			Append(Text, "%s{\"seconds\": %.2f, \"move\": %s, \"move_yaw\": %.4g, \"look_yaw\": %.4g, \"look_pitch\": %.4g, \"jump\": %s, \"crouch\": %s, \"sprint\": %s, \"fire\": %s, \"interact\": %s, \"reload\": %s}", Between, Part.Steps * Options.StepSeconds,
				Yes(Part.Input.Move != 0), Part.Input.Move ? Part.Input.MoveYaw() : 0.0, Part.Input.YawDegrees(), Part.Input.PitchDegrees(), Yes(Part.Input.Buttons & ButtonJump), Yes(Part.Input.Buttons & ButtonCrouch),
				Yes(Part.Input.Buttons & ButtonSprint), Yes(Part.Input.Buttons & ButtonFire), Yes(Part.Input.Buttons & ButtonInteract), Yes(Part.Input.Buttons & ButtonReload));
			Between = ", ";
		}
		Text += "],\n\t\t \"instructions\": " + Quoted(Describe(Latest.Repro, Options.StepSeconds)) + "}";
		Comma = ",";
	}
	const std::string Previous = Past.PreviousBuild(Run.Map, Run.Build);
	Text += "\n\t],\n\t\"compared_with_build\": " + Quoted(Previous) + ",\n\t\"changes\": [";
	Comma = "";
	for (const BuildChange& Each : Past.Compare(Run.Map, Previous, Run.Build))
	{
		Text += std::string(Comma) + "\n\t\t{\"what\": " + Quoted(Each.What) + ", \"worse\": " + Yes(Each.bWorse) + ", \"before\": " + Number(Each.Before) + ", \"after\": " + Number(Each.After) + ", \"chance_of_luck\": " + Number(Each.Chance) + ", \"detail\": " + Quoted(Each.Detail) + "}";
		Comma = ",";
	}
	return Text + "\n\t]\n}\n";
}

std::string WriteMarkdown(const RunRecord& Run, const History& Past, const ReportOptions& Options)
{
	constexpr std::size_t MaxSteps = 12;
	std::string Text = "# Playtest of " + Run.Map + ", build " + Run.Build + "\n\n";
	Append(Text, "%d bots, %.0f minutes, seed %llu. %s. ", Run.Bots, Run.Seconds / 60, (unsigned long long)Run.Seed, Run.bFinished ? "Finished" : "**The game stopped before the run finished**");
	Append(Text, "%.0f square metres covered; %s.\n\n", Run.Metrics.contains("area_covered_m2") ? Run.Metrics.at("area_covered_m2") : 0.0, Run.bCovered ? "every place that looked reachable was tried" : "some places were not tried yet, so unreachable places are not judged");
	const Verdict Result = Judge(Run, Past, Options);
	const int Serious = CountSerious(Run, Past, Options);
	if (Result == Verdict::Problems)
	{
		Append(Text, "**%d serious problem%s in this run.**\n", Serious, Serious == 1 ? "" : "s");
	}
	else
	{
		Text += Result == Verdict::Passed ? "**Passed: no serious problems.**\n" : "**Nothing serious was found, but this run was in no position to tell.**\n";
	}
	if (!Run.Sources.empty())
	{
		Text += "\nWhat the bots read from the game: " + Run.Sources + "\n";
	}
	if (!Run.BlindSpots.empty())
	{
		Text += "\n## Not judged\n\nThe run could not see the following. That nothing is reported about it means nothing.\n\n";
		for (const BlindSpot& Each : Run.BlindSpots)
		{
			Text += "- **" + Each.Id + "**" + (Past.IsAccepted(Each.Id) ? " (accepted)" : "") + ": " + Each.Detail + "\n";
		}
	}

	std::string Gone, Accepted;
	int Position = 0;
	for (const KnownProblem& Each : Past.Problems(Run.Map))
	{
		if (Each.bAccepted || Each.RunsSeen == 0)
		{
			std::string& List = Each.bAccepted ? Accepted : Gone;
			List += "- " + Each.Id + " at " + Place(Each.Latest.Location) + ", last seen in build " + Each.LastBuild + "\n";
			continue;
		}
		const Finding& Latest = Each.Latest;
		Append(Text, "\n## %d. ", ++Position);
		Text += Each.Id + (IsSerious(Each, Run, Options) ? " (serious)" : "") + (HasProblem(Run, Each.Id) ? "" : " (not in this run)") + "\n\n";
		Text += std::string(Info(Latest.Kind).Meaning) + " " + Latest.Detail + "\n\n- Where: " + Place(Latest.Location);
		Append(Text, "\n- Seen in %d of %d runs of this build; first in build ", Each.RunsSeen, Each.RunsTotal);
		Text += Each.FirstBuild + "\n- Reproduce (" + Confidence(Latest) + "): ";
		Reproduction Shown = Latest.Repro;
		if (Shown.Segments.size() > MaxSteps)
		{
			Text += "the report's JSON file has all " + std::to_string(Shown.Segments.size()) + " steps; the last ones are: ";
			Shown.Segments.erase(Shown.Segments.begin(), Shown.Segments.end() - std::ptrdiff_t(MaxSteps));
		}
		Text += Describe(Shown, Options.StepSeconds) + "\n";
	}

	const std::string Previous = Past.PreviousBuild(Run.Map, Run.Build);
	const std::vector<BuildChange> Changes = Past.Compare(Run.Map, Previous, Run.Build);
	if (!Previous.empty())
	{
		Text += "\n## Changes since build " + Previous + "\n\n";
		for (const BuildChange& Each : Changes)
		{
			Text += std::string("- ") + (Each.bWorse ? "Worse: " : "Better: ") + Each.What + ", " + Each.Detail;
			Append(Text, " (%.2g%% likely to be luck)\n", Each.Chance * 100);
		}
		if (Changes.empty())
		{
			Text += "Nothing that luck could not explain. More runs per build make this comparison sharper.\n";
		}
	}
	if (!Gone.empty()) { Text += "\n## No longer seen\n\n" + Gone; }
	if (!Accepted.empty()) { Text += "\n## Accepted as intended\n\n" + Accepted; }
	Text += "\n## How far to trust this\n\n";
	for (const std::string& Each : Limits(Run)) { Text += "- " + Each + "\n"; }
	return Text;
}
}
