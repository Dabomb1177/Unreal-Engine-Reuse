#pragma once

#include "Core/PersistBytes.h"

#include <string>
#include <utility>
#include <variant>

/** The self-describing value that everything in a save is made of. */
namespace reuse::worldpersist
{
class Value;
struct Field;
using ValueArray = std::vector<Value>;
/** Fields in ascending order of name id. */
using FieldList = std::vector<Field>;

/** The numbers are part of the file format. */
enum class ValueType : std::uint8_t { Null, Bool, Int, Float, Double, String, Raw, Ref, Array, Struct };

/** What a decoded value may cost. Bytes from outside never use more than this. */
struct ValueLimits
{
	std::uint32_t MaxDepth = 24;
	std::uint32_t MaxNodes = 1u << 20;
};

class Value
{
public:
	Value() noexcept;
	~Value();
	Value(const Value& Other);
	Value(Value&& Other) noexcept;
	Value& operator=(const Value& Other);
	Value& operator=(Value&& Other) noexcept;

	static Value MakeBool(bool V);
	static Value MakeInt(std::int64_t V);
	static Value MakeFloat(float V);
	static Value MakeDouble(double V);
	static Value MakeString(std::string_view V);
	static Value MakeBytes(Bytes V);
	static Value MakeRef(const ObjectId& V);
	static Value MakeArray(ValueArray V);
	static Value MakeStruct();

	ValueType Type() const { return static_cast<ValueType>(Data.index()); }
	bool IsNull() const { return Type() == ValueType::Null; }
	bool IsStruct() const { return Type() == ValueType::Struct; }

	/** The content, or null when the value has another type. T is a type of Storage. */
	template <class T> const T* As() const { return std::get_if<T>(&Data); }
	template <class T> T* As() { return std::get_if<T>(&Data); }

	/** The fields of a struct. Empty for every other type. */
	const FieldList& Fields() const;
	const Value* Find(NameId Name) const;
	Value* Find(NameId Name);
	/** Adds or replaces a field. A value of another type becomes a struct first. */
	Value& Set(NameId Name, Value Content);
	bool Remove(NameId Name);

	/** Compares floats by their bits, so NaN equals itself and a change of sign is a change. */
	friend bool operator==(const Value& L, const Value& R);

private:
	using Storage = std::variant<std::monostate, bool, std::int64_t, float, double, std::string, Bytes, ObjectId,
		ValueArray, FieldList>;
	template <class T, class... A> static Value Make(A&&... Args);

	Storage Data;
};

struct Field
{
	NameId Name = 0;
	Value Content;

	friend bool operator==(const Field&, const Field&) = default;
};

// Everything below needs the complete Field.
inline Value::Value() noexcept = default;
inline Value::~Value() = default;
inline Value::Value(const Value& Other) = default;
inline Value::Value(Value&& Other) noexcept = default;
inline Value& Value::operator=(const Value& Other) = default;
inline Value& Value::operator=(Value&& Other) noexcept = default;

template <class T, class... A> Value Value::Make(A&&... Args)
{
	Value Result;
	Result.Data.template emplace<T>(std::forward<A>(Args)...);
	return Result;
}

inline Value Value::MakeBool(bool V) { return Make<bool>(V); }
inline Value Value::MakeInt(std::int64_t V) { return Make<std::int64_t>(V); }
inline Value Value::MakeFloat(float V) { return Make<float>(V); }
inline Value Value::MakeDouble(double V) { return Make<double>(V); }
inline Value Value::MakeString(std::string_view V) { return Make<std::string>(V); }
inline Value Value::MakeBytes(Bytes V) { return Make<Bytes>(std::move(V)); }
inline Value Value::MakeRef(const ObjectId& V) { return Make<ObjectId>(V); }
inline Value Value::MakeArray(ValueArray V) { return Make<ValueArray>(std::move(V)); }
inline Value Value::MakeStruct() { return Make<FieldList>(); }

/** Writes the one encoding this value has. Returns false, with nothing written, when it exceeds the limits. */
bool Encode(const Value& V, Bytes& Target, const ValueLimits& Limits = {});

/** Reads what Encode writes and refuses everything else: any accepted bytes encode back to the same bytes. */
bool Decode(ByteReader& From, Value& Result, const ValueLimits& Limits = {});

/** Converts between Bool, Int, Float, Double and String. Fails when the result would be meaningless. */
bool Convert(const Value& From, ValueType To, Value& Result);

/** Receives a value piece by piece, so one walk over game data can either build it or only fingerprint it. */
class ValueSink
{
public:
	virtual ~ValueSink() = default;
	virtual void Leaf(Value&& V) = 0;
	virtual void Bool(bool V) = 0;
	virtual void Int(std::int64_t V) = 0;
	virtual void Float(float V) = 0;
	virtual void Double(double V) = 0;
	virtual void String(std::string_view V) = 0;
	virtual void Raw(std::span<const std::uint8_t> V) = 0;
	virtual void Ref(const ObjectId& V) = 0;
	virtual void BeginArray() = 0;
	virtual void EndArray() = 0;
	virtual void BeginStruct() = 0;
	/** The name of the struct field that follows. */
	virtual void Key(NameId Name) = 0;
	virtual void EndStruct() = 0;
};

/** Builds the value. */
class TreeSink final : public ValueSink
{
public:
	/** The finished value. The sink is then ready for the next one. */
	Value Take();

