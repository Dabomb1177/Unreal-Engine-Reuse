#include "RandomValues.h"

#include "Core/PersistSlots.h"
#include "Core/PersistWorld.h"

#include <chrono>
#include <set>

using namespace reuse::worldpersist;
using namespace reuse::worldpersist::testing;
using Status = Registration::Status;
using Presence = PersistentWorld::Presence;

namespace
{
const NameId Gold = MakeNameId("Gold"), Label = MakeNameId("Label"), Link = MakeNameId("Link");
const TypeId ThingType = MakeLongId("/Script/Game.Thing");

PartList OnePart(Value Fields, TypeId Type = ThingType, NameId Slot = 0)
{
	return {{Slot, Type, 1, false, std::move(Fields)}};
}

Value GoldOnly(std::int64_t Amount)
{
	Value V = Value::MakeStruct();
	V.Set(Gold, Value::MakeInt(Amount));
	return V;
}

ObjectInfo Placed(std::uint64_t N, std::uint64_t Level = 1)
{
	return {{Level, N}, Scope::World, ObjectKind::Placed, Tracking::Explicit, Level, 0};
}

/** Takes a whole cut in one go, with everything read through Look. */
template <class F> ChangeSet TakeCut(PersistentWorld& World, F&& Look)
{
	World.BeginGather();
	World.BeginCut();
	ChangeSet Changes;
	Handle H = 0;
	while (World.Next(H))
	{
		Look(H);
	}
	EXPECT(World.EndCut(Changes));
	return Changes;
}

/** What a game would be told for an object after everything so far was saved and loaded again. */
struct Reloaded
{
	SchemaRegistry Schema;
	PersistentWorld World{Schema};
	explicit Reloaded(const StateMap& State) { World.Load(Scope::World, State); }
};
}

TEST(OnlyDifferencesFromTheDefaultAreStored)
{
	SchemaRegistry Schema;
	PersistentWorld World(Schema);
	World.LearnName("/Script/Game.Thing");
	std::map<Handle, std::int64_t> Amounts;
	for (std::uint64_t N = 1; N <= 10; ++N)
	{
		const Registration R = World.Register(Placed(N), OnePart(GoldOnly(5)));
		EXPECT(R.Result == Status::New);
		Amounts[R.Object] = 5;
	}
	const auto Look = [&](Handle H) { EXPECT(World.Submit(H, OnePart(GoldOnly(Amounts[H])))); };
	EXPECT(TakeCut(World, Look).empty());

	const Handle First = Amounts.begin()->first;
	Amounts[First] = 6;
	World.MarkDirty(First);
	StateMap State;
	ChangeSet Changes = TakeCut(World, Look);
	EXPECT_EQ(Changes.size(), 2u); // The object and the name of its type.
	ApplyChanges(State, Changes);
	EXPECT(TakeCut(World, Look).empty());

	// Going back to the default removes the record.
	Amounts[First] = 5;
	World.MarkDirty(First);
	Changes = TakeCut(World, Look);
	EXPECT(Changes.size() == 1 && !Changes[0].What);
	ApplyChanges(State, Changes);

	// The default may change in an update: what a player never changed follows it.
	Reloaded Next(State);
	EXPECT(Next.World.Register(Placed(1), OnePart(GoldOnly(50))).Result == Status::New);
}

