#include "RandomValues.h"

#include "Core/PersistDelta.h"

#include <cmath>
#include <limits>

using namespace reuse::worldpersist;
using namespace reuse::worldpersist::testing;

namespace
{
/** Sends a finished value through a sink, as the game layer does with live objects. */
void Walk(const Value& V, ValueSink& Sink)
{
	switch (V.Type())
	{
	case ValueType::Null: Sink.Leaf({}); break;
	case ValueType::Bool: Sink.Bool(*V.As<bool>()); break;
	case ValueType::Int: Sink.Int(*V.As<std::int64_t>()); break;
	case ValueType::Float: Sink.Float(*V.As<float>()); break;
	case ValueType::Double: Sink.Double(*V.As<double>()); break;
	case ValueType::String: Sink.String(*V.As<std::string>()); break;
	case ValueType::Raw: Sink.Raw(*V.As<Bytes>()); break;
	case ValueType::Ref: Sink.Ref(*V.As<ObjectId>()); break;
	case ValueType::Array:
		Sink.BeginArray();
		for (const Value& Element : *V.As<ValueArray>())
		{
			Walk(Element, Sink);
		}
		Sink.EndArray();
		break;
	case ValueType::Struct:
		Sink.BeginStruct();
		for (const Field& F : V.Fields())
		{
			Sink.Key(F.Name);
			Walk(F.Content, Sink);
		}
		Sink.EndStruct();
		break;
	}
}

Value Text(std::string_view T) { return Value::MakeString(T); }
}

TEST(ChecksumsAndIdsNeverChange)
{
	// Saves on players' disks depend on these exact numbers.
	EXPECT_EQ(Crc32("123456789", 9), 0xCBF43926u);
	EXPECT_EQ(Hash64("persist", 7), 0x2b3e9a0a6084e61eull);
	EXPECT_EQ(MakeNameId("Health"), MakeNameId("hEALTH"));
	EXPECT_EQ(MakeNameId("Health"), 0x52f5788u);
	EXPECT(ObjectId::FromName("ab", "c") != ObjectId::FromName("a", "bc"));
	EXPECT(ObjectId::FromName("/Game/Map", "Door_1") == ObjectId::FromName("/game/map", "door_1"));
}

TEST(EveryValueSurvivesEncoding)
{
	Random Dice(1);
	std::size_t Total = 0;
	for (int I = 0; I < 20000; ++I)
	{
		const Value V = RandomValue(Dice);
		Bytes Encoded;
		EXPECT(Encode(V, Encoded));
		ByteReader From(Encoded);
		Value Back;
		EXPECT(Decode(From, Back) && From.Finished());
		EXPECT(Back == V);
		Total += Encoded.size();
	}
	std::printf("  %zu bytes on average\n", Total / 20000);
}

TEST(CompactFormSharesTypes)
{
	ValueArray Numbers;
	for (int I = 0; I < 3; ++I)
	{
		Numbers.push_back(Value::MakeDouble(I));
	}
	Bytes Encoded;
	EXPECT(Encode(Value::MakeArray(Numbers), Encoded));
	EXPECT_EQ(Encoded.size(), 3u + 24u); // A location: three doubles and three bytes around them.
}

TEST(HostileBytesAreRefusedOrMeanExactlyOneThing)
{
	Random Dice(2);
	std::size_t Accepted = 0;
	for (int I = 0; I < 60000; ++I)
	{
		Bytes Encoded;
		if (Dice.Chance(80))
		{
			EXPECT(Encode(RandomValue(Dice), Encoded));
			for (std::uint64_t Hit = 0, Hits = 1 + Dice.Below(3); Hit < Hits && !Encoded.empty(); ++Hit)
			{
				const std::size_t At = Dice.Below(Encoded.size());
				switch (Dice.Below(3))
				{
				case 0: Encoded[At] = static_cast<std::uint8_t>(Dice.Next()); break;
				case 1: Encoded.resize(At); break;
				default: Encoded.insert(Encoded.begin() + static_cast<std::ptrdiff_t>(At), static_cast<std::uint8_t>(Dice.Below(12)));
				}
			}
		}
		else
		{
			for (std::uint64_t N = Dice.Below(60); N > 0; --N)
			{
				Encoded.push_back(static_cast<std::uint8_t>(Dice.Below(Dice.Chance(50) ? 12 : 256)));
			}
		}
		ByteReader From(Encoded);
		Value V;
		if (Decode(From, V))
		{
			++Accepted;
			Bytes Again;
			EXPECT(Encode(V, Again));
			const std::size_t Used = From.Position();
			EXPECT(Again.size() == Used && std::equal(Again.begin(), Again.end(), Encoded.begin()));
		}
		else
		{
			EXPECT(V.IsNull());
		}
	}
	std::printf("  %zu of 60000 mutated values were still valid\n", Accepted);
	EXPECT(Accepted > 1000);
}

