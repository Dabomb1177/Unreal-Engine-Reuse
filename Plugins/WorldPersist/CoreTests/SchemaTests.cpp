#include "RandomValues.h"

#include "Core/PersistSchema.h"

using namespace reuse::worldpersist;
using namespace reuse::worldpersist::testing;
using Outcome = SchemaRegistry::Outcome;

namespace
{
Value Text(std::string_view T) { return Value::MakeString(T); }
Value Int(std::int64_t V) { return Value::MakeInt(V); }

Value Fields(std::initializer_list<std::pair<const char*, Value>> All)
{
	Value V = Value::MakeStruct();
	for (const auto& [Name, Content] : All)
	{
		V.Set(MakeNameId(Name), Content);
	}
	return V;
}

struct Migrated
{
	Outcome Result;
	std::uint32_t Version;
	Value Content;
	std::string Why;
};

Migrated Run(const SchemaRegistry& Schema, const char* Type, std::uint32_t Version, Value Content)
{
	Migrated M{Outcome::Failed, Version, std::move(Content), {}};
	TypeId Id = MakeLongId(Type);
	M.Result = Schema.Migrate(Id, M.Version, M.Content, &M.Why);
	return M;
}

/** Four versions of a door, with every kind of step. */
void DescribeDoor(SchemaRegistry& Schema)
{
	Schema.Rename("Door", 1, "hp", "Health");
	Schema.Retype("Door", 1, "Health", ValueType::Double);
	Schema.Split("Door", 2, "Owner", {"First", "Last"}, " ");
	Schema.Drop("Door", 2, "Debug");
	Schema.Default("Door", 3, "X", Value::MakeDouble(0));
	Schema.Default("Door", 3, "Y", Value::MakeDouble(0));
	Schema.Merge("Door", 3, {"X", "Y"}, "Place.Offset", "");
	Schema.Custom("Door", 4, [Health = MakeNameId("Health")](Value& All)
	{
		// From points to a share of 200.
		if (Value* Found = All.Find(Health))
		{
			*Found = Value::MakeDouble(*Found->As<double>() / 200);
		}
		return true;
	});
}
}

TEST(AVersion1SaveReachesVersion5)
{
	SchemaRegistry Schema;
	DescribeDoor(Schema);
	EXPECT(Schema.Problems().empty());
	EXPECT_EQ(Schema.CurrentVersion(MakeLongId("door")), 5u);

	const Migrated Whole = Run(Schema, "Door", 1, Fields({{"hp", Int(150)}, {"Owner", Text("Ann Mary Lee")}, {"Debug", Int(1)},
		{"Y", Value::MakeDouble(7)}, {"Mystery", Text("kept")}}));
	EXPECT(Whole.Result == Outcome::Migrated);
	EXPECT_EQ(Whole.Version, 5u);
	EXPECT(Whole.Content == Fields({{"Health", Value::MakeDouble(0.75)}, {"First", Text("Ann")}, {"Last", Text("Mary Lee")},
		{"Place", Fields({{"Offset", Value::MakeArray({Value::MakeDouble(0), Value::MakeDouble(7)})}})}, {"Mystery", Text("kept")}}));

	// Saves hold only differences, so most fields are usually missing.
	const Migrated Sparse = Run(Schema, "Door", 1, Fields({{"Owner", Text("Bo")}}));
	EXPECT(Sparse.Result == Outcome::Migrated);
	EXPECT(Sparse.Content.Find(MakeNameId("Health")) == nullptr);
	EXPECT(*Sparse.Content.Find(MakeNameId("First")) == Text("Bo"));
	EXPECT(Sparse.Content.Find(MakeNameId("Last")) == nullptr);

	EXPECT(Run(Schema, "Door", 5, Fields({})).Result == Outcome::Current);
	EXPECT(Run(Schema, "Unregistered", 1, Fields({})).Result == Outcome::Current);
}

TEST(EveryStartingVersionLeadsToTheSameResult)
{
	SchemaRegistry Schema;
	DescribeDoor(Schema);
	Random Dice(8);
	for (int I = 0; I < 2000; ++I)
	{
		Value Start = Fields({});
		if (Dice.Chance(70)) Start.Set(MakeNameId("hp"), Int(static_cast<std::int64_t>(Dice.Below(500))));
		if (Dice.Chance(70)) Start.Set(MakeNameId("Owner"), Text(Dice.Chance(50) ? "One Two" : "One"));
		if (Dice.Chance(50)) Start.Set(MakeNameId("X"), Value::MakeDouble(static_cast<double>(Dice.Below(9))));
		if (Dice.Chance(50)) Start.Set(MakeNameId("Debug"), RandomValue(Dice));
		const Migrated Straight = Run(Schema, "Door", 1, Start);
		REQUIRE(Straight.Result == Outcome::Migrated);

		// A player who installs every update and saves in each must end up with the same data.
		Value Stepwise = Start;
		for (std::uint32_t Version = 1; Version < 5; ++Version)
		{
			SchemaRegistry Older; // The game as it was at Version + 1.
			if (Version >= 1) { Older.Rename("Door", 1, "hp", "Health"); Older.Retype("Door", 1, "Health", ValueType::Double); }
			if (Version >= 2) { Older.Split("Door", 2, "Owner", {"First", "Last"}, " "); Older.Drop("Door", 2, "Debug"); }
			if (Version >= 3) { Older.Default("Door", 3, "X", Value::MakeDouble(0)); Older.Default("Door", 3, "Y", Value::MakeDouble(0)); Older.Merge("Door", 3, {"X", "Y"}, "Place.Offset", ""); }
			const Migrated Step = Run(Version >= 4 ? Schema : Older, "Door", Version, Stepwise);
			REQUIRE(Step.Result == Outcome::Migrated && Step.Version == Version + 1);
			Stepwise = Step.Content;
		}
		EXPECT(Stepwise == Straight.Content);
	}
}