TEST(EachKindOfObjectIsRememberedInItsOwnWay)
{
	SchemaRegistry Schema;
	PersistentWorld World(Schema);
	const TypeId Barrel = World.LearnName("/Game/BP_Barrel.BP_Barrel_C");
	const ObjectInfo Door = Placed(1), Spawned{{9, 1}, Scope::World, ObjectKind::Spawned, Tracking::Explicit, 1, Barrel},
		Gone{{9, 2}, Scope::World, ObjectKind::Spawned, Tracking::Explicit, 1, Barrel},
		Pawn{{8, 1}, Scope::World, ObjectKind::Player, Tracking::Explicit, 1, 0};
	std::map<Handle, std::int64_t> Amounts;
	const Handle D = World.Register(Door, OnePart(GoldOnly(0))).Object;
	Amounts[World.Register(Spawned, OnePart(GoldOnly(0))).Object] = 0; // Stays at its defaults, and still has to come back.
	const Handle G = World.Register(Gone, OnePart(GoldOnly(0))).Object;
	const Handle P = World.Register(Pawn, OnePart(GoldOnly(0))).Object;
	Amounts[P] = 33;
	EXPECT(World.Locate(Door.Id) == Presence::Live);
	EXPECT(World.Register(Door, OnePart(GoldOnly(0))).Result == Status::Refused);
	EXPECT(World.Register({}, OnePart(GoldOnly(0))).Result == Status::Refused);

	StateMap State;
	const auto Look = [&](Handle H) { World.Submit(H, OnePart(GoldOnly(Amounts[H]))); };
	ApplyChanges(State, TakeCut(World, Look));
	EXPECT(World.Unregister(D, true));
	EXPECT(World.Unregister(G, true));
	EXPECT(World.Unregister(P, false)); // The player left.
	ApplyChanges(State, TakeCut(World, Look));

	// Handles of objects that are gone do nothing.
	EXPECT(!World.Unregister(D, true) && !World.MarkDirty(D) && !World.Submit(D, {}) && !World.IsLive(D) && !World.IsLive(0) && !World.IsLive(~0ull));

	Reloaded Next(State);
	EXPECT(Next.World.Register(Door, OnePart(GoldOnly(0))).Result == Status::Destroyed);
	EXPECT(Next.World.Locate(Door.Id) == Presence::Destroyed);
	EXPECT(Next.World.SpawnedIn(1) == std::vector<ObjectId>{Spawned.Id});
	EXPECT(Next.World.SpawnedIn(2).empty());
	ObjectRecord Record;
	EXPECT(Next.World.Read(Spawned.Id, Record));
	EXPECT(Next.World.NameOf(Record.Class) == "/Game/BP_Barrel.BP_Barrel_C");
	const Registration Back = Next.World.Register(Pawn, OnePart(GoldOnly(0)));
	REQUIRE(Back.Result == Status::Known && Back.Changes.size() == 1);
	EXPECT(Back.Changes[0].Fields == GoldOnly(33));
	EXPECT(Next.World.Unregister(Back.Object, true)); // Died: starts afresh.
	EXPECT(Next.World.Register(Pawn, OnePart(GoldOnly(0))).Result == Status::New);
}

TEST(AnOldTargetThatLeavesDoesNotComeBackIntoAClearedPointer)
{
	SchemaRegistry Schema;
	PersistentWorld World(Schema);
	const Handle Owner = World.Register(Placed(1), OnePart(GoldOnly(0))).Object;
	const Handle Old = World.Register(Placed(2), OnePart(GoldOnly(0))).Object;
	const Handle New = World.Register(Placed(3), OnePart(GoldOnly(0))).Object;
	World.SetReference(Owner, 100, Placed(2).Id);

	// The pointer now means the new target, which is destroyed before anybody looked. So it is null, for good.
	World.MarkDirty(Owner);
	EXPECT(World.LookBeforeLosing(true).empty());
	World.Unregister(New, true);
	EXPECT(World.LookBeforeLosing(false) == std::vector<Handle>{Owner});
	EXPECT(World.SeeNull(Owner, 100).IsNull());
	World.Unregister(Old, false);
	EXPECT(World.SeeNull(Owner, 100).IsNull());
}

TEST(AnObjectThatReturnsWithItsChangesIsStillComparedWithItsDefault)
{
	SchemaRegistry Schema;
	PersistentWorld World(Schema);
	const Handle First = World.Register(Placed(1), OnePart(GoldOnly(5))).Object;
	World.Submit(First, OnePart(GoldOnly(8)));
	const PartList Defaults = World.DefaultsOf(First);
	World.Unregister(First, false);
	EXPECT(World.DefaultsOf(First).empty());
	REQUIRE(Defaults.size() == 1 && Defaults[0].Fields == GoldOnly(5));

	const Registration Again = World.Register(Placed(1), Defaults);
	EXPECT(Again.Result == Status::Known && Again.Changes.at(0).Fields == GoldOnly(8));
	World.Submit(Again.Object, OnePart(GoldOnly(8)));
	EXPECT(World.Locate(Placed(1).Id) == Presence::Live);
	World.Unregister(Again.Object, false);
	EXPECT(World.Locate(Placed(1).Id) == Presence::Saved);
}

