#pragma once

#include "Core/BlackBoxTypes.h"

/** Reading and writing the primitive parts of the file format. */
namespace reuse::blackbox
{
std::uint32_t Crc32(std::span<const std::uint8_t> Data);

inline std::uint64_t ZigZag(std::int64_t V) { return (std::uint64_t(V) << 1) ^ std::uint64_t(V >> 63); }
inline std::int64_t UnZigZag(std::uint64_t V) { return std::int64_t(V >> 1) ^ -std::int64_t(V & 1); }
/** Differences wrap around, so every pair of numbers has one. */
inline std::int64_t Minus(std::int64_t A, std::int64_t B) { return std::int64_t(std::uint64_t(A) - std::uint64_t(B)); }
inline std::int64_t Plus(std::int64_t A, std::int64_t B) { return std::int64_t(std::uint64_t(A) + std::uint64_t(B)); }

class ByteWriter
{
public:
	explicit ByteWriter(Bytes& InTarget) : Target(InTarget) {}

	void U8(std::uint8_t V) { Target.push_back(V); }
	void U32(std::uint32_t V) { Fixed(V, 4); }
	void U64(std::uint64_t V) { Fixed(V, 8); }
	void Varint(std::uint64_t V)
	{
		for (; V >= 0x80; V >>= 7)
		{
			Target.push_back(std::uint8_t(V | 0x80));
		}
		Target.push_back(std::uint8_t(V));
	}
	void Signed(std::int64_t V) { Varint(ZigZag(V)); }
	void Text(std::string_view V)
	{
		Varint(V.size());
		Target.insert(Target.end(), V.begin(), V.end());
	}
	/** Exact for every finite number, and short for whole numbers and up to three decimals. */
	void Float(double V);

private:
	void Fixed(std::uint64_t V, int Count)
	{
		for (int I = 0; I < Count; ++I)
		{
			Target.push_back(std::uint8_t(V >> (8 * I)));
		}
	}
	Bytes& Target;
};

/** Never reads outside its data. After the first failure every read returns zero and Ok() is false. */
class ByteReader
{
public:
	explicit ByteReader(std::span<const std::uint8_t> InData) : Data(InData) {}

	bool Ok() const { return bOk; }
	std::size_t Left() const { return Data.size() - At; }
	std::size_t Position() const { return At; }

	std::uint8_t U8() { return Need(1) ? Data[At++] : 0; }
	std::uint32_t U32() { return std::uint32_t(Fixed(4)); }
	std::uint64_t U64() { return Fixed(8); }
	std::uint64_t Varint();
	std::int64_t Signed() { return UnZigZag(Varint()); }
	std::string_view Text();
	/** Kind::None when the file says "no number". */
	Value Float();
	void Fail() { bOk = false; At = Data.size(); }

private:
	bool Need(std::size_t Count)
	{
		if (Count > Left())
		{
			Fail();
		}
		return bOk;
	}
	std::uint64_t Fixed(int Count);

	std::span<const std::uint8_t> Data;
	std::size_t At = 0;
	bool bOk = true;
};

/** The text itself when it is valid UTF-8; otherwise with every byte outside ASCII replaced by '?'. */
std::string ValidText(std::string_view Text);
/** At most Limit bytes, never ending inside a character. */
std::string_view ShortText(std::string_view Text, std::size_t Limit);
char LowerCase(char C);
std::string LowerCase(std::string_view Text);
bool SameText(std::string_view A, std::string_view B); // ignores the case of ASCII letters
}
