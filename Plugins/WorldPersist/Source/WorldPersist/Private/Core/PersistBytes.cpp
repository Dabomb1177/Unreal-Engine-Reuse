#include "Core/PersistBytes.h"

#include <array>
#include <string>

namespace reuse::worldpersist
{
static_assert(std::endian::native == std::endian::little, "saves are little-endian");

namespace
{
/** Tables for the usual CRC-32, eight bytes at a time. */
constexpr std::array<std::array<std::uint32_t, 256>, 8> MakeCrcTables()
{
	std::array<std::array<std::uint32_t, 256>, 8> Tables{};
	for (std::uint32_t I = 0; I < 256; ++I)
	{
		std::uint32_t C = I;
		for (int Bit = 0; Bit < 8; ++Bit)
		{
			C = (C >> 1) ^ ((C & 1) ? 0xEDB88320u : 0u);
		}
		Tables[0][I] = C;
	}
	for (std::size_t T = 1; T < 8; ++T)
	{
		for (std::size_t I = 0; I < 256; ++I)
		{
			Tables[T][I] = (Tables[T - 1][I] >> 8) ^ Tables[0][Tables[T - 1][I] & 0xFF];
		}
	}
	return Tables;
}

constexpr auto CrcTables = MakeCrcTables();

std::string FoldCase(std::string_view Name)
{
	std::string Folded(Name);
	for (char& C : Folded)
	{
		if (C >= 'A' && C <= 'Z')
		{
			C = static_cast<char>(C - 'A' + 'a');
		}
	}
	return Folded;
}
}

std::uint32_t Crc32(const void* Data, std::size_t Size)
{
	const std::uint8_t* P = static_cast<const std::uint8_t*>(Data);
	std::uint32_t C = 0xFFFFFFFFu;
	for (; Size >= 8; Size -= 8, P += 8)
	{
		std::uint32_t Low, High;
		std::memcpy(&Low, P, 4);
		std::memcpy(&High, P + 4, 4);
		Low ^= C;
		C = CrcTables[7][Low & 0xFF] ^ CrcTables[6][(Low >> 8) & 0xFF] ^ CrcTables[5][(Low >> 16) & 0xFF]
			^ CrcTables[4][Low >> 24] ^ CrcTables[3][High & 0xFF] ^ CrcTables[2][(High >> 8) & 0xFF]
			^ CrcTables[1][(High >> 16) & 0xFF] ^ CrcTables[0][High >> 24];
	}
	for (; Size > 0; --Size, ++P)
	{
		C = (C >> 8) ^ CrcTables[0][(C ^ *P) & 0xFF];
	}
	return ~C;
}

std::uint64_t Hash64(const void* Data, std::size_t Size, std::uint64_t Seed)
{
	// MurmurHash64A.
	constexpr std::uint64_t M = 0xC6A4A7935BD1E995ull;
	const std::uint8_t* P = static_cast<const std::uint8_t*>(Data);
	std::uint64_t H = Seed ^ (Size * M);
	for (; Size >= 8; Size -= 8, P += 8)
	{
		std::uint64_t K;
		std::memcpy(&K, P, 8);
		K *= M;
		K ^= K >> 47;
		H = (H ^ (K * M)) * M;
	}
	if (Size > 0)
	{
		std::uint64_t K = 0;
		std::memcpy(&K, P, Size);
		H = (H ^ K) * M;
	}
	H ^= H >> 47;
	H *= M;
	return H ^ (H >> 47);
}

NameId MakeNameId(std::string_view Name)
{
	const std::uint64_t H = MakeLongId(Name);
	const NameId Id = static_cast<NameId>(H ^ (H >> 32));
	return Id ? Id : 1;
}

std::uint64_t MakeLongId(std::string_view Name)
{
	const std::string Folded = FoldCase(Name);
	const std::uint64_t H = Hash64(Folded.data(), Folded.size());
	return H ? H : 1;
}

ObjectId ObjectId::FromName(std::string_view Group, std::string_view Name)
{
	// The zero byte keeps ("ab", "c") and ("a", "bc") apart.
	std::string Whole = FoldCase(Group);
	Whole.push_back('\0');
	Whole += FoldCase(Name);
	ObjectId Id{Hash64(Whole.data(), Whole.size(), 0x9E3779B97F4A7C15ull), Hash64(Whole.data(), Whole.size(), 0xD1B54A32D192ED03ull)};
	Id.A |= Id.IsNull() ? 1 : 0;
	return Id;
}

void ByteWriter::Varint(std::uint64_t V)
{
	for (; V >= 0x80; V >>= 7)
	{
		Target.push_back(static_cast<std::uint8_t>(V) | 0x80);
	}
	Target.push_back(static_cast<std::uint8_t>(V));
}

void ByteWriter::Raw(const void* Data, std::size_t Size)
{
	const std::uint8_t* P = static_cast<const std::uint8_t*>(Data);
	Target.insert(Target.end(), P, P + Size);
}

std::uint8_t ByteReader::U8()
{
	const std::span<const std::uint8_t> From = Raw(1);
	return From.empty() ? std::uint8_t(0) : From[0];
}

std::uint64_t ByteReader::Varint()
{
	std::uint64_t V = 0;
	for (int Shift = 0; Shift < 64; Shift += 7)
	{
		const std::uint8_t Byte = U8();
		if (Shift == 63 && Byte > 1)
		{
			break;
		}
		V |= std::uint64_t(Byte & 0x7F) << Shift;
		if (Byte < 0x80)
		{
			if (Byte == 0 && Shift > 0)
			{
				break;
			}
			return bFailed ? 0 : V;
		}
	}
	Fail();
	return 0;
}

std::int64_t ByteReader::Signed()
{
	const std::uint64_t V = Varint();
	return static_cast<std::int64_t>((V >> 1) ^ (0 - (V & 1)));
}

std::span<const std::uint8_t> ByteReader::Raw(std::uint64_t Size)
{
	if (bFailed || Size > Left())
	{
		Fail();
		return {};
	}
	const std::span<const std::uint8_t> Part = Source.subspan(At, static_cast<std::size_t>(Size));
	At += static_cast<std::size_t>(Size);
	return Part;
}

std::string_view ByteReader::Text()
{
	const std::span<const std::uint8_t> Part = Sized();
	return {reinterpret_cast<const char*>(Part.data()), Part.size()};
}
}
