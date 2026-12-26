#include "TacticalArchetype.h"

#include <algorithm>
#include <string>

namespace core = reuse::tacticalai;

static_assert(int32(ETacticalVerb::Custom) == int32(core::Verb::Custom));
static_assert(int32(ETacticalSpot::Post) == int32(core::Spot::Post));
static_assert(int32(ETacticalRole::Overwatch) + 1 == int32(core::Role::Count));

namespace
{
std::string ToStd(FName Name) { return std::string(TCHAR_TO_UTF8(*Name.ToString())); }

/** By FName, because a packaged game may return the letters of a name in another case. */
template <class T>
bool IsCalled(const T& Entry, FName Name) { return FName(Entry.Name.c_str()) == Name; }

/** Turns the names in an asset into what the core works with, and notes what makes no sense. */
struct FReader
{
	TMap<FName, int32>& CustomFacts;
	TArray<FString>& Problems;

	int32 ToFact(FName Name)
	{
		for (int32 I = 0; I < int32(core::Fact::Count); ++I)
		{
			if (Name == FName(core::NameOf(core::Fact(I))))
			{
				return I;
			}
		}
		if (const int32* Known = CustomFacts.Find(Name))
		{
			return *Known;
		}
		const int32 New = core::FirstCustomFact + CustomFacts.Num();
		if (Name.IsNone() || New >= 64)
		{
			Problems.Add(FString::Printf(TEXT("there is no room for the fact \"%s\""), *Name.ToString()));
			return INDEX_NONE;
		}
		CustomFacts.Add(Name, New);
		return New;
	}

	core::Condition ToCondition(const TArray<FName>& Names)
	{
		core::Condition Result;
		for (const FName& Each : Names)
		{
			FString Text = Each.ToString();
			const bool bWanted = !Text.RemoveFromStart(TEXT("!"));
			const int32 Fact = ToFact(FName(*Text));
			if (Fact != INDEX_NONE)
			{
				Result.With(Fact, bWanted);
			}
		}
		return Result;
	}

	core::Axis ToAxis(FName Name)
	{
		for (int32 I = 0; I < int32(core::Axis::Count); ++I)
		{
			if (Name == FName(core::NameOf(core::Axis(I))))
			{
				return core::Axis(I);
			}
		}
		Problems.Add(FString::Printf(TEXT("there is no input called \"%s\""), *Name.ToString()));
		return core::Axis::Health;
	}

	std::vector<core::Term> ToTerms(const TArray<FTacticalTerm>& Terms)
	{
		std::vector<core::Term> Result;
		for (const FTacticalTerm& Each : Terms)
		{
			Result.push_back({ToAxis(Each.Input), Each.Weight});
		}
		return Result;
	}
};

/** The entry of this name, emptied, or a new one. */
template <class T>
T& Replace(std::vector<T>& List, FName Name)
{
	const auto Known = std::find_if(List.begin(), List.end(), [&](const T& Each) { return IsCalled(Each, Name); });
	T& Entry = Known != List.end() ? *Known : List.emplace_back();
	Entry = T();
	Entry.Name = ToStd(Name);
	return Entry;
}
}

UTacticalArchetype::UTacticalArchetype() { ReadFrom(core::Archetype::Soldier()); }
UTacticalBrute::UTacticalBrute() { ReadFrom(core::Archetype::Brute()); }
UTacticalStalker::UTacticalStalker() { ReadFrom(core::Archetype::Stalker()); }
core::Archetype UTacticalArchetype::MakeStandard() const { return core::Archetype::Soldier(); }
core::Archetype UTacticalBrute::MakeStandard() const { return core::Archetype::Brute(); }
core::Archetype UTacticalStalker::MakeStandard() const { return core::Archetype::Stalker(); }

