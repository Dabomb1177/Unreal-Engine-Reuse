#include "BlackBoxTestTools.h"
#include "Core/BlackBoxFormat.h"
#include "Core/BlackBoxJson.h"

#include <bit>
#include <cmath>
#include <limits>

using namespace blackboxtest;

TEST(NumbersSurviveEncoding)
{
	Random R{1};
	std::vector<std::int64_t> Whole = {0, 1, -1, 127, 128, INT64_MAX, INT64_MIN};
	std::vector<double> Broken = {0.0, 0.1, -0.001, 12.5, 1e300, 5e-324, 1.0 / 3, double(1.0f / 3), 0x1p53, -0x1p31, 123456.789};
	for (int I = 0; I < 20000; ++I)
	{
		Whole.push_back(std::int64_t(R.Next()) >> R.Below(64));
		const double Any = std::bit_cast<double>(R.Next());
		Broken.push_back(std::isfinite(Any) ? Any : 0);
		Broken.push_back(double(R.Below(2000000) - 1000000) / 1000);
		Broken.push_back(double(float(R.Unit() * 1000)));
	}
	Bytes Data;
	ByteWriter Out(Data);
	for (const std::int64_t V : Whole)
	{
		Out.Signed(V);
		Out.Varint(std::uint64_t(V));
	}
	for (const double V : Broken)
	{
		Out.Float(V);
	}
	ByteReader In(Data);
	int Wrong = 0;
	for (const std::int64_t V : Whole)
	{
		Wrong += In.Signed() != V;
		Wrong += In.Varint() != std::uint64_t(V);
	}
	for (const double V : Broken)
	{
		const Value Read = In.Float();
		Wrong += Read.Type != Kind::Float || std::bit_cast<std::uint64_t>(Read.Float) != std::bit_cast<std::uint64_t>(V);
	}
	EXPECT_EQ(Wrong, 0);
	EXPECT(In.Ok() && In.Left() == 0);
}

TEST(CommonNumbersAreShort)
{
	const auto Size = [](double V)
	{
		Bytes Data;
		ByteWriter(Data).Float(V);
		return Data.size();
	};
	EXPECT_EQ(Size(5), 1u);
	EXPECT_EQ(Size(16.6), 2u);
	EXPECT_EQ(Size(-1234.5), 3u);
	EXPECT_EQ(Size(double(0.3f)), 5u);
	EXPECT_EQ(Size(1.0 / 3), 9u);
	EXPECT_EQ(Size(std::nan("")), 1u);
}

TEST(EveryCutOfANumberIsNoticed)
{
	for (const double V : {5.0, double(0.3f), 1.0 / 3})
	{
		Bytes Data;
		ByteWriter(Data).Float(V);
		for (std::size_t Cut = 0; Cut < Data.size(); ++Cut)
		{
			ByteReader In{std::span<const std::uint8_t>(Data).first(Cut)};
			In.Float();
			EXPECT(!In.Ok());
		}
	}
	const Bytes Endless(20, 0xFF);
	ByteReader In(Endless);
	In.Varint();
	EXPECT(!In.Ok());
}

TEST(ChecksumIsTheUsualCrc32)
{
	const std::string Text = "123456789"; // zlib.crc32 of this is well known
	EXPECT_EQ(Crc32(Bytes(Text.begin(), Text.end())), 0xCBF43926u);
}

TEST(TextIsAlwaysValid)
{
	EXPECT_EQ(ValidText("Zoë 僵尸 🧟"), std::string("Zoë 僵尸 🧟"));
	EXPECT_EQ(ValidText("a\xC3"), std::string("a?"));
	EXPECT_EQ(ValidText("\xED\xA0\x80"), std::string("???")); // half of a surrogate pair
	EXPECT_EQ(ValidText("\xC0\xAF"), std::string("??"));       // overlong
	EXPECT_EQ(ShortText("ab🧟", 4), std::string_view("ab"));
	EXPECT_EQ(ShortText("abc", 3), std::string_view("abc"));
}

TEST(PersonalDataIsRemoved)
{
	const std::vector<std::string> Players = {"Ann", "Bob Smith"};
	const auto Cleaned = [&](std::string_view Text) { return Scrub(Text, Players); };
	EXPECT_EQ(Cleaned("Connection from 192.168.1.20:7777 lost"), std::string("Connection from <address> lost"));
	EXPECT_EQ(Cleaned("[fe80::1ff:fe23:4567:890a%3]:7777"), std::string("[<address>%3]:7777"));
	EXPECT_EQ(Cleaned("peer 2001:0db8:85a3:0000:0000:8a2e:0370:7334."), std::string("peer <address>."));
	EXPECT_EQ(Cleaned("C:\\Users\\Bob The Builder\\Game\\a.uasset"), std::string("C:\\Users\\<user>\\Game\\a.uasset"));
	EXPECT_EQ(Cleaned("open /home/ann/x failed"), std::string("open /home/<user>/x failed"));
	EXPECT_EQ(Cleaned("mail me@example.com now"), std::string("mail <mail> now"));
	EXPECT_EQ(Cleaned("steam 76561198000000001 left"), std::string("steam <account> left"));
	EXPECT_EQ(Cleaned("id 0002a7c1b2d3e4f5061728394a5b6c7d"), std::string("id <account>"));
	EXPECT_EQ(Cleaned("ann hit bob smith, Annex stays"), std::string("<player> hit <player>, Annex stays"));
	// Ordinary log text stays readable.
	for (const char* Text : {"UFace::Add at 12:30:15", "version 5.9.0", "Face::Add(3)", "ratio 1.25.3", "took 12.5 ms", "a::b::c",
		"LogNet: actor BP_Zombie_C_41 at X=100.000 Y=-20.500"})
	{
		EXPECT_EQ(Cleaned(Text), std::string(Text));
	}
}

TEST(NamesAreSafeInQueries)
{
	EXPECT_EQ(CleanName("Round Started!"), std::string("Round_Started_"));
	EXPECT_EQ(CleanName("2fast"), std::string("_2fast"));
	EXPECT_EQ(CleanName(""), std::string("_"));
	EXPECT_EQ(CleanName(std::string(500, 'a')).size(), 64u);
}

TEST(ClocksReadLikeClocks)
{
	EXPECT_EQ(Clock(750'250'000), std::string("12:30.250"));
	EXPECT_EQ(Clock(3'723'000'000), std::string("1:02:03.000"));
	EXPECT_EQ(Clock(-1'500'000), std::string("-0:01.500"));
	EXPECT_EQ(Clock(999), std::string("0:00.000"));
}
