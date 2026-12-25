#include "Core/PersistValue.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>

namespace reuse::worldpersist
{
namespace
{
/** Marks an array whose elements carry their own type. */
constexpr std::uint8_t MixedElements = 0xFF;

/** Null takes no bytes beyond its type, so sharing the type would let a tiny file claim a huge array. */
bool CanShareType(ValueType Type)
{
	return Type != ValueType::Null;
}

std::uint8_t ElementType(const ValueArray& Array)
{
	if (Array.empty() || !CanShareType(Array[0].Type()))
	{
		return MixedElements;
	}
	const ValueType First = Array[0].Type();
	const bool bSame = std::all_of(Array.begin(), Array.end(), [First](const Value& V) { return V.Type() == First; });
	return bSame ? static_cast<std::uint8_t>(First) : MixedElements;
}

class ValueEncoder
{
public:
	ValueEncoder(Bytes& Target, const ValueLimits& InLimits) : To(Target), Limits(InLimits) {}

	bool Whole(const Value& V, std::uint32_t Depth)
	{
		To.U8(static_cast<std::uint8_t>(V.Type()));
		return Content(V, Depth);
	}

private:
	bool Content(const Value& V, std::uint32_t Depth)
	{
		if (Depth > Limits.MaxDepth || ++Nodes > Limits.MaxNodes)
		{
			return false;
		}
		switch (V.Type())
		{
		case ValueType::Null: break;
		case ValueType::Bool: To.U8(*V.As<bool>() ? 1 : 0); break;
		case ValueType::Int: To.Signed(*V.As<std::int64_t>()); break;
		case ValueType::Float: To.F32(*V.As<float>()); break;
		case ValueType::Double: To.F64(*V.As<double>()); break;
		case ValueType::String: To.Sized(*V.As<std::string>()); break;
		case ValueType::Raw: To.Sized(V.As<Bytes>()->data(), V.As<Bytes>()->size()); break;
		case ValueType::Ref: To.Id(*V.As<ObjectId>()); break;
		case ValueType::Array:
		{
			const ValueArray& Array = *V.As<ValueArray>();
			const std::uint8_t Shared = ElementType(Array);
			To.U8(Shared);
			To.Varint(Array.size());
			for (const Value& Element : Array)
			{
				if (!(Shared == MixedElements ? Whole(Element, Depth + 1) : Content(Element, Depth + 1)))
				{
					return false;
				}
			}
			break;
		}
		case ValueType::Struct:
			To.Varint(V.Fields().size());
			for (const Field& F : V.Fields())
			{
				To.U32(F.Name);
				if (!Whole(F.Content, Depth + 1))
				{
					return false;
				}
			}
			break;
		}
		return true;
	}

	ByteWriter To;
	const ValueLimits& Limits;
	std::uint32_t Nodes = 0;
};

class ValueDecoder
{
public:
	ValueDecoder(ByteReader& InFrom, const ValueLimits& InLimits) : From(InFrom), Limits(InLimits) {}

	Value Whole(std::uint32_t Depth) { return Content(From.U8(), Depth); }

private:
	Value Content(std::uint8_t Type, std::uint32_t Depth)
	{
		if (Depth > Limits.MaxDepth || ++Nodes > Limits.MaxNodes)
		{
			From.Fail();
			return {};
		}
		switch (static_cast<ValueType>(Type))
		{
		case ValueType::Null: return {};
		case ValueType::Bool:
		{
			const std::uint8_t V = From.U8();
			if (V > 1)
			{
				From.Fail();
			}
			return Value::MakeBool(V == 1);
		}
		case ValueType::Int: return Value::MakeInt(From.Signed());
		case ValueType::Float: return Value::MakeFloat(From.F32());
		case ValueType::Double: return Value::MakeDouble(From.F64());
		case ValueType::String: return Value::MakeString(From.Text());
		case ValueType::Raw:
		{
			const std::span<const std::uint8_t> Part = From.Sized();
			return Value::MakeBytes(Bytes(Part.begin(), Part.end()));
		}
		case ValueType::Ref: return Value::MakeRef(From.Id());
		case ValueType::Array: return Array(Depth);
		case ValueType::Struct: return Struct(Depth);
		}
		From.Fail();
		return {};
	}