TEST(APlayerWhoReconnectsCannotBeSavedTwice)
{
	SchemaRegistry Schema;
	PersistentWorld World(Schema);
	const ObjectInfo Player{{8, 1}, Scope::Profile, ObjectKind::Player, Tracking::Explicit, 0, 0};
	const MergeRules Rules{{Gold, MergeRule::Add}};
	const PartList Defaults = OnePart(GoldOnly(100));
	const Handle Old = World.Register(Player, Defaults, &Defaults, Rules).Object;
	EXPECT(World.Submit(Old, OnePart(GoldOnly(700))));

	// The new connection arrives before the server noticed that the old one is dead, and already earned 5.
	const PartList Now = OnePart(GoldOnly(105));
	const Registration New = World.Register(Player, Defaults, &Now, Rules);
	REQUIRE(New.Result == Status::Known && New.Changes.size() == 1);
	EXPECT(New.Changes[0].Fields == GoldOnly(705));
	EXPECT(World.Submit(New.Object, OnePart(GoldOnly(650)))); // Spent 55.

	// Now the old connection times out. Its stale state must not win.
	EXPECT(!World.Submit(Old, OnePart(GoldOnly(700))));
	EXPECT(!World.Unregister(Old, false));
	EXPECT(World.Unregister(New.Object, false));
	EXPECT(World.Register(Player, Defaults).Changes[0].Fields == GoldOnly(650));
}

TEST(LoadingAWorldLeavesProfilesAlone)
{
	SchemaRegistry Schema;
	PersistentWorld World(Schema);
	const ObjectInfo Profile{{8, 1}, Scope::Profile, ObjectKind::Player, Tracking::Explicit, 0, 0};
	const Handle P = World.Register(Profile, OnePart(GoldOnly(0))).Object;
	const Handle D = World.Register(Placed(1), OnePart(GoldOnly(0))).Object;
	World.Submit(P, OnePart(GoldOnly(9)));
	World.Submit(D, OnePart(GoldOnly(9)));
	World.Load(Scope::World, {});
	EXPECT(World.IsLive(P) && !World.IsLive(D));
	const ChangeSet Changes = TakeCut(World, [](Handle) {});
	EXPECT(!Changes.empty());
	for (const Change& C : Changes)
	{
		EXPECT(C.Where.Space == ObjectSpace(Scope::Profile) || C.Where.Space == SharedSpace(Scope::Profile));
	}
}

TEST(ReferencesOutliveTheirTargetsAbsence)
{
	SchemaRegistry Schema;
	PersistentWorld World(Schema);
	const Handle A = World.Register(Placed(1), OnePart(GoldOnly(0))).Object;
	const Handle B = World.Register(Placed(2), OnePart(GoldOnly(0))).Object;
	const ObjectId Target{1, 3}, Never{1, 4};
	World.SetReference(A, 100, Target);
	World.SetReference(A, 101, Target);
	World.SetReference(A, 102, Never);
	World.SetReference(B, 100, Target);
	World.SetReference(B, 100, Target); // Again: still one.
	World.SetReference(B, 103, {});
	EXPECT((World.ReferencesTo(Target) == std::vector<Handle>{A, B}));
	EXPECT(World.GetReference(A, 101) == Target && World.SeeNull(A, 102) == Never);
	EXPECT(World.GetReference(B, 103).IsNull() && World.GetReference(77, 100).IsNull() && World.SeeNull(77, 100).IsNull());

	// Null while the target is not loaded still means the target. Null while it is there means nobody.
	EXPECT(World.SeeNull(A, 100) == Target);
	Handle T = World.Register(Placed(3), OnePart(GoldOnly(0))).Object;
	EXPECT(World.SeeNull(A, 100).IsNull());
	EXPECT((World.ReferencesTo(Target) == std::vector<Handle>{A, B}));
	World.Unregister(T, false);
	EXPECT(World.SeeNull(A, 100).IsNull() && World.SeeNull(A, 101) == Target);
	World.SetReference(A, 101, Never);
	EXPECT((World.ReferencesTo(Target) == std::vector<Handle>{B}));

	// Destroyed means gone for good, and owners that leave refer to nobody.
	T = World.Register(Placed(3), OnePart(GoldOnly(0))).Object;
	World.Unregister(T, true);
	EXPECT(World.ReferencesTo(Target).empty() && World.SeeNull(B, 100).IsNull());
	World.Unregister(A, false);
	EXPECT(World.ReferencesTo(Never).empty());
}