	void Leaf(Value&& V) override;
	void Bool(bool V) override { Leaf(Value::MakeBool(V)); }
	void Int(std::int64_t V) override { Leaf(Value::MakeInt(V)); }
	void Float(float V) override { Leaf(Value::MakeFloat(V)); }
	void Double(double V) override { Leaf(Value::MakeDouble(V)); }
	void String(std::string_view V) override { Leaf(Value::MakeString(V)); }
	void Raw(std::span<const std::uint8_t> V) override { Leaf(Value::MakeBytes(Bytes(V.begin(), V.end()))); }
	void Ref(const ObjectId& V) override { Leaf(Value::MakeRef(V)); }
	void BeginArray() override { Open.push_back({Value::MakeArray({}), NextKey}); }
	void EndArray() override { Close(); }
	void BeginStruct() override { Open.push_back({Value::MakeStruct(), NextKey}); }
	void Key(NameId Name) override { NextKey = Name; }
	void EndStruct() override { Close(); }

private:
	struct Level
	{
		Value Content;
		NameId Key = 0;
	};
	void Close();

	std::vector<Level> Open;
	NameId NextKey = 0;
	Value Result;
};

/**
 * Hashes the walk without building anything. Two walks give the same number when they made the same
 * calls, so compare only walks over the same object.
 */
class FingerprintSink final : public ValueSink
{
public:
	std::uint64_t Take() { const std::uint64_t Whole = Hash; Hash = 0; return Whole; }

	void Leaf(Value&& V) override;
	void Bool(bool V) override { Mix(1, V ? 1 : 0); }
	void Int(std::int64_t V) override { Mix(2, static_cast<std::uint64_t>(V)); }
	void Float(float V) override { Mix(3, std::bit_cast<std::uint32_t>(V)); }
	void Double(double V) override { Mix(4, std::bit_cast<std::uint64_t>(V)); }
	void String(std::string_view V) override { Mix(5, Hash64(V.data(), V.size(), Hash)); }
	void Raw(std::span<const std::uint8_t> V) override { Mix(6, Hash64(V.data(), V.size(), Hash)); }
	void Ref(const ObjectId& V) override { Mix(7, V.A); Mix(7, V.B); }
	void BeginArray() override { Mix(8, 0); }
	void EndArray() override { Mix(9, 0); }
	void BeginStruct() override { Mix(10, 0); }
	void Key(NameId Name) override { Mix(11, Name); }
	void EndStruct() override { Mix(12, 0); }

private:
	void Mix(std::uint64_t Tag, std::uint64_t V)
	{
		Hash = (std::rotl(Hash, 23) ^ V) * 0x9E3779B97F4A7C15ull + Tag;
		Hash ^= Hash >> 32;
	}

	std::uint64_t Hash = 0;
};
}