TEST(SmallFilesCannotAskForMuchMemory)
{
	const auto Refuses = [](const Bytes& Encoded, const ValueLimits& Limits = {})
	{
		ByteReader From(Encoded);
		Value V;
		return !Decode(From, V, Limits);
	};
	const std::uint8_t ArrayType = static_cast<std::uint8_t>(ValueType::Array);
	EXPECT(Refuses(Bytes(100000, ArrayType))); // Arrays in arrays in arrays...
	Bytes Deep;
	for (int I = 0; I < 1000; ++I)
	{
		Deep.insert(Deep.end(), {ArrayType, 0xFF, 1});
	}
	Deep.push_back(0);
	EXPECT(Refuses(Deep));
	EXPECT(Refuses({ArrayType, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 1})); // 2^64 elements.
	EXPECT(Refuses({ArrayType, 0, 5}));    // Five nulls in no space at all.
	EXPECT(Refuses({ArrayType, 2, 0}));    // Not the shortest form of an empty array.
	EXPECT(Refuses({static_cast<std::uint8_t>(ValueType::String), 0x7F, 'a'}));
	EXPECT(Refuses({static_cast<std::uint8_t>(ValueType::Int), 0x80, 0}));

	Bytes Wide{ArrayType, 0xFF};
	ByteWriter To(Wide);
	To.Varint(5000);
	Wide.resize(Wide.size() + 5000, 0);
	EXPECT(Refuses(Wide, {24, 4999}));
	EXPECT(!Refuses(Wide));

	// The writer keeps to the same limits, so it cannot make a file the reader refuses.
	Value V;
	for (int I = 0; I < 25; ++I)
	{
		V = Value::MakeArray({V});
	}
	Bytes Target{7};
	EXPECT(!Encode(V, Target));
	EXPECT_EQ(Target.size(), 1u);
}

TEST(ConversionsAreExactOrRefused)
{
	const auto To = [](const Value& V, ValueType Type) { Value R; return Convert(V, Type, R) ? R : Value(); };
	constexpr double Huge = 1e300;
	EXPECT(To(Value::MakeInt(5), ValueType::Double) == Value::MakeDouble(5));
	EXPECT(To(Value::MakeDouble(-2.5), ValueType::Int) == Value::MakeInt(-3));
	EXPECT(To(Value::MakeDouble(Huge), ValueType::Int) == Value::MakeInt(std::numeric_limits<std::int64_t>::max()));
	EXPECT(To(Value::MakeDouble(-Huge), ValueType::Int) == Value::MakeInt(std::numeric_limits<std::int64_t>::min()));
	EXPECT(To(Value::MakeDouble(Huge), ValueType::Float) == Value::MakeFloat(std::numeric_limits<float>::max()));
	EXPECT(To(Value::MakeDouble(std::nan("")), ValueType::Int).IsNull());
	EXPECT(To(Value::MakeDouble(std::nan("")), ValueType::Bool).IsNull());
	EXPECT(To(Text("42"), ValueType::Int) == Value::MakeInt(42));
	EXPECT(To(Text("4.25"), ValueType::Double) == Value::MakeDouble(4.25));
	EXPECT(To(Text("true"), ValueType::Bool) == Value::MakeBool(true));
	for (const char* Bad : {"", "abc", "4x", "nan", "inf", "0x10", "1e999", " 5"})
	{
		EXPECT(To(Text(Bad), ValueType::Double).IsNull());
	}
	EXPECT(To(Value::MakeRef({1, 2}), ValueType::Int).IsNull());
	Random Dice(3);
	for (int I = 0; I < 5000; ++I)
	{
		const Value N = Value::MakeInt(static_cast<std::int64_t>(Dice.Next()));
		EXPECT(To(To(N, ValueType::String), ValueType::Int) == N);
		const double D = std::bit_cast<double>(Dice.Next());
		EXPECT(!std::isfinite(D) || To(To(Value::MakeDouble(D), ValueType::String), ValueType::Double) == Value::MakeDouble(D)
			|| D == std::trunc(D)); // Whole numbers come back through Int.
	}
}

TEST(SinksSeeEveryChange)
{
	Random Dice(4);
	TreeSink Tree;
	FingerprintSink Print;
	for (int I = 0; I < 5000; ++I)
	{
		const Value V = RandomStruct(Dice);
		Walk(V, Tree);
		EXPECT(Tree.Take() == V);
		Walk(V, Print);
		const std::uint64_t First = Print.Take();
		Walk(V, Print);
		EXPECT_EQ(Print.Take(), First);
		const Value Other = Mutate(Dice, V);
		Walk(Other, Print);
		EXPECT((Print.Take() == First) == (Other == V));
	}
}

TEST(DeltasRebuildExactlyWhatWasThere)
{
	Random Dice(5);
	std::size_t Full = 0, Small = 0;
	for (int I = 0; I < 20000; ++I)
	{
		const Value Base = RandomStruct(Dice);
		const Value Current = Dice.Chance(70) ? Mutate(Dice, Base) : RandomStruct(Dice);
		const Value Delta = MakeDelta(Current, Base);
		EXPECT(ApplyDelta(Base, Delta) == Current);
		EXPECT(Delta.Fields().empty() == (Current == Base));
		Bytes A, B;
		Encode(Current, A);
		Encode(Delta, B);
		Full += A.size();
		Small += B.size();
	}
	std::printf("  deltas take %zu%% of the full size\n", Small * 100 / Full);
}