TEST(RecordsOfOtherVersionsSurviveThisOne)
{
	const NameId Future = MakeNameId("Future");
	SchemaRegistry NewSchema;
	NewSchema.Rename("/Script/Game.Thing", 1, "Coins", "Gold");
	PersistentWorld New(NewSchema);
	StateMap State;
	const Handle H = New.Register(Placed(1), OnePart(GoldOnly(0))).Object;
	Value Rich = GoldOnly(40);
	Rich.Set(Future, Value::MakeString("secret"));
	PartList Parts = OnePart(Rich);
	Parts.push_back({MakeNameId("NewComponent"), MakeLongId("NewType"), 1, false, GoldOnly(3)});
	EXPECT(New.Submit(H, Parts));
	ApplyChanges(State, TakeCut(New, [](Handle) {}));

	// An older game, where that type has version 1: it may look, but it never writes over the record.
	Reloaded Old(State);
	const Registration Frozen = Old.World.Register(Placed(1), OnePart(GoldOnly(0)));
	EXPECT(Frozen.Result == Status::Known && Frozen.bReadOnly && Frozen.Note.find("only knows version 1") != std::string::npos);
	EXPECT(!Old.World.Submit(Frozen.Object, OnePart(GoldOnly(99))));
	Old.World.Unregister(Frozen.Object, true);
	EXPECT(TakeCut(Old.World, [](Handle) {}).empty());

	// The same version without the new field and the new component: changes are saved, the rest is carried along.
	PersistentWorld Same(NewSchema);
	Same.Load(Scope::World, State);
	const Registration Known = Same.Register(Placed(1), OnePart(GoldOnly(0)));
	EXPECT(Known.Result == Status::Known && !Known.bReadOnly);
	EXPECT(Same.Submit(Known.Object, OnePart(GoldOnly(41))));
	ApplyChanges(State, TakeCut(Same, [](Handle) {}));
	ObjectRecord Record;
	EXPECT(Same.Read(Placed(1).Id, Record));
	REQUIRE(Record.Parts.size() == 2);
	const std::size_t Mine = Record.Parts[0].Slot == 0 ? 0 : 1;
	Rich.Set(Gold, Value::MakeInt(41));
	EXPECT(Record.Parts[Mine].Fields == Rich && Record.Parts[1 - Mine].Fields == GoldOnly(3));
}

TEST(OldSavesFollowRenamedTypesAndObjects)
{
	SchemaRegistry Before;
	PersistentWorld Old(Before);
	const TypeId OldClass = Old.LearnName("BP_Crate");
	const ObjectInfo Crate{{9, 1}, Scope::World, ObjectKind::Spawned, Tracking::Explicit, 1, OldClass};
	StateMap State;
	Value Pointing = Value::MakeStruct();
	Pointing.Set(MakeNameId("Coins"), Value::MakeInt(8));
	Pointing.Set(Link, Value::MakeArray({Value::MakeRef(Placed(1).Id)}));
	Old.Submit(Old.Register(Placed(1), OnePart(GoldOnly(0))).Object, OnePart(GoldOnly(5)));
	Old.Submit(Old.Register(Crate, OnePart(Value::MakeStruct(), OldClass)).Object, OnePart(Pointing, OldClass));
	Old.Unregister(Old.Register(Placed(3), OnePart(GoldOnly(0))).Object, true);
	ApplyChanges(State, TakeCut(Old, [](Handle) {}));

	SchemaRegistry After;
	After.RenameType("BP_Crate", "BP_Chest");
	After.Rename("BP_Chest", 1, "Coins", "Gold");
	After.RenameObject(Placed(1).Id, Placed(2).Id);
	After.RenameObject(Placed(3).Id, Placed(4).Id);
	PersistentWorld New(After);
	New.Load(Scope::World, State);
	ObjectRecord Record;
	REQUIRE(New.Read(Crate.Id, Record));
	EXPECT(New.NameOf(Record.Class) == "BP_Chest");
	EXPECT(*Record.Parts[0].Fields.Find(Gold) == Value::MakeInt(8));
	EXPECT(*Record.Parts[0].Fields.Find(Link) == Value::MakeArray({Value::MakeRef(Placed(2).Id)}));
	EXPECT(New.Register(Placed(2), OnePart(GoldOnly(0))).Changes.at(0).Fields == GoldOnly(5));
	EXPECT(New.Register(Placed(4), OnePart(GoldOnly(0))).Result == Status::Destroyed);
	EXPECT(New.Locate(Placed(1).Id) == Presence::Unknown);

	// The next save holds the new ids, so the redirects are no longer needed for it.
	ApplyChanges(State, TakeCut(New, [](Handle) {}));
	Reloaded Later(State);
	EXPECT(Later.World.MissingIn(1) == std::vector<ObjectId>{Placed(2).Id});
}