TEST(NewerOrBrokenDataIsNeverTouched)
{
	SchemaRegistry Schema;
	DescribeDoor(Schema);
	Schema.Unchanged("Gap", 1);
	Schema.Unchanged("Gap", 3);
	const auto Untouched = [&](const char* Type, std::uint32_t Version, const Value& Content, Outcome Expected, const char* Reason)
	{
		const Migrated M = Run(Schema, Type, Version, Content);
		EXPECT(M.Result == Expected && M.Version == Version && M.Content == Content);
		EXPECT(M.Why.find(Reason) != std::string::npos);
	};
	Untouched("Door", 6, Fields({{"Health", Text("?")}}), Outcome::Newer, "only knows version 5");
	Untouched("Door", 0xFFFFFFFF, Fields({}), Outcome::Newer, "only knows");
	Untouched("Door", 0, Fields({}), Outcome::Failed, "no version 0");
	Untouched("Unregistered", 0, Fields({}), Outcome::Failed, "no version 0");
	Untouched("Door", 1, Fields({{"hp", Text("lots")}}), Outcome::Failed, "change the type of Health");
	Untouched("Door", 1, Fields({{"hp", Int(1)}, {"Health", Int(2)}}), Outcome::Failed, "rename hp");
	Untouched("Door", 2, Fields({{"Owner", Int(3)}}), Outcome::Failed, "split Owner");
	Untouched("Gap", 1, Fields({{"A", Int(1)}}), Outcome::Failed, "no step leads on from version 2");
	EXPECT_EQ(Schema.Problems().size(), 1u);

	SchemaRegistry Partial;
	Partial.Merge("Door", 1, {"X", "Y"}, "Place", ",");
	const Migrated M = Run(Partial, "Door", 1, Fields({{"X", Int(1)}}));
	EXPECT(M.Result == Outcome::Failed && M.Why.find("Default") != std::string::npos);
	EXPECT(Run(Partial, "Door", 1, Fields({{"X", Int(1)}, {"Y", Value::MakeBool(true)}})).Content == Fields({{"Place", Text("1,true")}}));
	EXPECT(Run(Partial, "Door", 1, Fields({})).Result == Outcome::Migrated);
}

TEST(TypesAndObjectsCanBeRenamedAgainAndAgain)
{
	SchemaRegistry Schema;
	EXPECT(Schema.RenameType("Gate", "Portal"));
	EXPECT(Schema.RenameType("Door", "Gate"));
	EXPECT(!Schema.RenameType("Portal", "Door"));
	EXPECT(!Schema.RenameType("Portal", "Portal"));
	EXPECT(Schema.RenameType("Door", "Gate"));     // Saying it twice is fine.
	EXPECT(!Schema.RenameType("Door", "Window")); // Saying two things is not.
	Schema.Rename("Portal", 2, "Open", "bOpen");
	Schema.Unchanged("Portal", 1);
	const Migrated M = Run(Schema, "Door", 2, Fields({{"Open", Value::MakeBool(true)}}));
	EXPECT(M.Result == Outcome::Migrated);
	EXPECT(M.Content == Fields({{"bOpen", Value::MakeBool(true)}}));
	EXPECT(Schema.NameOf(Schema.ResolveType(MakeLongId("DOOR"))) == "Portal");

	Schema.Unchanged("Gate", 1);
	Schema.Unchanged("Gate", 0);
	EXPECT_EQ(Schema.Problems().size(), 2u);

	const ObjectId A{1, 1}, B{2, 2}, C{3, 3};
	EXPECT(Schema.RenameObject(A, B) && Schema.RenameObject(B, C));
	EXPECT(!Schema.RenameObject(C, A));
	EXPECT(Schema.ResolveObject(A) == C && Schema.ResolveObject(C) == C);
}

TEST(MigrationsSurviveNonsense)
{
	Random Dice(9);
	int Counts[4] = {};
	static const char* const Names[] = {"Health", "Name", "Inventory", "Owner", "Inventory.Health", "Owner.Tags", "Tags"};
	const auto Name = [&] { return Names[Dice.Below(std::size(Names))]; };
	for (int I = 0; I < 20000; ++I)
	{
		SchemaRegistry Schema;
		for (std::uint32_t Version = 1; Version < 4; ++Version)
		{
			switch (Dice.Below(6))
			{
			case 0: Schema.Rename("T", Version, Name(), Name()); break;
			case 1: Schema.Retype("T", Version, Name(), static_cast<ValueType>(Dice.Below(10))); break;
			case 2: Schema.Split("T", Version, Name(), {Name(), Name()}, Dice.Chance(50) ? "a" : ""); break;
			case 3: Schema.Merge("T", Version, {Name(), Name()}, Name(), Dice.Chance(50) ? "a" : ""); break;
			case 4: Schema.Default("T", Version, Name(), RandomValue(Dice)); break;
			default: Schema.Drop("T", Version, Name()); break;
			}
		}
		const Value Start = RandomStruct(Dice);
		const Migrated M = Run(Schema, "T", 1, Start);
		++Counts[static_cast<int>(M.Result)];
		EXPECT(M.Result == Outcome::Migrated ? M.Content.IsStruct() : M.Content == Start && !M.Why.empty());
	}
	EXPECT(Counts[1] > 1000 && Counts[3] > 1000);
}
