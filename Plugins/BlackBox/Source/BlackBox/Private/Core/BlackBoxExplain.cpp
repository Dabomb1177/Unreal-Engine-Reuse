#include "Core/BlackBoxAnswers.h"

#include <algorithm>
#include <cmath>
#include <deque>

namespace reuse::blackbox
{
namespace
{
constexpr std::size_t MaxSamples = 2000;
constexpr double GoodFit = 0.9;

struct ScoredOption
{
	std::string Label;
	Value Score;
};

/** Several options may share a name, such as one "cover" for each cover point. The second is "cover#2". */
std::vector<ScoredOption> LabelOptions(const Row& At)
{
	std::vector<ScoredOption> Result;
	std::map<std::string_view, int> Seen;
	for (std::uint32_t O = 0; O < At.Event->Options; ++O)
	{
		const OptionRead& Choice = At.Choice(O);
		const int Number = ++Seen[Choice.Name];
		Result.push_back({std::string(Choice.Name) + (Number > 1 ? "#" + std::to_string(Number) : ""), Choice.Score});
	}
	return Result;
}

struct Sample
{
	TimeUs Distance; // in time from the decision in question
	EventId Id;
	TimeUs Time;
	std::string_view Choice;
	std::vector<Value> Inputs;
	std::vector<ScoredOption> Options;
};

bool Closer(const Sample& A, const Sample& B)
{
	return A.Distance != B.Distance ? A.Distance < B.Distance : A.Id < B.Id;
}

void KeepClosest(std::vector<Sample>& Samples)
{
	std::sort(Samples.begin(), Samples.end(), Closer);
	if (Samples.size() > MaxSamples)
	{
		Samples.erase(Samples.begin() + MaxSamples, Samples.end());
	}
}

/**
 * Learns how the lead of one option over another depends on the inputs, from recorded decisions alone. It
 * fits a plane through the decisions most like the point asked about, so it also follows scores that are
 * not linear, as long as they are smooth.
 */
class LeadModel
{
public:
	/** Inputs that never change have no spread and are left out. */
	struct Input
	{
		std::size_t Field;
		double Spread; // standard deviation
		double Least, Most;
	};
	std::vector<Input> Inputs;

	struct Estimate
	{
		bool bUsable = false;
		double Lead = 0;
		double Slope = 0; // of the lead, for the input asked about
		double Fit = 0;   // R squared
	};

	explicit LeadModel(const std::vector<Sample>& InSamples) : Samples(InSamples) {}