TEST(RecordsRefuseHostileBytes)
{
	Random Dice(12);
	std::size_t Accepted = 0;
	for (int I = 0; I < 30000; ++I)
	{
		ObjectRecord Record;
		Record.Kind = static_cast<ObjectKind>(Dice.Below(3));
		Record.bDestroyed = Dice.Chance(20);
		Record.Level = Dice.Next();
		for (std::uint64_t N = Dice.Below(4); N > 0; --N)
		{
			Record.Parts.push_back({static_cast<NameId>(N), Dice.Next(), 1, false, RandomStruct(Dice)});
		}
		Bytes Encoded;
		EXPECT(EncodeRecord(Record, Encoded));
		for (std::uint64_t Hits = Dice.Below(3); Hits > 0; --Hits)
		{
			Encoded[Dice.Below(Encoded.size())] = static_cast<std::uint8_t>(Dice.Next());
		}
		ObjectRecord Back;
		if (DecodeRecord(Encoded, Back))
		{
			++Accepted;
			Bytes Again;
			EXPECT(EncodeRecord(Back, Again) && Again == Encoded);
		}
		// Whatever it is, a world must be able to hold it, and must give it back untouched.
		StateMap State{{{ObjectSpace(Scope::World), {1, 1}}, std::make_shared<const Bytes>(Encoded)}};
		SchemaRegistry Schema;
		PersistentWorld World(Schema);
		World.Load(Scope::World, State);
		const Registration R = World.Register(Placed(1), OnePart(GoldOnly(0)));
		EXPECT(R.Result == Status::Known || R.Result == Status::Destroyed);
		EXPECT(!R.bReadOnly || !World.Submit(R.Object, OnePart(GoldOnly(1))));
	}
	EXPECT(Accepted > 10000);
}

TEST(AnObjectThatIsTooLargeIsTriedAgainAndKeepsItsLastRecord)
{
	SchemaRegistry Schema;
	PersistentWorld World(Schema);
	ObjectInfo Info = Placed(1);
	Info.Track = Tracking::Automatic;
	const Handle H = World.Register(Info, OnePart(GoldOnly(0))).Object;
	EXPECT(World.NeedsCapture(H, 1) && World.Submit(H, OnePart(GoldOnly(7))));
	EXPECT(!World.NeedsCapture(H, 1));

	Value Deep = Value::MakeInt(1);
	for (int I = 0; I < 40; ++I)
	{
		Deep = Value::MakeArray({Deep});
	}
	Value Fields = GoldOnly(8);
	Fields.Set(Label, Deep);
	for (int Save = 0; Save < 3; ++Save)
	{
		// Every save has to say so again, not only the first.
		EXPECT(World.NeedsCapture(H, 2));
		EXPECT(!World.Submit(H, OnePart(Fields)));
	}
	ObjectRecord Record;
	EXPECT(World.Read(Info.Id, Record) && Record.Parts.at(0).Fields == GoldOnly(7));
	EXPECT(World.NeedsCapture(H, 3) && World.Submit(H, OnePart(GoldOnly(8))));
	EXPECT(!World.NeedsCapture(H, 3));
}

