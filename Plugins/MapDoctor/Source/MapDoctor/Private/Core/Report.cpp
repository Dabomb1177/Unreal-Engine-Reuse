#include "Core/Examiner.h"

#include <set>

namespace reuse::mapdoctor
{
namespace
{
const char* const CauseNames[] = {"navmesh-agent-mismatch", "passage-too-narrow", "ceiling-too-low", "stair-step-too-high", "ledge-too-high",
	"slope-too-steep", "collision-fills-opening", "invisible-wall", "obstacle-ignored-by-navmesh", "navmesh-without-floor", "stairs-navmesh-broken",
	"stairs-navmesh-pinched", "navmesh-gap", "navmesh-island", "one-way-trap", "spawn-embedded", "spawn-off-navmesh", "spawn-in-view", "choke-point",
	"path-hugs-wall", "unexplained-stop"};
static_assert(sizeof(CauseNames) / sizeof(CauseNames[0]) == static_cast<std::size_t>(Cause::Count));
const char* const SeverityNames[] = {"minor", "major", "critical"};
const char* const OutcomeNames[] = {"arrived", "stuck", "timed-out", "no-path"};

/** Writes JSON with two spaces per level. Values that JSON cannot hold become null. */
class JsonWriter
{
public:
	std::string Text;

	void Key(const char* Name)
	{
		Separate();
		String(Name);
		Text += ": ";
		bAfterKey = true;
	}
	void Open(char Bracket)
	{
		Separate();
		Text += Bracket;
		++Depth;
		bFirst = true;
	}
	void Close(char Bracket)
	{
		--Depth;
		if (!bFirst)
		{
			NewLine();
		}
		Text += Bracket;
		bFirst = false;
	}
	void Value(const std::string& One)
	{
		Separate();
		String(One);
	}
	void Value(const char* One) { Value(std::string(One)); }
	void Value(bool bOne) { Raw(bOne ? "true" : "false"); }
	void Value(int One) { Raw(std::to_string(One)); }
	void Value(double One) { Raw(Number(One)); }
	void Value(const Vec& One) { Raw("[" + Number(One.X) + ", " + Number(One.Y) + ", " + Number(One.Z) + "]"); }
	template <class T> void Field(const char* Name, const T& One)
	{
		Key(Name);
		Value(One);
	}

private:
	static std::string Number(double One)
	{
		if (!std::isfinite(One))
		{
			return "null";
		}
		std::string Digits = Format("%.3f", One);
		Digits.erase(Digits.find_last_not_of('0') + 1);
		Digits.erase(Digits.find_last_not_of('.') + 1);
		return Digits == "-0" ? "0" : Digits;
	}
	void Raw(const std::string& One)
	{
		Separate();
		Text += One;
	}
	void NewLine()
	{
		Text += '\n';
		Text.append(static_cast<std::size_t>(Depth) * 2, ' ');
	}
	void Separate()
	{
		if (bAfterKey)
		{
			bAfterKey = false;
			return;
		}
		if (Depth > 0)
		{
			Text += bFirst ? "" : ",";
			NewLine();
		}
		bFirst = false;
	}
	void String(const std::string& One)
	{
		Text += '"';
		for (const char C : One)
		{
			if (C == '"' || C == '\\')
			{
				Text += '\\';
				Text += C;
			}
			else if (static_cast<unsigned char>(C) < 0x20)
			{
				Text += Format("\\u%04x", static_cast<unsigned>(C));
			}
			else
			{
				Text += C;
			}
		}
		Text += '"';
	}