void UTacticalArchetype::ReadFrom(const core::Archetype& Kind)
{
	bHasGun = Kind.bHasGun;
	bHasMelee = Kind.bHasMelee;
	MinRange = float(Kind.MinRange);
	BestRange = float(Kind.BestRange);
	MaxRange = float(Kind.MaxRange);
	MeleeRange = float(Kind.MeleeRange);
	SightRange = float(Kind.SightRange);
	FieldOfView = float(Kind.FieldOfView);
	ReactionTime = float(Kind.ReactionTime);
	Hearing = float(Kind.Hearing);
	HintEvery = float(Kind.HintEvery);
	HintError = float(Kind.HintError);
	RunSpeed = float(Kind.RunSpeed);
	Bravery = float(Kind.Bravery);
	Leadership = float(Kind.Leadership);
	VoiceRange = float(Kind.VoiceRange);
	VoiceDelay = float(Kind.VoiceDelay);
	bRadio = Kind.bRadio;
	RoleFit.Reset();
	for (int32 I = 1; I < int32(core::Role::Count); ++I)
	{
		RoleFit.Add(ETacticalRole(I), float(Kind.RoleFit[size_t(I)]));
	}
}

core::Archetype UTacticalArchetype::ToCore(TMap<FName, int32>& CustomFacts, TArray<FString>& Problems) const
{
	core::Archetype Kind = MakeStandard();
	Kind.Name = ToStd(HasAnyFlags(RF_ClassDefaultObject) ? FName(Kind.Name.c_str()) : GetFName());
	Kind.bHasGun = bHasGun;
	Kind.bHasMelee = bHasMelee;
	Kind.MinRange = MinRange;
	Kind.BestRange = BestRange;
	Kind.MaxRange = MaxRange;
	Kind.MeleeRange = MeleeRange;
	Kind.SightRange = SightRange;
	Kind.FieldOfView = FieldOfView;
	Kind.ReactionTime = ReactionTime;
	Kind.Hearing = Hearing;
	Kind.HintEvery = HintEvery;
	Kind.HintError = HintError;
	Kind.RunSpeed = RunSpeed;
	Kind.Bravery = Bravery;
	Kind.Leadership = Leadership;
	Kind.VoiceRange = VoiceRange;
	Kind.VoiceDelay = VoiceDelay;
	Kind.bRadio = bRadio;
	Kind.RoleFit.fill(1.0);
	for (const TPair<ETacticalRole, float>& Each : RoleFit)
	{
		Kind.RoleFit[size_t(Each.Key)] = Each.Value;
	}

	FReader Reader{CustomFacts, Problems};
	core::Domain& Rules = Kind.Rules;
	for (const FName& Each : Without)
	{
		const auto IsIt = [&](const auto& Other) { return IsCalled(Other, Each); };
		if (std::erase_if(Rules.Actions, IsIt) + std::erase_if(Rules.Goals, IsIt) == 0)
		{
			Problems.Add(FString::Printf(TEXT("Without names \"%s\", which is no standard action or goal"), *Each.ToString()));
		}
	}
	for (const FTacticalAction& Each : Actions)
	{
		core::ActionDef& Action = Replace(Rules.Actions, Each.Name);
		Action.Needs = Reader.ToCondition(Each.Needs);
		Action.Gives = Reader.ToCondition(Each.Gives);
		Action.Cost = Each.Cost;
		Action.Terms = Reader.ToTerms(Each.CostTerms);
		Action.Where = core::Spot(Each.Where);
		Action.Do = core::Verb(Each.Verb);
		Action.Duration = Each.Duration;
		Action.Timeout = Each.Timeout;
		Action.RetryAfter = Each.RetryAfter;
	}
	for (const FTacticalGoal& Each : Goals)
	{
		core::GoalDef& Goal = Replace(Rules.Goals, Each.Name);
		Goal.Wants = Reader.ToCondition(Each.Wants);
		Goal.Weight = Each.Weight;
		for (const FTacticalConsideration& Input : Each.Considerations)
		{
			Goal.Inputs.push_back({Reader.ToAxis(Input.Input), Input.From, Input.To, Input.Floor});
		}
		Goal.Terms = Reader.ToTerms(Each.Terms);
		Goal.Rest = Each.Rest;
	}
	for (const std::string& Each : Rules.Problems())
	{
		Problems.Add(UTF8_TO_TCHAR(Each.c_str()));
	}
	return Kind;
}