	Estimate At(const std::vector<double>& Point, const std::string& A, const std::string& B, std::size_t Asked) const;

private:
	const std::vector<Sample>& Samples;
};

LeadModel::Estimate LeadModel::At(const std::vector<double>& Point, const std::string& A, const std::string& B, std::size_t Asked) const
{
	struct Near
	{
		double Distance;
		std::size_t Number;
		double Lead;
	};
	std::vector<Near> Rows;
	for (std::size_t S = 0; S < Samples.size(); ++S)
	{
		Value ScoreA, ScoreB;
		for (const ScoredOption& O : Samples[S].Options)
		{
			ScoreA = O.Label == A ? O.Score : ScoreA;
			ScoreB = O.Label == B ? O.Score : ScoreB;
		}
		double Distance = 0;
		bool bComplete = ScoreA.Type == Kind::Float && ScoreB.Type == Kind::Float;
		for (std::size_t I = 0; I < Inputs.size() && bComplete; ++I)
		{
			const Value& V = Samples[S].Inputs[Inputs[I].Field];
			bComplete = V.Type != Kind::None;
			const double Z = bComplete ? (AsNumber(V) - Point[I]) / Inputs[I].Spread : 0;
			Distance += Z * Z;
		}
		if (bComplete)
		{
			Rows.push_back({Distance, S, ScoreA.Float - ScoreB.Float});
		}
	}
	const std::size_t Size = Inputs.size() + 1;
	Estimate Result;
	if (Rows.size() < 2 * Size + 2)
	{
		return Result;
	}
	std::sort(Rows.begin(), Rows.end(), [](const Near& X, const Near& Y)
	{
		return X.Distance != Y.Distance ? X.Distance < Y.Distance : X.Number < Y.Number;
	});
	Rows.resize(std::min(Rows.size(), std::max<std::size_t>(40, 8 * Size)));
	const double Count = double(Rows.size());

	// Least squares by the normal equations, with the inverse beside them. Column 0 is the constant.
	std::vector<std::vector<double>> M(Size, std::vector<double>(2 * Size, 0.0));
	std::vector<double> Target(Size, 0.0), X(Size, 1.0);
	const auto Load = [&](const Near& R)
	{
		for (std::size_t I = 0; I < Inputs.size(); ++I)
		{
			X[I + 1] = (AsNumber(Samples[R.Number].Inputs[Inputs[I].Field]) - Point[I]) / Inputs[I].Spread;
		}
	};
	double Mean = 0;
	for (const Near& R : Rows)
	{
		Load(R);
		Mean += R.Lead;
		for (std::size_t I = 0; I < Size; ++I)
		{
			for (std::size_t J = 0; J < Size; ++J)
			{
				M[I][J] += X[I] * X[J];
			}
			Target[I] += X[I] * R.Lead;
		}
	}
	Mean /= Count;
	for (std::size_t I = 0; I < Size; ++I)
	{
		M[I][Size + I] = 1;
		M[I][I] += I ? 1e-9 * Count : 0; // keeps inputs that move together solvable
	}
	for (std::size_t P = 0; P < Size; ++P)
	{
		const double Pivot = M[P][P];
		if (!(Pivot > 1e-12 * Count))
		{
			return Result;
		}
		for (double& V : M[P])
		{
			V /= Pivot;
		}
		for (std::size_t I = 0; I < Size; ++I)
		{
			const double Factor = M[I][P];
			for (std::size_t J = 0; I != P && J < 2 * Size; ++J)
			{
				M[I][J] -= Factor * M[P][J];
			}
		}
	}
	std::vector<double> Solution(Size, 0.0);
	for (std::size_t I = 0; I < Size; ++I)
	{
		for (std::size_t J = 0; J < Size; ++J)
		{
			Solution[I] += M[I][Size + J] * Target[J];
		}
	}
	double Wrong = 0, Total = 0;
	for (const Near& R : Rows)
	{
		Load(R);
		double Guess = 0;
		for (std::size_t I = 0; I < Size; ++I)
		{
			Guess += Solution[I] * X[I];
		}
		Wrong += (R.Lead - Guess) * (R.Lead - Guess);
		Total += (R.Lead - Mean) * (R.Lead - Mean);
	}
	Result.Fit = Total > 0 ? 1 - Wrong / Total : 1;
	Result.Lead = Solution[0];
	Result.Slope = Solution[Asked + 1] / Inputs[Asked].Spread;
	// An input that cannot be told apart from the others has no slope of its own.
	const bool bClear = M[Asked + 1][Size + Asked + 1] * Count < 1e6;
	Result.bUsable = bClear && Result.Fit >= GoodFit;
	return Result;
}

struct Flip
{
	std::size_t Field = 0;
	double Now = 0;
	double Then = 0;
	double Effort = 0; // the change, in standard deviations of the input
	std::string Becomes;
	double Fit = -1; // below 0: exact, from the weights the game recorded
};
}

void Answerer::Explain(const FoundEvent& Of)
{
	if (!Of)
	{
		return;
	}
	const Row At = Of.Get();
	const EventRead& Event = *At.Event;
	const Schema& Type = From.Types[Event.Type];
	if (!Type.bDecision)
	{
		Scan.Fail("a '" + Type.Name + "' event is not a decision", Asked.Of.At, "trace shows what caused it");
		return;
	}
	Out.Key("decision");
	Scan.WriteEvent(Out, At);
	Out.Close('}');

	// Other decisions of this type show what is usual and how the scores come about.
	Plan Same;
	Same.Selected.assign(From.Types.size(), 0);
	Same.Selected[Event.Type] = 1;
	Same.From = From.First;
	Same.To = From.Last;
	std::vector<Sample> Samples;
	std::map<std::string_view, std::uint64_t> Usual;
	Scan.Visit(Same, [&](const Row& Other)
	{
		const EventRead& E = *Other.Event;
		Sample& New = Samples.emplace_back();
		New.Distance = E.Time < Event.Time ? Event.Time - E.Time : E.Time - Event.Time;
		New.Id = E.Id;
		New.Time = E.Time;
		New.Choice = E.Chosen >= 0 ? Other.Choice(std::size_t(E.Chosen)).Name : std::string_view();
		for (std::size_t F = 0; F < Type.Fields.size(); ++F)
		{
			New.Inputs.push_back(Other.Field(F));
		}
		New.Options = LabelOptions(Other);
		Usual[New.Choice] += std::uint64_t(1) << E.Shift;
		if (Samples.size() >= 4 * MaxSamples)
		{
			KeepClosest(Samples);
		}
		return true;
	});
	KeepClosest(Samples);
	Out.Key("usual_choices").Open('{');
	for (const auto& [Name, Count] : Usual)
	{
		Out.Key(Name.empty() ? "(nothing)" : Name).Number(Count);
	}
	Out.Close('}');
	if (Event.Chosen < 0)
	{
		Out.Key("note").String("nothing was chosen");
		return;
	}

	const std::vector<ScoredOption> Options = LabelOptions(At);
	const std::size_t Chosen = std::size_t(Event.Chosen);
	const Value Score = Options[Chosen].Score;
	std::vector<std::size_t> Others; // that had a score, best first
	for (std::size_t O = 0; O < Options.size(); ++O)
	{
		if (O != Chosen && Options[O].Score.Type == Kind::Float)
		{
			Others.push_back(O);
		}
	}
	std::stable_sort(Others.begin(), Others.end(), [&](std::size_t A, std::size_t B) { return Options[A].Score.Float > Options[B].Score.Float; });
	if (Others.empty() || Score.Type != Kind::Float)
	{
		Out.Key("note").String(Others.empty() ? "there was no other option with a score" : "the choice has no score");
		return;
	}
	const double Margin = Score.Float - Options[Others[0]].Score.Float;
	Out.Key("runner_up").String(Options[Others[0]].Label).Key("margin").Number(Margin);

	LeadModel Model(Samples);
	std::vector<double> Spread(Type.Fields.size(), 0.0), Here;
	for (std::size_t F = 0; F < Type.Fields.size(); ++F)
	{
		const Kind K = Type.Fields[F].Type;
		if ((K != Kind::Int && K != Kind::Float && K != Kind::Bool) || At.Field(F).Type == Kind::None)
		{
			continue;
		}
		double Mean = 0, Variance = 0, Count = 0, Least = AsNumber(At.Field(F)), Most = Least;
		for (const Sample& S : Samples)
		{
			if (S.Inputs[F].Type != Kind::None)
			{
				const double V = AsNumber(S.Inputs[F]);
				Mean += V;
				Count += 1;
				Least = std::min(Least, V);
				Most = std::max(Most, V);
			}
		}
		Mean /= Count;
		for (const Sample& S : Samples)
		{
			const double Off = S.Inputs[F].Type != Kind::None ? AsNumber(S.Inputs[F]) - Mean : 0;
			Variance += Off * Off / Count;
		}
		Spread[F] = std::sqrt(Variance);
		if (Spread[F] > 0)
		{
			Model.Inputs.push_back({F, Spread[F], Least, Most});
			Here.push_back(AsNumber(At.Field(F)));
		}
	}

	if (Margin < 0)
	{
		Out.Key("note").String("the choice did not have the best score");
	}
	else if (Margin == 0)
	{
		Out.Key("note").String("the choice was tied with the runner-up");
	}
	std::vector<Flip> Flips;
	const auto Consider = [&](std::optional<Flip>& Best, const Flip& New)
	{
		if (!Best || std::fabs(New.Then - New.Now) < std::fabs(Best->Then - Best->Now))
		{
			Best = New;
		}
	};
	for (std::size_t F = 0; F < Type.Fields.size() && Margin > 0; ++F)
	{
		const auto Known = std::find_if(Model.Inputs.begin(), Model.Inputs.end(), [&](const LeadModel::Input& I) { return I.Field == F; });
		const std::size_t Number = std::size_t(Known - Model.Inputs.begin());
		const bool bBool = Type.Fields[F].Type == Kind::Bool;
		const Value& Input = At.Field(F);
		if (!IsNumber(Input) && Input.Type != Kind::Bool)
		{
			continue;
		}
		const double Now = AsNumber(Input);
		std::optional<Flip> Best;
		bool bExact = false;
		for (const std::size_t O : Others)
		{
			const OptionRead &Mine = At.Choice(Chosen), &Theirs = At.Choice(O);
			if (!Mine.Weights || !Theirs.Weights)
			{
				continue;
			}
			const Value &A = At.Chunk->Weights[Mine.FirstWeight + F], &B = At.Chunk->Weights[Theirs.FirstWeight + F];
			const double Slope = AsNumber(A) - AsNumber(B), Lead = Score.Float - Options[O].Score.Float;
			bExact = true;
			if (bBool && Lead + Slope * (1 - 2 * Now) < 0)
			{
				Consider(Best, {F, Now, 1 - Now, 0, Options[O].Label, -1});
			}
			else if (!bBool && Slope != 0)
			{
				Consider(Best, {F, Now, Now - Lead / Slope, 0, Options[O].Label, -1});
			}
		}
		for (std::size_t Try = 0; Try < std::min<std::size_t>(3, Others.size()) && !bExact && Known != Model.Inputs.end(); ++Try)
		{
			const std::size_t O = Others[Try];
			std::vector<double> Point = Here;
			if (bBool)
			{
				Point[Number] = 1 - Now;
				const LeadModel::Estimate There = Model.At(Point, Options[Chosen].Label, Options[O].Label, Number);
				if (There.bUsable && There.Lead < 0)
				{
					Consider(Best, {F, Now, 1 - Now, 0, Options[O].Label, There.Fit});
				}
				continue;
			}
			// Walk to where the lead is gone, learning the slope again at every stop.
			for (int Step = 0; Step < 12; ++Step)
			{
				const LeadModel::Estimate There = Model.At(Point, Options[Chosen].Label, Options[O].Label, Number);
				if (!There.bUsable || std::fabs(There.Slope) * Known->Spread < 1e-9)
				{
					break;
				}
				const double Lead = Step ? There.Lead : Score.Float - Options[O].Score.Float;
				const double Reach = 1.5 * Known->Spread;
				const double Move = std::clamp(-Lead / There.Slope, -Reach, Reach);
				Point[Number] += Move;
				if (Point[Number] < Known->Least || Point[Number] > Known->Most)
				{
					break; // nothing was recorded out there
				}
				if (std::fabs(Move) < 1e-3 * Known->Spread)
				{
					Consider(Best, {F, Now, Point[Number], 0, Options[O].Label, There.Fit});
					break;
				}
			}
		}
		if (Best && std::isfinite(Best->Then))
		{
			Best->Effort = Spread[F] > 0 ? std::fabs(Best->Then - Best->Now) / Spread[F] : 1e9;
			Flips.push_back(*Best);
		}
	}
	std::stable_sort(Flips.begin(), Flips.end(), [](const Flip& A, const Flip& B) { return A.Effort < B.Effort; });
	Out.Key("would_flip").Open('[');
	for (const Flip& F : Flips)
	{
		const bool bBool = Type.Fields[F.Field].Type == Kind::Bool;
		Out.Open('{').Key("input").String(Type.Fields[F.Field].Name).Key("now");
		Scan.WriteValue(Out, At.Field(F.Field));
		Out.Key("flips_at");
		bBool ? Out.Bool(F.Then != 0) : Out.Number(F.Then);
		Out.Key("becomes").String(F.Becomes).Key("basis").String(F.Fit < 0 ? "recorded weights" : "learned from similar decisions");
		if (F.Fit >= 0)
		{
			Out.Key("fit").Number(F.Fit);
		}
		Out.Close('}');
	}
	Out.Close(']');

	const Sample* Nearest = nullptr;
	double NearestDistance = 0;
	for (const Sample& S : Samples)
	{
		if (S.Choice == At.Choice(Chosen).Name)
		{
			continue;
		}
		double Distance = 0;
		for (std::size_t F = 0; F < Type.Fields.size(); ++F)
		{
			const Value &A = At.Field(F), &B = S.Inputs[F];
			if (Spread[F] > 0 && B.Type != Kind::None)
			{
				const double Z = (AsNumber(A) - AsNumber(B)) / Spread[F];
				Distance += Z * Z;
			}
			else
			{
				Distance += Order(A, B) != 0 ? 1 : 0;
			}
		}
		if (!Nearest || Distance < NearestDistance)
		{
			Nearest = &S;
			NearestDistance = Distance;
		}
	}
	if (Nearest)
	{
		Out.Key("most_similar_other_choice").Open('{').Key("id");
		Scan.WriteId(Out, Nearest->Id);
		Out.Key("at").String(Clock(Nearest->Time)).Key("choice").String(Nearest->Choice).Key("differences").Open('{');
		for (std::size_t F = 0; F < Type.Fields.size(); ++F)
		{
			if (Order(At.Field(F), Nearest->Inputs[F]) != 0)
			{
				Out.Key(Type.Fields[F].Name).Open('{').Key("here");
				Scan.WriteValue(Out, At.Field(F));
				Out.Key("there");
				Scan.WriteValue(Out, Nearest->Inputs[F]);
				Out.Close('}');
			}
		}
		Out.Close('}').Close('}');
	}
}

/** Everything the recording says about what one entity did up to a moment. */
void Answerer::Why()
{
	std::vector<EntityId> Ids;
	if (!Scan.ResolveEntities(*Asked.Who, Ids))
	{
		return;
	}
	if (Ids.size() > 1)
	{
		Scan.Fail(std::to_string(Ids.size()) + " entities match, but this needs one", Asked.Who->At, "use its number, for example: why " + Scanner::IdText(Ids[0]));
		return;
	}
	const EntityId Id = Ids[0];
	Plan Mine;
	Mine.Selected.resize(From.Types.size());
	// Where it is. Other positions, such as where it wants to go, only count when nothing is called "position".
	std::vector<int> PositionField(From.Types.size(), -1);
	bool bNamed = false;
	for (const bool bByName : {true, false})
	{
		for (std::size_t T = 0; T < From.Types.size() && !bNamed; ++T)
		{
			const Schema& Type = From.Types[T];
			for (std::size_t F = Type.Fields.size(); F-- > 0;)
			{
				const bool bWanted = !bByName || SameText(Type.Name, "position") || SameText(Type.Fields[F].Name, "position");
				PositionField[T] = bWanted && Type.Fields[F].Type == Kind::Position ? int(F) : PositionField[T];
			}
		}
		bNamed = std::any_of(PositionField.begin(), PositionField.end(), [](int F) { return F >= 0; });
	}
	for (std::size_t T = 0; T < From.Types.size(); ++T)
	{
		Mine.Selected[T] = !From.Types[T].Name.starts_with("bb_");
	}
	Mine.From = From.First;
	Mine.To = Asked.When ? ToTime(*Asked.When) : From.Last;
	Mine.Who = Ids;
	std::map<std::string_view, EventId> Latest;
	std::vector<std::pair<TimeUs, Value>> Track;
	std::deque<EventId> Recent;
	EventId Decision = 0, Caused = 0;
	Scan.Visit(Mine, [&](const Row& At)
	{
		const EventRead& E = *At.Event;
		Recent.push_back(E.Id);
		if (Recent.size() > 10)
		{
			Recent.pop_front();
		}
		if (E.Entity == Id)
		{
			Latest[From.Types[E.Type].Name] = E.Id;
			Decision = From.Types[E.Type].bDecision ? E.Id : Decision;
			Caused = E.Cause ? E.Id : Caused;
			if (const int F = PositionField[E.Type]; F >= 0 && At.Field(std::size_t(F)).Type == Kind::Position)
			{
				Track.emplace_back(E.Time, At.Field(std::size_t(F)));
			}
		}
		return true;
	});
	if (Recent.empty())
	{
		Scan.Fail("entity " + Scanner::IdText(Id) + " has no events up to " + Clock(Mine.To), Asked.Who->At);
		return;
	}
	Out.Key("entity");
	Scan.WriteEntity(Out, Id, true);
	Out.Key("at").String(Clock(Mine.To));
	if (!Track.empty())
	{
		std::size_t Still = Track.size() - 1;
		const auto Moved = [&](std::size_t A, std::size_t B)
		{
			double Sum = 0;
			for (std::size_t Axis = 0; Axis < 3; ++Axis)
			{
				const double D = (double(Track[A].second.Tenths[Axis]) - double(Track[B].second.Tenths[Axis])) / 10;
				Sum += D * D;
			}
			return std::sqrt(Sum);
		};
		while (Still > 0 && Moved(Still - 1, Track.size() - 1) <= 50)
		{
			--Still;
		}
		Out.Key("motion").Open('{').Key("position");
		Scan.WriteValue(Out, Track.back().second);
		Out.Key("seen_at").String(Clock(Track.back().first));
		Out.Key("still_since").String(Clock(Track[Still].first));
		Out.Key("still_for_s").Number(double(Track.back().first - Track[Still].first) / 1e6);
		if (Still > 0 && Track[Still].first > Track[Still - 1].first)
		{
			Out.Key("speed_before").Number(Moved(Still - 1, Still) / (double(Track[Still].first - Track[Still - 1].first) / 1e6));
		}
		Out.Close('}');
	}
	if (Decision)
	{
		Out.Key("last_decision").Open('{');
		Explain(Scan.Find(Decision));
		Out.Close('}');
	}
	if (Caused)
	{
		Out.Key("last_cause").Open('{');
		WriteCauses(Scan.Find(Caused));
		Out.Close('}');
	}
	Out.Key("latest_of_each_type").Open('{');
	for (const auto& [Name, Which] : Latest)
	{
		if (const FoundEvent Found = Scan.Find(Which))
		{
			Scan.WriteEvent(Out.Key(Name), Found.Get());
			Out.Close('}');
		}
	}
	Out.Close('}').Key("last_events").Open('[');
	for (const EventId Which : Recent)
	{
		if (const FoundEvent Found = Scan.Find(Which))
		{
			Scan.WriteEvent(Out, Found.Get());
			Out.Close('}');
		}
	}
	Out.Close(']');
}
}
