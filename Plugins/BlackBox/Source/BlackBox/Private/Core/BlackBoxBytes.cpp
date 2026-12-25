#include "Core/BlackBoxBytes.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>

namespace reuse::blackbox
{
namespace
{
constexpr std::array<std::uint32_t, 256> MakeCrcTable()
{
	std::array<std::uint32_t, 256> Table{};
	for (std::uint32_t I = 0; I < 256; ++I)
	{
		std::uint32_t C = I;
		for (int Bit = 0; Bit < 8; ++Bit)
		{
			C = (C & 1) ? 0xEDB88320u ^ (C >> 1) : C >> 1;
		}
		Table[I] = C;
	}
	return Table;
}
constexpr std::array<std::uint32_t, 256> CrcTable = MakeCrcTable();

// How a number is stored, in the low three bits of its first varint.
enum : std::uint64_t { Scale1 = 0, Scale10, Scale100, Scale1000, Raw32, Raw64, NoNumber };
constexpr double Scales[] = {1, 10, 100, 1000};
}

Value Value::OfPosition(double X, double Y, double Z)
{
	Value Result;
	if (X != X || Y != Y || Z != Z)
	{
		return Result;
	}
	Result.Type = Kind::Position;
	std::size_t Axis = 0;
	for (const double V : {X, Y, Z})
	{
		constexpr double Largest = std::numeric_limits<std::int32_t>::max();
		Result.Tenths[Axis++] = std::int32_t(std::llround(std::clamp(V * 10, -Largest, Largest)));
	}
	return Result;
}

std::uint32_t Crc32(std::span<const std::uint8_t> Data)
{
	std::uint32_t C = ~0u;
	for (const std::uint8_t B : Data)
	{
		C = CrcTable[(C ^ B) & 0xFF] ^ (C >> 8);
	}
	return ~C;
}

void ByteWriter::Float(double V)
{
	if (V != V)
	{
		Varint(NoNumber);
		return;
	}
	constexpr double Largest = std::numeric_limits<double>::max();
	V = std::clamp(V, -Largest, Largest);
	const bool bMinusZero = V == 0 && std::signbit(V);
	const bool bFloat32 = std::fabs(V) <= double(std::numeric_limits<float>::max()) && double(float(V)) == V;
	// A scaled number of 31 bits is no longer than a raw float; a longer one only beats a raw double.
	const double Limit = bFloat32 ? 0x1p31 : 0x1p53;
	for (std::uint64_t Tag = Scale1; Tag <= Scale1000 && !bMinusZero; ++Tag)
	{
		const double Scaled = V * Scales[Tag];
		if (std::fabs(Scaled) >= Limit)
		{
			break;
		}
		const std::int64_t N = std::llround(Scaled);
		if (double(N) / Scales[Tag] == V)
		{
			Varint(ZigZag(N) << 3 | Tag);
			return;
		}
	}
	if (bFloat32)
	{
		Varint(Raw32);
		U32(std::bit_cast<std::uint32_t>(float(V)));
		return;
	}
	Varint(Raw64);
	U64(std::bit_cast<std::uint64_t>(V));
}

Value ByteReader::Float()
{
	const std::uint64_t Head = Varint();
	double V = 0;
	switch (Head & 7)
	{
	case Scale1: case Scale10: case Scale100: case Scale1000:
		V = double(UnZigZag(Head >> 3)) / Scales[Head & 7];
		break;
	case Raw32:
		V = std::bit_cast<float>(U32());
		break;
	case Raw64:
		V = std::bit_cast<double>(U64());
		break;
	default:
		return {};
	}
	return bOk && std::isfinite(V) ? Value::OfFloat(V) : Value();
}

std::uint64_t ByteReader::Varint()
{
	std::uint64_t V = 0;
	for (int Shift = 0; Shift < 64; Shift += 7)
	{
		const std::uint8_t B = U8();
		V |= std::uint64_t(B & 0x7F) << Shift;
		if (!(B & 0x80))
		{
			return bOk && (Shift < 63 || B <= 1) ? V : (Fail(), 0);
		}
	}
	Fail();
	return 0;
}

std::string_view ByteReader::Text()
{
	const std::uint64_t Size = Varint();
	if (Size > Left())
	{
		Fail();
		return {};
	}
	const std::string_view V(reinterpret_cast<const char*>(Data.data()) + At, std::size_t(Size));
	At += std::size_t(Size);
	return V;
}

std::uint64_t ByteReader::Fixed(int Count)
{
	std::uint64_t V = 0;
	if (Need(std::size_t(Count)))
	{
		for (int I = 0; I < Count; ++I)
		{
			V |= std::uint64_t(Data[At++]) << (8 * I);
		}
	}
	return V;
}

namespace
{
/** Bytes in the valid UTF-8 character that starts here, or 0. */
std::size_t CharacterSize(std::string_view T, std::size_t At)
{
	const auto Byte = [&](std::size_t I) { return At + I < T.size() ? std::uint8_t(T[At + I]) : std::uint8_t(0); };
	const std::uint8_t A = Byte(0), B = Byte(1);
	const auto Follows = [&](std::size_t I) { return (Byte(I) & 0xC0) == 0x80; };
	if (A < 0x80)
	{
		return 1;
	}
	if (A >= 0xC2 && A <= 0xDF)
	{
		return Follows(1) ? 2 : 0;
	}
	if ((A & 0xF0) == 0xE0)
	{
		const bool bAllowed = (A != 0xE0 || B >= 0xA0) && (A != 0xED || B < 0xA0); // not overlong, not a surrogate
		return bAllowed && Follows(1) && Follows(2) ? 3 : 0;
	}
	if (A >= 0xF0 && A <= 0xF4)
	{
		const bool bAllowed = (A != 0xF0 || B >= 0x90) && (A != 0xF4 || B < 0x90);
		return bAllowed && Follows(1) && Follows(2) && Follows(3) ? 4 : 0;
	}
	return 0;
}
}

std::string ValidText(std::string_view Text)
{
	std::string Result(Text);
	for (std::size_t At = 0; At < Text.size();)
	{
		const std::size_t Size = CharacterSize(Text, At);
		if (!Size)
		{
			std::replace_if(Result.begin(), Result.end(), [](char C) { return std::uint8_t(C) >= 0x80; }, '?');
			break;
		}
		At += Size;
	}
	return Result;
}

std::string_view ShortText(std::string_view Text, std::size_t Limit)
{
	if (Text.size() <= Limit)
	{
		return Text;
	}
	while (Limit > 0 && (std::uint8_t(Text[Limit]) & 0xC0) == 0x80)
	{
		--Limit;
	}
	return Text.substr(0, Limit);
}

char LowerCase(char C)
{
	return C >= 'A' && C <= 'Z' ? char(C + 32) : C;
}

std::string LowerCase(std::string_view Text)
{
	std::string Result(Text);
	for (char& C : Result)
	{
		C = LowerCase(C);
	}
	return Result;
}

bool SameText(std::string_view A, std::string_view B)
{
	return A.size() == B.size()
		&& std::equal(A.begin(), A.end(), B.begin(), [](char X, char Y) { return LowerCase(X) == LowerCase(Y); });
}
}