	Value Array(std::uint32_t Depth)
	{
		const std::uint8_t Shared = From.U8();
		const std::uint64_t Count = From.Varint();
		// Every element takes at least one byte, so the count cannot promise more than there is.
		if ((Shared != MixedElements && !CanShareType(static_cast<ValueType>(Shared))) || Count > From.Left())
		{
			From.Fail();
			return {};
		}
		ValueArray Elements;
		Elements.reserve(static_cast<std::size_t>(std::min<std::uint64_t>(Count, 256)));
		for (std::uint64_t I = 0; I < Count && From.Ok(); ++I)
		{
			Elements.push_back(Shared == MixedElements ? Whole(Depth + 1) : Content(Shared, Depth + 1));
		}
		if (From.Ok() && ElementType(Elements) != Shared)
		{
			From.Fail();
		}
		return Value::MakeArray(std::move(Elements));
	}

	Value Struct(std::uint32_t Depth)
	{
		Value Result = Value::MakeStruct();
		FieldList& Fields = *Result.As<FieldList>();
		const std::uint64_t Count = From.Varint();
		for (std::uint64_t I = 0; I < Count && From.Ok(); ++I)
		{
			const NameId Name = From.U32();
			if (!Fields.empty() && Name <= Fields.back().Name)
			{
				From.Fail();
				break;
			}
			Fields.push_back({Name, Whole(Depth + 1)});
		}
		return Result;
	}