TEST(FieldsOfOtherVersionsAreKept)
{
	Random Dice(6);
	for (int I = 0; I < 10000; ++I)
	{
		// The game knows Known. The file was written by a game that had more fields.
		const Value Known = RandomStruct(Dice);
		Value Saved = Mutate(Dice, Known);
		const NameId Extra = MakeNameId("FromTheFuture");
		Saved.Set(Extra, RandomValue(Dice));
		const Value Unknown = UnknownFields(Saved, Known);
		EXPECT(Unknown.Find(Extra) != nullptr);

		const Value Current = Mutate(Dice, Known);
		Value Delta = MakeDelta(Current, Known);
		KeepFields(Delta, Unknown);
		EXPECT(Delta.Find(Extra) && *Delta.Find(Extra) == *Saved.Find(Extra));
		// Known fields are not affected by what is carried along.
		const Value Loaded = ApplyDelta(Known, Delta);
		for (const Field& F : Current.Fields())
		{
			const Value* Now = Loaded.Find(F.Name);
			EXPECT(Now && UnknownFields(F.Content, *Now).Fields().empty());
		}
	}
}

TEST(ReturningPlayersKeepBothSidesOfTheirProgress)
{
	const NameId Money = MakeNameId("Money"), Best = MakeNameId("BestRound"), Unlocks = MakeNameId("Unlocks"),
		Name = MakeNameId("Nick"), Ready = MakeNameId("bReady"), Fast = MakeNameId("BestTime");
	const auto Make = [&](std::int64_t M, std::int64_t B, std::vector<const char*> U, const char* N, bool R, double F)
	{
		Value V = Value::MakeStruct();
		ValueArray List;
		for (const char* Each : U)
		{
			List.push_back(Text(Each));
		}
		V.Set(Money, Value::MakeInt(M));
		V.Set(Best, Value::MakeInt(B));
		V.Set(Unlocks, Value::MakeArray(List));
		V.Set(Name, Text(N));
		V.Set(Ready, Value::MakeBool(R));
		V.Set(Fast, Value::MakeDouble(F));
		return V;
	};
	const MergeRules Rules{{Money, MergeRule::Add}, {Best, MergeRule::Most}, {Fast, MergeRule::Least},
		{Unlocks, MergeRule::Union}, {Ready, MergeRule::Live}};
	const Value Base = Make(100, 0, {}, "", false, 999);
	const Value Saved = Make(750, 12, {"Pistol", "Rifle"}, "Ann", true, 80);
	const Value Live = Make(130, 14, {"Rifle", "Knife"}, "", false, 95);
	EXPECT(MergeStructs(Base, Saved, Live, Rules) == Make(780, 14, {"Pistol", "Rifle", "Knife"}, "Ann", false, 80));
	// Nothing saved, or nothing gained: the other side stays as it is.
	EXPECT(MergeStructs(Base, Base, Live, Rules) == Live);
	const Value Same = MergeStructs(Base, Saved, Base, Rules);
	EXPECT(*Same.Find(Money) == *Saved.Find(Money) && *Same.Find(Name) == *Saved.Find(Name));

	const auto Sum = [&](std::int64_t B, std::int64_t S, std::int64_t L)
	{
		Value Vb, Vs, Vl;
		Vb.Set(Money, Value::MakeInt(B));
		Vs.Set(Money, Value::MakeInt(S));
		Vl.Set(Money, Value::MakeInt(L));
		return *MergeStructs(Vb, Vs, Vl, Rules).Find(Money)->As<std::int64_t>();
	};
	constexpr std::int64_t Most = std::numeric_limits<std::int64_t>::max(), Least = std::numeric_limits<std::int64_t>::min();
	EXPECT_EQ(Sum(0, Most, Most), Most);
	EXPECT_EQ(Sum(0, Least, Least), Least);
	EXPECT_EQ(Sum(Least, 0, Most), Most);
	EXPECT_EQ(Sum(100, 50, 40), -10); // Spending counts too.
}

TEST(MoneyThatWasCopiedToANewPlayerStateIsNotCountedTwice)
{
	const NameId Money = MakeNameId("Money");
	const auto Result = [Money](std::int64_t Default, std::int64_t Saved, std::int64_t Live)
	{
		Value B, S, L;
		B.Set(Money, Value::MakeInt(Default));
		S.Set(Money, Value::MakeInt(Saved));
		L.Set(Money, Value::MakeInt(Live));
		return *MergeStructs(B, S, L, {{Money, MergeRule::AddOnce}}).Find(Money)->As<std::int64_t>();
	};
	EXPECT_EQ(Result(0, 50, 50), 50); // The engine copied it along on a map change.
	EXPECT_EQ(Result(0, 50, 60), 60); // Copied, and then something was earned.
	EXPECT_EQ(Result(0, 50, 0), 50);  // Not copied.
	EXPECT_EQ(Result(3, 1, 3), 1);    // Not copied, and less than the default: lives were lost.
	EXPECT_EQ(Result(3, 3, 4), 4);
}