TEST(ASavedValueThatDoesNotFitIsNotThrownAway)
{
	// "Mode" was the name of an enum value that the game renamed, and nobody wrote a migration.
	const NameId Mode = MakeNameId("Mode"), Inner = MakeNameId("Inner"), Stats = MakeNameId("Stats");
	const auto Whole = [&](std::int64_t Amount, const char* ModeName, std::int64_t Kills)
	{
		Value V = GoldOnly(Amount), S = Value::MakeStruct();
		V.Set(Mode, Value::MakeString(ModeName));
		S.Set(Gold, Value::MakeInt(Kills));
		S.Set(Inner, Value::MakeString(ModeName));
		V.Set(Stats, S);
		return V;
	};
	SchemaRegistry Schema;
	PersistentWorld World(Schema);
	const Handle First = World.Register(Placed(1), OnePart(Whole(0, "Idle", 0))).Object;
	EXPECT(World.Submit(First, OnePart(Whole(5, "Berserk", 9))));
	World.Unregister(First, false);

	const Registration R = World.Register(Placed(1), OnePart(Whole(0, "Idle", 0)));
	REQUIRE(R.Changes.size() == 1);
	Value Unfit = Value::MakeStruct(), UnfitStats = Value::MakeStruct();
	Unfit.Set(Mode, Value::MakeString("Berserk"));
	UnfitStats.Set(Inner, Value::MakeString("Berserk"));
	Unfit.Set(Stats, UnfitStats);
	World.KeepUnfit(R.Object, OnePart(Unfit));

	// The game goes on with the default for what did not fit, and the rest changes back to its default.
	EXPECT(World.Submit(R.Object, OnePart(Whole(0, "Idle", 0))));
	ObjectRecord Record;
	EXPECT(World.Read(Placed(1).Id, Record));
	REQUIRE(Record.Parts.size() == 1);
	EXPECT(Record.Parts[0].Fields == Unfit);
	// As soon as the game gives it a value of its own, that counts.
	EXPECT(World.Submit(R.Object, OnePart(Whole(0, "Angry", 0))));
	EXPECT(World.Read(Placed(1).Id, Record));
	EXPECT(*Record.Parts.at(0).Fields.Find(Mode) == Value::MakeString("Angry"));
	World.KeepUnfit(0, OnePart(Unfit)); // Nobody: nothing happens.
}

TEST(ForgottenMarkDirtyCallsAreFound)
{
	SchemaRegistry Schema;
	PersistentWorld World(Schema);
	const Handle H = World.Register(Placed(1), OnePart(GoldOnly(0))).Object;
	EXPECT(World.Audit(H, 10));
	EXPECT(World.Audit(H, 10));
	World.MarkDirty(H);
	EXPECT(World.Audit(H, 11));
	World.Submit(H, OnePart(GoldOnly(1)));
	EXPECT(World.Audit(H, 11));
	EXPECT(!World.Audit(H, 12));
}

namespace
{
/** Gold moves between objects in every frame. Whatever a save says, the sum must be right. */
struct Bank
{
	SchemaRegistry Schema;
	PersistentWorld World{Schema};
	std::vector<Handle> Handles;
	std::vector<std::int64_t> Amounts;
	std::vector<Tracking> Tracks;
	StateMap Saved;
	std::size_t Looks = 0;

	Bank(std::size_t Count, int AutomaticPercent, Random& Dice)
	{
		for (std::uint64_t N = 0; N < Count; ++N)
		{
			ObjectInfo Info = Placed(N + 1);
			Info.Track = Dice.Chance(AutomaticPercent) ? Tracking::Automatic : Tracking::Explicit;
			Handles.push_back(World.Register(Info, OnePart(GoldOnly(0))).Object);
			Amounts.push_back(0);
			Tracks.push_back(Info.Track);
		}
	}

	void Move(Random& Dice, std::size_t Spread)
	{
		const std::size_t From = Dice.Below(Spread), To = Dice.Below(Spread);
		const std::int64_t Amount = static_cast<std::int64_t>(Dice.Below(100)) - 50;
		Amounts[From] -= Amount;
		Amounts[To] += Amount;
		for (const std::size_t I : {From, To})
		{
			if (Tracks[I] == Tracking::Explicit)
			{
				World.MarkDirty(Handles[I]);
			}
		}
	}

	void Look(Handle H)
	{
		++Looks;
		const std::size_t I = static_cast<std::size_t>(std::find(Handles.begin(), Handles.end(), H) - Handles.begin());
		if (Tracks[I] == Tracking::Explicit || World.NeedsCapture(H, static_cast<std::uint64_t>(Amounts[I])))
		{
			EXPECT(World.Submit(H, OnePart(GoldOnly(Amounts[I]))));
		}
	}

