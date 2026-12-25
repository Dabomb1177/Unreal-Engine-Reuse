#pragma once

#include "SimDisk.h"

#include "Core/PersistValue.h"

namespace reuse::worldpersist::testing
{
inline NameId RandomName(Random& Dice)
{
	static const char* const Names[] = {"Health", "Ammo", "Name", "Inventory", "bOpen", "Owner", "Color", "Level", "Tags"};
	return MakeNameId(Names[Dice.Below(std::size(Names))]);
}

Value RandomStruct(Random& Dice, int Depth);

inline Value RandomValue(Random& Dice, int Depth = 3)
{
	switch (Dice.Below(Depth > 0 ? 12 : 8))
	{
	case 0: return Value::MakeBool(Dice.Chance(50));
	case 1: return Value::MakeInt(static_cast<std::int64_t>(Dice.Next()) >> Dice.Below(64));
	case 2: return Value::MakeFloat(static_cast<float>(Dice.Below(100)) / 4);
	case 3: return Value::MakeDouble(std::bit_cast<double>(Dice.Next())); // Includes NaN and infinity.
	case 4: return Value::MakeString(std::string(Dice.Below(12), static_cast<char>('a' + Dice.Below(26))));
	case 5: return Value::MakeBytes(Bytes(Dice.Below(12), static_cast<std::uint8_t>(Dice.Next())));
	case 6: return Value::MakeRef({Dice.Next(), Dice.Next()});
	case 7: return Value::MakeInt(static_cast<std::int64_t>(Dice.Below(4)));
	case 8:
	{
		ValueArray Mixed;
		for (std::uint64_t N = Dice.Below(4); N > 0; --N)
		{
			Mixed.push_back(Dice.Chance(10) ? Value() : RandomValue(Dice, Depth - 1));
		}
		return Value::MakeArray(std::move(Mixed));
	}
	case 9:
	{
		ValueArray Same;
		for (std::uint64_t N = Dice.Below(5); N > 0; --N)
		{
			Same.push_back(Value::MakeInt(static_cast<std::int64_t>(Dice.Below(1000))));
		}
		return Value::MakeArray(std::move(Same));
	}
	default: return RandomStruct(Dice, Depth - 1);
	}
}

/** Like the state of an object: a struct without null fields. */
inline Value RandomStruct(Random& Dice, int Depth = 3)
{
	Value V = Value::MakeStruct();
	for (std::uint64_t N = Dice.Below(6); N > 0; --N)
	{
		V.Set(RandomName(Dice), RandomValue(Dice, Depth));
	}
	return V;
}

/** A struct with zero to three differences. */
inline Value Mutate(Random& Dice, Value V)
{
	for (std::uint64_t N = Dice.Below(4); N > 0; --N)
	{
		const NameId Name = RandomName(Dice);
		Value* Inner = V.Find(Name);
		if (Inner && Inner->IsStruct() && Dice.Chance(70))
		{
			*Inner = Mutate(Dice, *Inner);
		}
		else if (Dice.Chance(25))
		{
			V.Remove(Name);
		}
		else
		{
			V.Set(Name, RandomValue(Dice, 2));
		}
	}
	return V;
}
}
