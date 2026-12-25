#include "Core/PersistDelta.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace reuse::worldpersist
{
namespace
{
const Value NoValue;

const Value& FieldOrNull(const Value& Struct, NameId Name)
{
	const Value* Found = Struct.Find(Name);
	return Found ? *Found : NoValue;
}

/** Calls Visit(name, left, right) for every name in either struct, in order. */
template <class F> void ForBoth(const Value& Left, const Value& Right, F&& Visit)
{
	const FieldList& L = Left.Fields();
	const FieldList& R = Right.Fields();
	for (std::size_t I = 0, J = 0; I < L.size() || J < R.size();)
	{
		if (J == R.size() || (I < L.size() && L[I].Name < R[J].Name))
		{
			Visit(L[I].Name, L[I].Content, NoValue);
			++I;
		}
		else if (I == L.size() || R[J].Name < L[I].Name)
		{
			Visit(R[J].Name, NoValue, R[J].Content);
			++J;
		}
		else
		{
			Visit(L[I].Name, L[I].Content, R[J].Content);
			++I;
			++J;
		}
	}
}

std::int64_t AddWithoutOverflow(std::int64_t A, std::int64_t B)
{
	constexpr std::int64_t Highest = std::numeric_limits<std::int64_t>::max();
	constexpr std::int64_t Lowest = std::numeric_limits<std::int64_t>::min();
	return B > 0 && A > Highest - B ? Highest : B < 0 && A < Lowest - B ? Lowest : A + B;
}

/** Adds what Live gained over Base. Base may be missing, which counts as zero. */
bool AddGain(const Value& Base, const Value& Saved, const Value& Live, Value& Result)
{
	const std::int64_t* S = Saved.As<std::int64_t>();
	const std::int64_t* L = Live.As<std::int64_t>();
	const std::int64_t* B = Base.As<std::int64_t>();
	if (S && L && (B || Base.IsNull()))
	{
		const std::int64_t Start = B ? *B : 0;
		const std::int64_t Negative = Start == std::numeric_limits<std::int64_t>::min() ? std::numeric_limits<std::int64_t>::max() : -Start;
		Result = Value::MakeInt(AddWithoutOverflow(*S, AddWithoutOverflow(*L, Negative)));
		return true;
	}
	Value Numbers[3];
	const bool bNumbers = Saved.Type() != ValueType::String && Convert(Saved, ValueType::Double, Numbers[0])
		&& Convert(Live, ValueType::Double, Numbers[1])
		&& (Base.IsNull() || Convert(Base, ValueType::Double, Numbers[2]));
	if (!bNumbers)
	{
		return false;
	}
	const double Start = Base.IsNull() ? 0.0 : *Numbers[2].As<double>();
	return Convert(Value::MakeDouble(*Numbers[0].As<double>() + (*Numbers[1].As<double>() - Start)), Saved.Type(), Result);
}

/** Whether Left is the higher number. Fails for anything that is not a number. */
bool IsHigher(const Value& Left, const Value& Right, bool& bHigher)
{
	if (const std::int64_t *L = Left.As<std::int64_t>(), *R = Right.As<std::int64_t>(); L && R)
	{
		bHigher = *L > *R;
		return true;
	}
	Value A, B;
	if (!Convert(Left, ValueType::Double, A) || !Convert(Right, ValueType::Double, B))
	{
		return false;
	}
	bHigher = *A.As<double>() > *B.As<double>();
	return !std::isnan(*A.As<double>()) && !std::isnan(*B.As<double>());
}

Value MergeField(MergeRule Rule, const Value& Base, const Value& Saved, const Value& Live)
{
	bool bSavedHigher = false;
	Value Sum;
	if (Rule == MergeRule::AddOnce)
	{
		Rule = Live == Base ? MergeRule::Saved : MergeRule::Most;
	}
	switch (Rule)
	{
	case MergeRule::AddOnce:
	case MergeRule::Saved: break;
	case MergeRule::Live: return Live;
	case MergeRule::Add:
		if (AddGain(Base, Saved, Live, Sum))
		{
			return Sum;
		}
		break;
	case MergeRule::Most:
	case MergeRule::Least:
		if (IsHigher(Saved, Live, bSavedHigher))
		{
			return bSavedHigher == (Rule == MergeRule::Most) ? Saved : Live;
		}
		break;
	case MergeRule::Union:
		if (Saved.As<ValueArray>() && Live.As<ValueArray>())
		{
			ValueArray All = *Saved.As<ValueArray>();
			for (const Value& Element : *Live.As<ValueArray>())
			{
				if (std::find(All.begin(), All.end(), Element) == All.end())
				{
					All.push_back(Element);
				}
			}
			return Value::MakeArray(std::move(All));
		}
		break;
	}
	return Saved == Base ? Live : Saved;
}
}

Value MakeDelta(const Value& Current, const Value& Base)
{
	Value Delta = Value::MakeStruct();
	ForBoth(Current, Base, [&Delta](NameId Name, const Value& New, const Value& Old)
	{
		if (New == Old)
		{
			return;
		}
		if (New.IsStruct() && Old.IsStruct())
		{
			Delta.Set(Name, MakeDelta(New, Old));
		}
		else
		{
			Delta.Set(Name, New);
		}
	});
	return Delta;
}

Value ApplyDelta(const Value& Base, const Value& Delta)
{
	Value Result = Base.IsStruct() ? Base : Value::MakeStruct();
	for (const Field& F : Delta.Fields())
	{
		if (F.Content.IsNull())
		{
			Result.Remove(F.Name);
			continue;
		}
		const Value* Old = Result.Find(F.Name);
		Result.Set(F.Name, Old && Old->IsStruct() && F.Content.IsStruct() ? ApplyDelta(*Old, F.Content) : F.Content);
	}
	return Result;
}

Value UnknownFields(const Value& Saved, const Value& Known)
{
	Value Unknown = Value::MakeStruct();
	for (const Field& F : Saved.Fields())
	{
		const Value* Mine = Known.Find(F.Name);
		if (!Mine)
		{
			Unknown.Set(F.Name, F.Content);
		}
		else if (Mine->IsStruct() && F.Content.IsStruct())
		{
			Value Inner = UnknownFields(F.Content, *Mine);
			if (!Inner.Fields().empty())
			{
				Unknown.Set(F.Name, std::move(Inner));
			}
		}
	}
	return Unknown;
}

void KeepFields(Value& Delta, const Value& Unknown)
{
	for (const Field& F : Unknown.Fields())
	{
		Value* Mine = Delta.Find(F.Name);
		if (!Mine)
		{
			Delta.Set(F.Name, F.Content);
		}
		else if (Mine->IsStruct() && F.Content.IsStruct())
		{
			KeepFields(*Mine, F.Content);
		}
	}
}

Value MergeStructs(const Value& Base, const Value& Saved, const Value& Live, const MergeRules& Rules)
{
	Value Result = Value::MakeStruct();
	ForBoth(Saved, Live, [&](NameId Name, const Value& Theirs, const Value& Mine)
	{
		const Value& Start = FieldOrNull(Base, Name);
		const auto Rule = Rules.find(Name);
		Value Merged = Rule == Rules.end() && Theirs.IsStruct() && Mine.IsStruct()
			? MergeStructs(Start, Theirs, Mine, Rules)
			: MergeField(Rule == Rules.end() ? MergeRule::Saved : Rule->second, Start, Theirs, Mine);
		if (!Merged.IsNull())
		{
			Result.Set(Name, std::move(Merged));
		}
	});
	return Result;
}
}