	ByteReader& From;
	const ValueLimits& Limits;
	std::uint32_t Nodes = 0;
};

bool ParseNumber(const std::string& Text, double& Result)
{
	// strtod also takes hexadecimal, "inf" and "nan", which no save contains on purpose.
	if (Text.empty() || Text.find_first_not_of("0123456789+-.eE") != std::string::npos)
	{
		return false;
	}
	char* End = nullptr;
	Result = std::strtod(Text.c_str(), &End);
	return End == Text.c_str() + Text.size() && std::isfinite(Result);
}

std::string PrintNumber(double V)
{
	char Buffer[40];
	std::snprintf(Buffer, sizeof(Buffer), "%.15g", V);
	if (std::strtod(Buffer, nullptr) != V)
	{
		std::snprintf(Buffer, sizeof(Buffer), "%.17g", V);
	}
	return Buffer;
}

auto FindField(auto& Fields, NameId Name)
{
	return std::lower_bound(Fields.begin(), Fields.end(), Name, [](const Field& F, NameId N) { return F.Name < N; });
}
}

const FieldList& Value::Fields() const
{
	static const FieldList None;
	const FieldList* Own = As<FieldList>();
	return Own ? *Own : None;
}

const Value* Value::Find(NameId Name) const
{
	const FieldList& All = Fields();
	const auto It = FindField(All, Name);
	return It != All.end() && It->Name == Name ? &It->Content : nullptr;
}

Value* Value::Find(NameId Name)
{
	return const_cast<Value*>(static_cast<const Value*>(this)->Find(Name));
}

Value& Value::Set(NameId Name, Value Content)
{
	if (!IsStruct())
	{
		Data.emplace<FieldList>();
	}
	FieldList& All = *As<FieldList>();
	auto It = FindField(All, Name);
	if (It == All.end() || It->Name != Name)
	{
		It = All.insert(It, Field{Name, {}});
	}
	It->Content = std::move(Content);
	return It->Content;
}

bool Value::Remove(NameId Name)
{
	FieldList* All = As<FieldList>();
	if (!All)
	{
		return false;
	}
	const auto It = FindField(*All, Name);
	if (It == All->end() || It->Name != Name)
	{
		return false;
	}
	All->erase(It);
	return true;
}

bool operator==(const Value& L, const Value& R)
{
	if (L.Type() != R.Type())
	{
		return false;
	}
	if (const float* F = L.As<float>())
	{
		return std::bit_cast<std::uint32_t>(*F) == std::bit_cast<std::uint32_t>(*R.As<float>());
	}
	if (const double* D = L.As<double>())
	{
		return std::bit_cast<std::uint64_t>(*D) == std::bit_cast<std::uint64_t>(*R.As<double>());
	}
	return L.Data == R.Data;
}

bool Encode(const Value& V, Bytes& Target, const ValueLimits& Limits)
{
	const std::size_t Before = Target.size();
	if (!ValueEncoder(Target, Limits).Whole(V, 0))
	{
		Target.resize(Before);
		return false;
	}
	return true;
}

bool Decode(ByteReader& From, Value& Result, const ValueLimits& Limits)
{
	Result = ValueDecoder(From, Limits).Whole(0);
	if (!From.Ok())
	{
		Result = {};
	}
	return From.Ok();
}

bool Convert(const Value& From, ValueType To, Value& Result)
{
	if (From.Type() == To)
	{
		Result = From;
		return true;
	}

	bool bWhole = true; // Whether the number is kept in Whole rather than in Real.
	std::int64_t Whole = 0;
	double Real = 0;
	switch (From.Type())
	{
	case ValueType::Bool:
		Whole = *From.As<bool>() ? 1 : 0;
		if (To == ValueType::String)
		{
			Result = Value::MakeString(Whole ? "true" : "false");
			return true;
		}
		break;
	case ValueType::Int: Whole = *From.As<std::int64_t>(); break;
	case ValueType::Float: Real = *From.As<float>(); bWhole = false; break;
	case ValueType::Double: Real = *From.As<double>(); bWhole = false; break;
	case ValueType::String:
	{
		const std::string& Text = *From.As<std::string>();
		if (Text == "true" || Text == "false")
		{
			Whole = Text == "true" ? 1 : 0;
			break;
		}
		const char* End = Text.data() + Text.size();
		const std::from_chars_result Parsed = std::from_chars(Text.data(), End, Whole);
		if (Text.empty() || Parsed.ec != std::errc() || Parsed.ptr != End)
		{
			bWhole = false;
			if (!ParseNumber(Text, Real))
			{
				return false;
			}
		}
		break;
	}
	default: return false;
	}
	if (!bWhole && (std::isnan(Real) || (To == ValueType::String && std::isinf(Real))))
	{
		return false;
	}

	switch (To)
	{
	case ValueType::Bool: Result = Value::MakeBool(bWhole ? Whole != 0 : Real != 0); return true;
	case ValueType::Int:
		if (!bWhole)
		{
			// 2^63 is the first double above the range; its negative is the last one inside.
			constexpr double Edge = 9223372036854775808.0;
			Whole = Real >= Edge ? std::numeric_limits<std::int64_t>::max()
				: Real < -Edge ? std::numeric_limits<std::int64_t>::min()
				: static_cast<std::int64_t>(std::round(Real));
		}
		Result = Value::MakeInt(Whole);
		return true;
	case ValueType::Float:
	{
		constexpr double Most = std::numeric_limits<float>::max();
		Result = Value::MakeFloat(bWhole ? static_cast<float>(Whole) : static_cast<float>(std::clamp(Real, -Most, Most)));
		return true;
	}
	case ValueType::Double: Result = Value::MakeDouble(bWhole ? static_cast<double>(Whole) : Real); return true;
	case ValueType::String: Result = Value::MakeString(bWhole ? std::to_string(Whole) : PrintNumber(Real)); return true;
	default: return false;
	}
}

Value TreeSink::Take()
{
	Open.clear();
	NextKey = 0;
	return std::exchange(Result, Value());
}

void TreeSink::Leaf(Value&& V)
{
	if (Open.empty())
	{
		Result = std::move(V);
	}
	else if (ValueArray* Array = Open.back().Content.As<ValueArray>())
	{
		Array->push_back(std::move(V));
	}
	else
	{
		Open.back().Content.Set(NextKey, std::move(V));
	}
}

void TreeSink::Close()
{
	if (!Open.empty())
	{
		Level Done = std::move(Open.back());
		Open.pop_back();
		NextKey = Done.Key;
		Leaf(std::move(Done.Content));
	}
}

void FingerprintSink::Leaf(Value&& V)
{
	Bytes Encoded;
	Encode(V, Encoded);
	Raw(Encoded);
}
}