	bool SavedIsNow() const
	{
		for (std::size_t I = 0; I < Amounts.size(); ++I)
		{
			const auto Found = Saved.find({ObjectSpace(Scope::World), Placed(I + 1).Id});
			std::int64_t Stored = 0;
			ObjectRecord Record;
			if (Found != Saved.end() && DecodeRecord(*Found->second, Record))
			{
				Stored = *Record.Parts.at(0).Fields.Find(Gold)->As<std::int64_t>();
			}
			if (Stored != Amounts[I])
			{
				return false;
			}
		}
		return true;
	}
};
}

TEST(ASaveTakenOverManyFramesIsOneExactMoment)
{
	std::size_t Frames = 0, LooksInCuts = 0, Saves = 0;
	for (std::uint64_t Seed = 0; Seed < 60; ++Seed)
	{
		Random Dice(Seed);
		const std::size_t Count = 40 + Dice.Below(60);
		Bank B(Count, static_cast<int>(Dice.Below(3)) * 30, Dice);
		for (int Save = 0; Save < 6; ++Save)
		{
			for (int I = 0; I < 30; ++I)
			{
				B.Move(Dice, Count);
			}
			EXPECT(B.World.BeginGather() && !B.World.BeginGather());
			const std::size_t PerFrame = 1 + Dice.Below(10);
			std::size_t FramesHere = 0;
			for (bool bMore = true; bMore; ++FramesHere)
			{
				B.Move(Dice, Count);
				B.Move(Dice, 1 + Dice.Below(Count));
				Handle H = 0;
				for (std::size_t I = 0; I < PerFrame && bMore; ++I)
				{
					bMore = B.World.Next(H);
					if (bMore)
					{
						B.Look(H);
					}
				}
				ChangeSet Early;
				EXPECT(!B.World.EndCut(Early));
			}
			// However busy the game is, copying looks at each object at most once.
			EXPECT(FramesHere <= Count / PerFrame + 2);
			Frames += FramesHere;
			const std::size_t LooksBefore = B.Looks;
			B.World.BeginCut();
			Handle H = 0;
			while (B.World.Next(H))
			{
				B.Look(H);
			}
			ChangeSet Changes;
			EXPECT(B.World.EndCut(Changes));
			EXPECT_EQ(B.World.Unstable(), 0u);
			ApplyChanges(B.Saved, Changes);
			EXPECT(B.SavedIsNow());
			LooksInCuts += B.Looks - LooksBefore;
			++Saves;
		}
	}
	std::printf("  %zu saves, on average over %zu frames with %zu looks in the final one\n", Saves, Frames / Saves, LooksInCuts / Saves);
}

TEST(ObjectsThatChangeWhileBeingReadAreReadAgain)
{
	Random Dice(5);
	Bank B(20, 0, Dice);
	int Chain = 0;
	// Reading one object changes the next one, as a careless save callback might.
	B.Saved.clear();
	B.World.BeginGather();
	B.World.BeginCut();
	B.Amounts[0] = 1;
	B.World.MarkDirty(B.Handles[0]);
	Handle H = 0;
	while (B.World.Next(H))
	{
		B.Look(H);
		if (++Chain < 60)
		{
			B.Amounts[static_cast<std::size_t>(Chain) % 20] = Chain;
			B.World.MarkDirty(B.Handles[static_cast<std::size_t>(Chain) % 20]);
		}
	}
	ChangeSet Changes;
	EXPECT(B.World.EndCut(Changes));
	EXPECT_EQ(B.World.Unstable(), 0u);
	ApplyChanges(B.Saved, Changes);
	EXPECT(B.SavedIsNow());

	// Two objects that change each other forever must not hang the game.
	B.World.BeginGather();
	B.World.BeginCut();
	B.World.MarkDirty(B.Handles[0]);
	int Rounds = 0;
	while (B.World.Next(H) && ++Rounds < 1000)
	{
		B.World.Submit(H, OnePart(GoldOnly(Rounds)));
		B.World.MarkDirty(H == B.Handles[0] ? B.Handles[1] : B.Handles[0]);
	}
	EXPECT(Rounds < 100 && B.World.Unstable() > 0);
	EXPECT(B.World.EndCut(Changes));
}