	int Depth = 0;
	bool bFirst = true, bAfterKey = false;
};

void WriteFinding(JsonWriter& Out, const Finding& One)
{
	Out.Open('{');
	Out.Field("id", One.Id);
	Out.Field("cause", ToText(One.Why));
	Out.Field("severity", ToText(One.Level));
	Out.Field("status", One.Status == Change::New ? "new" : "unchanged");
	Out.Field("whole_map", One.bWholeMap);
	if (!One.bWholeMap)
	{
		Out.Field("position", One.Position);
		Out.Field("bounds_min", One.Low);
		Out.Field("bounds_max", One.High);
	}
	Out.Field("object", One.Object);
	if (!One.Unit.empty())
	{
		Out.Field("measured", One.Measured);
		if (One.Required > 0)
		{
			Out.Field("required", One.Required);
		}
		Out.Field("unit", One.Unit);
	}
	Out.Field("route_share", One.RouteShare);
	Out.Field("walkers_stuck", One.WalkersStuck);
	Out.Key("evidence");
	Out.Open('[');
	for (const std::string& Line : One.Evidence)
	{
		Out.Value(Line);
	}
	Out.Close(']');
	Out.Field("fix", One.Fix);
	Out.Close('}');
}

/** Object names come from the project, so keep them from breaking a line or a table. */
std::string OneLine(std::string Text)
{
	for (char& C : Text)
	{
		C = C == '\n' || C == '\r' || C == '|' ? ' ' : C;
	}
	return Text;
}
}

const char* ToText(Cause Value)
{
	return Value < Cause::Count ? CauseNames[static_cast<std::size_t>(Value)] : "unknown";
}

const char* ToText(Severity Value)
{
	return Value <= Severity::Critical ? SeverityNames[static_cast<std::size_t>(Value)] : "unknown";
}

void Arrange(std::vector<Finding>& Findings)
{
	std::stable_sort(Findings.begin(), Findings.end(), [](const Finding& A, const Finding& B) {
		if (A.Level != B.Level) { return A.Level > B.Level; }
		if (A.RouteShare != B.RouteShare) { return A.RouteShare > B.RouteShare; }
		if (A.WalkersStuck != B.WalkersStuck) { return A.WalkersStuck > B.WalkersStuck; }
		if (A.Why != B.Why) { return A.Why < B.Why; }
		if (A.Position.X != B.Position.X) { return A.Position.X < B.Position.X; }
		return A.Position.Y < B.Position.Y;
	});
	std::set<std::string> Used;
	for (Finding& One : Findings)
	{
		const std::string Name = One.bWholeMap ? std::string(ToText(One.Why)) : Format("%s@%.0f,%.0f,%.0f", ToText(One.Why),
			std::floor(One.Position.X / 100 + 0.5) + 0.0, std::floor(One.Position.Y / 100 + 0.5) + 0.0, std::floor(One.Position.Z / 100 + 0.5) + 0.0);
		One.Id = Name;
		for (int Copy = 2; !Used.insert(One.Id).second; ++Copy)
		{
			One.Id = Format("%s-%d", Name.c_str(), Copy);
		}
	}
}

std::vector<KnownFinding> Compare(Survey& Now, const std::vector<KnownFinding>& Before)
{
	struct Match
	{
		double Away;
		std::size_t New, Old;
	};
	constexpr double SamePlace = 200;
	std::vector<Match> Matches;
	for (std::size_t N = 0; N < Now.Findings.size(); ++N)
	{
		const Finding& One = Now.Findings[N];
		for (std::size_t O = 0; O < Before.size(); ++O)
		{
			if (Before[O].Cause != ToText(One.Why) || Before[O].bWholeMap != One.bWholeMap)
			{
				continue;
			}
			const double Away = One.bWholeMap ? 0 : Distance(One.Position, Before[O].Position);
			if (Away <= SamePlace) // false for NaN
			{
				Matches.push_back({Away, N, O});
			}
		}
	}
	std::sort(Matches.begin(), Matches.end(), [](const Match& A, const Match& B) {
		if (A.Away != B.Away) { return A.Away < B.Away; }
		return A.New != B.New ? A.New < B.New : A.Old < B.Old;
	});
	std::vector<std::uint8_t> bOldUsed(Before.size(), 0);
	std::set<std::string> Used;
	for (Finding& One : Now.Findings)
	{
		One.Status = Change::New;
	}
	for (const Match& One : Matches)
	{
		Finding& Found = Now.Findings[One.New];
		if (Found.Status == Change::New && !bOldUsed[One.Old] && Used.insert(Before[One.Old].Id).second)
		{
			Found.Status = Change::Unchanged;
			Found.Id = Before[One.Old].Id;
			bOldUsed[One.Old] = 1;
		}
	}
	for (Finding& One : Now.Findings)
	{
		if (One.Status == Change::New)
		{
			const std::string Name = One.Id;
			for (int Copy = 2; !Used.insert(One.Id).second; ++Copy)
			{
				One.Id = Format("%s-%d", Name.c_str(), Copy);
			}
		}
	}
	std::vector<KnownFinding> Fixed;
	for (std::size_t O = 0; O < Before.size(); ++O)
	{
		if (!bOldUsed[O])
		{
			Fixed.push_back(Before[O]);
		}
	}
	return Fixed;
}

bool Passes(const Survey& Result, const Gate& Rule)
{
	return Result.bComplete && !Result.bPartial && std::none_of(Result.Findings.begin(), Result.Findings.end(), [&Rule](const Finding& One) {
		return One.Level >= Rule.FailAt && !(Rule.bHasBaseline && One.Status == Change::Unchanged);
	});
}

std::string ToJson(const Survey& Result, const ReportInfo& Info)
{
	JsonWriter Out;
	Out.Open('{');
	Out.Field("format", 1);
	Out.Field("map", Info.Map);
	Out.Field("date", Info.Date);
	Out.Field("complete", Result.bComplete && !Result.bPartial);
	Out.Field("passed", Passes(Result, Info.Rule));
	Out.Field("compared_with_baseline", Info.Rule.bHasBaseline);
	Out.Field("fails_at", ToText(Info.Rule.FailAt));
	Out.Key("notes");
	Out.Open('[');
	for (const std::string& Note : Result.Notes)
	{
		Out.Value(Note);
	}
	Out.Close(']');
	Out.Key("character");
	Out.Open('{');
	Out.Field("class", Info.CharacterName);
	Out.Field("radius", Result.Character.Radius);
	Out.Field("height", Result.Character.Height);
	Out.Field("step_height", Result.Character.StepHeight);
	Out.Field("max_slope", Result.Character.MaxSlopeDegrees);
	Out.Field("speed", Result.Character.Speed);
	Out.Close('}');
	Out.Field("samples", static_cast<int>(Result.Samples));
	Out.Field("navmesh_square_metres", Result.NavmeshSquareMetres);
	Out.Key("findings");
	Out.Open('[');
	for (const Finding& One : Result.Findings)
	{
		WriteFinding(Out, One);
	}
	Out.Close(']');
	Out.Key("fixed");
	Out.Open('[');
	for (const KnownFinding& One : Info.Fixed)
	{
		Out.Open('{');
		Out.Field("id", One.Id);
		Out.Field("cause", One.Cause);
		Out.Field("position", One.Position);
		Out.Close('}');
	}
	Out.Close(']');
	Out.Key("passages");
	Out.Open('[');
	for (const Passage& One : Result.Passages)
	{
		Out.Open('{');
		Out.Field("position", One.Position);
		Out.Field("width", One.Width);
		Out.Field("characters_per_second", One.CharactersPerSecond);
		Out.Field("route_share", One.RouteShare);
		Out.Field("only_way", One.bOnlyWay);
		Out.Close('}');
	}
	Out.Close(']');
	Out.Key("walkers");
	Out.Open('[');
	for (const WalkerResult& One : Info.Walkers)
	{
		Out.Open('{');
		const bool bKnown = One.Route >= 0 && static_cast<std::size_t>(One.Route) < Result.Routes.size();
		if (bKnown)
		{
			Out.Field("from", Result.Routes[static_cast<std::size_t>(One.Route)].From);
			Out.Field("to", Result.Routes[static_cast<std::size_t>(One.Route)].To);
		}
		Out.Field("result", OutcomeNames[std::min<std::size_t>(static_cast<std::size_t>(One.Result), 3)]);
		Out.Field("position", One.Position);
		Out.Field("seconds", One.Time);
		Out.Field("touching", One.Touching);
		Out.Close('}');
	}
	Out.Close(']');
	Out.Close('}');
	return Out.Text + "\n";
}

std::string ToMarkdown(const Survey& Result, const ReportInfo& Info)
{
	const auto New = std::count_if(Result.Findings.begin(), Result.Findings.end(), [](const Finding& One) { return One.Status == Change::New; });
	const auto Arrived = std::count_if(Info.Walkers.begin(), Info.Walkers.end(), [](const WalkerResult& One) { return One.Result == Outcome::Arrived; });
	std::string Text = "# " + OneLine(Info.Map) + ": " + (Passes(Result, Info.Rule) ? "passed" : "failed") + "\n\n";
	Text += Format("%d findings", static_cast<int>(Result.Findings.size()));
	if (Info.Rule.bHasBaseline)
	{
		Text += Format(": %d new, %d unchanged, %d fixed since the baseline", static_cast<int>(New), static_cast<int>(Result.Findings.size()) - static_cast<int>(New),
			static_cast<int>(Info.Fixed.size()));
	}
	Text += Format(". %d of %d walkers arrived. ", static_cast<int>(Arrived), static_cast<int>(Info.Walkers.size()));
	Text += Info.Rule.bHasBaseline ? Format("The map fails on new findings that are %s or worse.\n", ToText(Info.Rule.FailAt))
								   : Format("The map fails on findings that are %s or worse.\n", ToText(Info.Rule.FailAt));
	Text += Result.bPartial ? "\n**Only a part of the map was examined.**\n" : "";
	for (const std::string& Note : Result.Notes)
	{
		Text += "\n> " + OneLine(Note) + "\n";
	}
	for (const Finding& One : Result.Findings)
	{
		Text += Format("\n## %s: ", ToText(One.Level)) + OneLine(One.Id) + "\n\n";
		if (!One.bWholeMap)
		{
			Text += Format("At X=%.0f Y=%.0f Z=%.0f. ", One.Position.X, One.Position.Y, One.Position.Z);
		}
		Text += One.Object.empty() ? "" : "Object: " + OneLine(One.Object) + ". ";
		Text += Info.Rule.bHasBaseline ? (One.Status == Change::New ? "New.\n\n" : "Unchanged.\n\n") : "\n\n";
		for (const std::string& Line : One.Evidence)
		{
			Text += "- " + OneLine(Line) + "\n";
		}
		Text += "- **Fix:** " + OneLine(One.Fix) + "\n";
	}
	if (!Info.Fixed.empty())
	{
		Text += "\n## Fixed\n\n";
		for (const KnownFinding& One : Info.Fixed)
		{
			Text += "- " + OneLine(One.Id) + "\n";
		}
	}
	return Text;
}
}
