#pragma once

#include <bit>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>
#include <vector>

/** Little-endian byte streams, checksums and the ids that saves are made of. */
namespace reuse::worldpersist
{
using Bytes = std::vector<std::uint8_t>;

std::uint32_t Crc32(const void* Data, std::size_t Size);

/** Saved ids are made with this, so it can never change. */
std::uint64_t Hash64(const void* Data, std::size_t Size, std::uint64_t Seed = 0);

/** The stable id of a field. Letter case is ignored because Unreal's names ignore it. Never 0. */
using NameId = std::uint32_t;
NameId MakeNameId(std::string_view Name);

/** The stable id of a type, level or other long name. Letter case is ignored. Never 0. */
std::uint64_t MakeLongId(std::string_view Name);

/** Identifies one persistent object for as long as a save lives. */
struct ObjectId
{
	std::uint64_t A = 0;
	std::uint64_t B = 0;

	bool IsNull() const { return A == 0 && B == 0; }
	auto operator<=>(const ObjectId&) const = default;

	/** For an object that has a name of its own within Group, such as an actor placed in a level. */
	static ObjectId FromName(std::string_view Group, std::string_view Name);
};

class ByteWriter
{
public:
	explicit ByteWriter(Bytes& InTarget) : Target(InTarget) {}

	void U8(std::uint8_t V) { Target.push_back(V); }
	void U32(std::uint32_t V) { Raw(&V, sizeof(V)); }
	void U64(std::uint64_t V) { Raw(&V, sizeof(V)); }
	void F32(float V) { U32(std::bit_cast<std::uint32_t>(V)); }
	void F64(double V) { U64(std::bit_cast<std::uint64_t>(V)); }
	void Varint(std::uint64_t V);
	void Signed(std::int64_t V) { Varint((static_cast<std::uint64_t>(V) << 1) ^ static_cast<std::uint64_t>(V >> 63)); }
	void Id(const ObjectId& V) { U64(V.A); U64(V.B); }
	void Raw(const void* Data, std::size_t Size);
	void Sized(const void* Data, std::size_t Size) { Varint(Size); Raw(Data, Size); }
	void Sized(std::string_view Text) { Sized(Text.data(), Text.size()); }

private:
	Bytes& Target;
};

/** Reads untrusted bytes. After the first bad read everything returns zero and Ok() stays false. */
class ByteReader
{
public:
	explicit ByteReader(std::span<const std::uint8_t> InSource) : Source(InSource) {}

	bool Ok() const { return !bFailed; }
	/** All bytes were used and none were wrong. */
	bool Finished() const { return !bFailed && At == Source.size(); }
	std::size_t Left() const { return Source.size() - At; }
	std::size_t Position() const { return At; }
	void Fail() { bFailed = true; At = Source.size(); }

	std::uint8_t U8();
	std::uint32_t U32() { return Fixed<std::uint32_t>(); }
	std::uint64_t U64() { return Fixed<std::uint64_t>(); }
	float F32() { return std::bit_cast<float>(U32()); }
	double F64() { return std::bit_cast<double>(U64()); }
	/** Accepts only the shortest form, so every number has exactly one encoding. */
	std::uint64_t Varint();
	std::int64_t Signed();
	ObjectId Id() { ObjectId V; V.A = U64(); V.B = U64(); return V; }
	std::span<const std::uint8_t> Raw(std::uint64_t Size);
	std::span<const std::uint8_t> Sized() { return Raw(Varint()); }
	std::string_view Text();

private:
	template <class T> T Fixed()
	{
		T V = 0;
		const std::span<const std::uint8_t> From = Raw(sizeof(T));
		if (From.size() == sizeof(T))
		{
			std::memcpy(&V, From.data(), sizeof(T));
		}
		return V;
	}

	std::span<const std::uint8_t> Source;
	std::size_t At = 0;
	bool bFailed = false;
};
}