TEST(TwentyThousandObjects)
{
	using Clock = std::chrono::steady_clock;
	const auto Since = [](Clock::time_point Start) { return std::chrono::duration<double, std::milli>(Clock::now() - Start).count(); };
	constexpr std::size_t Count = 20000;
	SchemaRegistry Schema;
	PersistentWorld World(Schema);
	Random Dice(1);
	std::vector<Handle> Handles;
	std::vector<Value> Contents;
	std::unordered_map<Handle, std::size_t> IndexOf;
	const auto MakeContent = [&](std::uint64_t N)
	{
		Value V = GoldOnly(static_cast<std::int64_t>(N));
		V.Set(Label, Value::MakeString("Object"));
		V.Set(MakeNameId("Place"), Value::MakeArray({Value::MakeDouble(double(N)), Value::MakeDouble(double(N) * 2), Value::MakeDouble(0)}));
		V.Set(MakeNameId("bOpen"), Value::MakeBool(false));
		return V;
	};
	auto Start = Clock::now();
	for (std::uint64_t N = 0; N < Count; ++N)
	{
		Contents.push_back(MakeContent(N));
		Handles.push_back(World.Register(Placed(N + 1), OnePart(Contents.back())).Object);
		IndexOf[Handles.back()] = N;
	}
	const double RegisterMs = Since(Start);

	SimDisk Disk;
	SlotVault Vault(Disk);
	double SlowestFrame = 0;
	std::size_t Frames = 0;
	const auto SaveAll = [&]()
	{
		SlowestFrame = 0;
		Frames = 0;
		World.BeginGather();
		Handle H = 0;
		for (bool bMore = true; bMore; ++Frames)
		{
			const auto Frame = Clock::now();
			for (int I = 0; I < 250 && bMore; ++I)
			{
				bMore = World.Next(H);
				if (bMore)
				{
					World.Submit(H, OnePart(Contents[IndexOf[H]]));
				}
			}
			SlowestFrame = std::max(SlowestFrame, Since(Frame));
		}
		const auto Cut = Clock::now();
		World.BeginCut();
		ChangeSet Changes;
		EXPECT(!World.Next(H) && World.EndCut(Changes));
		const double CutMs = Since(Cut);
		const auto Write = Clock::now();
		const SlotVault::SaveResult Saved = Vault.Save("big", Changes, {});
		EXPECT(Saved.bOk);
		std::printf("  %zu changes: %zu frames, slowest %.2f ms, cut %.2f ms, writer thread %.1f ms, %zu KB\n",
			Changes.size(), Frames, SlowestFrame, CutMs, Since(Write), Saved.BytesWritten / 1024);
		return Changes.size();
	};
	const auto ChangeSome = [&](std::size_t Some)
	{
		for (std::size_t I = 0; I < Some; ++I)
		{
			const std::size_t At = Some == Count ? I : Dice.Below(Count);
			Contents[At].Set(Gold, Value::MakeInt(static_cast<std::int64_t>(Dice.Next() >> 40)));
			World.MarkDirty(Handles[At]);
		}
	};
	std::printf("  registering: %.1f ms\n", RegisterMs);
	ChangeSome(Count);
	EXPECT(SaveAll() >= Count);
	ChangeSome(200);
	EXPECT(SaveAll() <= 200);

	Start = Clock::now();
	SlotVault Reader(Disk);
	const SlotVault::LoadResult Loaded = Reader.Load("big");
	EXPECT(Loaded.Result == SlotVault::LoadResult::Status::Loaded);
	const double ReadMs = Since(Start);
	Start = Clock::now();
	PersistentWorld Next(Schema);
	EXPECT_EQ(Next.Load(Scope::World, Loaded.State).Objects, Count);
	const double IndexMs = Since(Start);
	Start = Clock::now();
	std::size_t Wrong = 0;
	for (std::uint64_t N = 0; N < Count; ++N)
	{
		const Value Default = MakeContent(N);
		const Registration R = Next.Register(Placed(N + 1), OnePart(Default));
		Wrong += R.Changes.size() != 1 || !(ApplyDelta(Default, R.Changes[0].Fields) == Contents[N]);
	}
	EXPECT_EQ(Wrong, 0u);
	std::printf("  loading: %.1f ms off the game thread, %.1f ms to index, %.1f ms to restore all\n", ReadMs, IndexMs, Since(Start));
}
