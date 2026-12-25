// A small game played through the whole core: streaming levels, spawning, destroying, players who come and
// go, saves spread over frames, crashes in the middle of writing, and restarts.
#include "SimDisk.h"

#include "Core/PersistSlots.h"
#include "Core/PersistWorld.h"

#include <set>

using namespace reuse::worldpersist;
using namespace reuse::worldpersist::testing;
using Status = Registration::Status;
using Presence = PersistentWorld::Presence;

namespace
{
constexpr std::uint64_t Levels = 4, PlacedPerLevel = 10, Players = 4;

struct ThingState
{
	std::int64_t Gold = 0;
	std::string Label = "new";
	ObjectId Link;
	bool operator==(const ThingState&) const = default;
};

struct Fact
{
	ObjectKind Kind = ObjectKind::Placed;
	std::uint64_t Level = 0;
	ThingState State;
};

/** What is true, independent of what is loaded. An object that is missing here was destroyed. */
using Truth = std::map<ObjectId, Fact>;

ObjectId PlacedId(std::uint64_t Level, std::uint64_t N) { return {Level + 1, N + 1}; }
ObjectId PlayerId(std::uint64_t N) { return {1000, N + 1}; }

ThingState DefaultOf(const ObjectId& Id, ObjectKind Kind)
{
	ThingState S;
	S.Gold = Kind == ObjectKind::Placed ? static_cast<std::int64_t>(Id.A * 10 + Id.B) : 0;
	return S;
}

class MiniGame
{
public:
	MiniGame(SimDisk& Disk, std::uint64_t Seed) : Dice(Seed), Vault(Disk, {{600, 0.5}, 2}) {}

	Truth World;
	std::uint64_t LoadedCut = 0;

	/** Starts from the newest save, or from the beginning. */
	void Start()
	{
		const SlotVault::LoadResult Newest = Vault.LoadNewest();
		if (Newest.Result == SlotVault::LoadResult::Status::Loaded)
		{
			LoadedCut = Newest.Info.SavedAtMs;
		}
		Memory.Load(Scope::World, Newest.State);
	}

	/** Loads everything and compares it with what should be there. */
	void ExpectWorld(const Truth& Expected)
	{
		World = Expected;
		for (std::uint64_t Level = 0; Level < Levels; ++Level)
		{
			StreamIn(Level);
		}
		for (std::uint64_t N = 0; N < Players; ++N)
		{
			// Every known player rejoins, so their state can be looked at.
			if (World.contains(PlayerId(N)))
			{
				Join(N);
			}
		}
		std::size_t Living = 0;
		for (const auto& [Id, F] : Expected)
		{
			const auto Found = Actors.find(Id);
			EXPECT(Found != Actors.end());
			if (Found != Actors.end())
			{
				++Living;
				const ObjectId Target = Expected.contains(F.State.Link) ? F.State.Link : ObjectId();
				EXPECT_EQ(Found->second.State.Gold, F.State.Gold);
				EXPECT_EQ(Found->second.State.Label, F.State.Label);
				EXPECT(Found->second.State.Link == Target);
			}
		}
		EXPECT_EQ(Actors.size(), Living);
	}

	void PlayFrame()
	{
		switch (Dice.Below(16))
		{
		case 0:
		{
			const std::uint64_t Level = Dice.Below(Levels);
			Loaded.contains(Level) ? StreamOut(Level) : StreamIn(Level);
			break;
		}
		case 1:
			if (!Loaded.empty())
			{
				const ObjectId Id{500, Dice.Next()};
				const std::uint64_t Level = *std::next(Loaded.begin(), static_cast<std::ptrdiff_t>(Dice.Below(Loaded.size())));
				World[Id] = {ObjectKind::Spawned, Level, DefaultOf(Id, ObjectKind::Spawned)};
				Create(Id, World[Id].Kind, Level);
			}
			break;
		case 2: Destroy(); break;
		case 3:
		{
			const std::uint64_t N = Dice.Below(Players);
			if (Actors.contains(PlayerId(N)))
			{
				Look(Actors[PlayerId(N)].Object);
				Remove(PlayerId(N), false);
			}
			else
			{
				if (!World.contains(PlayerId(N)))
				{
					World[PlayerId(N)] = {ObjectKind::Player, 0, {}};
				}
				Join(N);
			}
			break;
		}
		default:
			for (int I = 0; I < 3; ++I)
			{
				Trade();
			}
		}
	}

	/** Saves over several frames while the game goes on. Returns what the save must contain. */
	bool Save(std::uint64_t Cut, std::vector<Truth>& History)
	{
		Memory.BeginGather();
		for (bool bMore = true; bMore; PlayFrame())
		{
			Handle H = 0;
			for (int I = 0; I < 6 && bMore; ++I)
			{
				bMore = Memory.Next(H);
				if (bMore)
				{
					Look(H);
				}
			}
		}
		Memory.BeginCut();
		Handle H = 0;
		while (Memory.Next(H))
		{
			Look(H);
		}
		ChangeSet Changes;
		EXPECT(Memory.EndCut(Changes));
		History.push_back(World);
		SlotInfo Info;
		Info.SavedAtMs = Cut;
		return Vault.Autosave(Changes, Info).bOk;
	}

private:
	struct Actor
	{
		ThingState State;
		Handle Object = 0;
		Tracking Track = Tracking::Automatic;
	};

	static constexpr std::uint64_t LinkField = 7;

	static Value ToValue(const ThingState& S)
	{
		Value V = Value::MakeStruct();
		V.Set(MakeNameId("Gold"), Value::MakeInt(S.Gold));
		V.Set(MakeNameId("Label"), Value::MakeString(S.Label));
		V.Set(MakeNameId("Link"), Value::MakeRef(S.Link));
		return V;
	}

	static PartList ToParts(const ThingState& S) { return {{0, MakeLongId("Thing"), 1, false, ToValue(S)}}; }

	void Look(Handle H)
	{
		const auto Found = std::find_if(Actors.begin(), Actors.end(), [H](const auto& A) { return A.second.Object == H; });
		REQUIRE(Found != Actors.end());
		ThingState Now = Found->second.State;
		if (Now.Link.IsNull())
		{
			Now.Link = Memory.SeeNull(H, LinkField);
		}
		else
		{
			Memory.SetReference(H, LinkField, Now.Link);
		}
		FingerprintSink Print;
		Print.Int(Now.Gold);
		Print.String(Now.Label);
		Print.Ref(Now.Link);
		if (Found->second.Track == Tracking::Explicit || Memory.NeedsCapture(H, Print.Take()))
		{
			EXPECT(Memory.Submit(H, ToParts(Now)));
		}
	}

	/** Makes the actor, lets the save change it, and connects references in both directions. */
	void Create(const ObjectId& Id, ObjectKind Kind, std::uint64_t Level, const ThingState* Now = nullptr)
	{
		const ObjectInfo Info{Id, Scope::World, Kind, Id.B % 3 == 0 ? Tracking::Automatic : Tracking::Explicit, Level, Kind == ObjectKind::Spawned ? 5u : 0u};
		Actor A{Now ? *Now : DefaultOf(Id, Kind), 0, Info.Track};
		const PartList Current = ToParts(A.State);
		const Registration R = Memory.Register(Info, ToParts(DefaultOf(Id, Kind)), Now ? &Current : nullptr, {{MakeNameId("Gold"), MergeRule::Add}});
		if (R.Result == Status::Destroyed)
		{
			EXPECT(!World.contains(Id));
			return;
		}
		REQUIRE(R.Result != Status::Refused && !R.bReadOnly);
		A.Object = R.Object;
		for (const Part& P : R.Changes)
		{
			if (const Value* V = P.Fields.Find(MakeNameId("Gold"))) A.State.Gold = *V->As<std::int64_t>();
			if (const Value* V = P.Fields.Find(MakeNameId("Label"))) A.State.Label = *V->As<std::string>();
			if (const Value* V = P.Fields.Find(MakeNameId("Link")))
			{
				const ObjectId Target = *V->As<ObjectId>();
				A.State.Link = Memory.Locate(Target) == Presence::Live ? Target : ObjectId();
				Memory.SetReference(A.Object, LinkField, Target);
			}
		}
		Actors[Id] = A;
		for (const Handle Owner : Memory.ReferencesTo(Id))
		{
			const auto Found = std::find_if(Actors.begin(), Actors.end(), [Owner](const auto& O) { return O.second.Object == Owner; });
			REQUIRE(Found != Actors.end());
			Found->second.State.Link = Found->second.State.Link.IsNull() ? Id : Found->second.State.Link;
		}
	}

	void Remove(const ObjectId& Id, bool bDestroyed)
	{
		EXPECT(Memory.Unregister(Actors.at(Id).Object, bDestroyed));
		Actors.erase(Id);
		for (auto& [Other, A] : Actors)
		{
			if (A.State.Link == Id)
			{
				// As in the engine: the pointer becomes null and nobody is told why.
				A.State.Link = {};
			}
		}
	}

	void LookBeforeLosing(bool bDestroyed)
	{
		for (const Handle Owner : Memory.LookBeforeLosing(bDestroyed))
		{
			const auto Found = std::find_if(Actors.begin(), Actors.end(), [Owner](const auto& A) { return A.second.Object == Owner; });
			REQUIRE(Found != Actors.end());
			if (Found->second.State.Link.IsNull())
			{
				Memory.SeeNull(Owner, LinkField);
			}
			else
			{
				Memory.SetReference(Owner, LinkField, Found->second.State.Link);
			}
		}
	}

	void StreamIn(std::uint64_t Level)
	{
		if (!Loaded.insert(Level).second)
		{
			return;
		}
		for (std::uint64_t N = 0; N < PlacedPerLevel; ++N)
		{
			Create(PlacedId(Level, N), ObjectKind::Placed, Level);
		}
		for (const ObjectId& Id : Memory.SpawnedIn(Level))
		{
			Create(Id, ObjectKind::Spawned, Level);
		}
	}

	void StreamOut(std::uint64_t Level)
	{
		Loaded.erase(Level);
		LookBeforeLosing(false);
		std::vector<ObjectId> Leaving;
		for (const auto& [Id, A] : Actors)
		{
			if (World.at(Id).Level == Level && World.at(Id).Kind != ObjectKind::Player)
			{
				Leaving.push_back(Id);
			}
		}
		for (const ObjectId& Id : Leaving)
		{
			Look(Actors.at(Id).Object);
		}
		for (const ObjectId& Id : Leaving)
		{
			Remove(Id, false);
		}
	}

	void Join(std::uint64_t N)
	{
		// The player's actor exists for a moment before its state arrives, and may already have earned something.
		ThingState Fresh = DefaultOf(PlayerId(N), ObjectKind::Player);
		Create(PlayerId(N), ObjectKind::Player, 0, &Fresh);
	}

	void Destroy()
	{
		if (Actors.empty() || Actors.size() * 2 < Loaded.size() * PlacedPerLevel)
		{
			return;
		}
		const ObjectId Id = std::next(Actors.begin(), static_cast<std::ptrdiff_t>(Dice.Below(Actors.size())))->first;
		World.erase(Id);
		for (auto& [Other, F] : World)
		{
			if (F.State.Link == Id)
			{
				F.State.Link = {};
			}
		}
		LookBeforeLosing(true);
		Remove(Id, true);
	}

	/** Changes two objects in ways that only make sense together. */
	void Trade()
	{
		if (Actors.size() < 2)
		{
			return;
		}
		const auto Any = [&] { return std::next(Actors.begin(), static_cast<std::ptrdiff_t>(Dice.Below(Actors.size()))); };
		const auto A = Any(), B = Any();
		const std::int64_t Amount = static_cast<std::int64_t>(Dice.Below(50));
		A->second.State.Gold -= Amount;
		B->second.State.Gold += Amount;
		if (Dice.Chance(30))
		{
			A->second.State.Label = "l" + std::to_string(Dice.Below(5));
		}
		if (Dice.Chance(30) && B->first.A != PlayerId(0).A) // A player who dies and returns has the same id.
		{
			A->second.State.Link = B->first; // Often forms circles, sometimes with itself.
		}
		for (const auto& It : {A, B})
		{
			Fact& F = World.at(It->first);
			F.State.Gold = It->second.State.Gold;
			F.State.Label = It->second.State.Label;
			if (!It->second.State.Link.IsNull())
			{
				F.State.Link = It->second.State.Link;
			}
			if (It->second.Track == Tracking::Explicit)
			{
				Memory.MarkDirty(It->second.Object);
			}
		}
	}

	Random Dice;
	SchemaRegistry Schema;
	PersistentWorld Memory{Schema};
	SlotVault Vault;
	std::map<ObjectId, Actor> Actors;
	std::set<std::uint64_t> Loaded;
};
}

TEST(AWholeCampaignWithCrashesNeverShowsAWorldThatDidNotExist)
{
	std::size_t Crashes = 0, Sessions = 0, Lost = 0, Saves = 0;
	for (std::uint64_t Seed = 31; Seed <= 70; ++Seed)
	{
		Random Dice(Seed * 77);
		SimDisk Disk;
		// History[N] is the world as of cut N. The world before the first save is cut 0.
		std::vector<Truth> History(1);
		for (std::uint64_t Level = 0; Level < Levels; ++Level)
		{
			for (std::uint64_t N = 0; N < PlacedPerLevel; ++N)
			{
				const ObjectId Id = PlacedId(Level, N);
				History[0][Id] = {ObjectKind::Placed, Level, DefaultOf(Id, ObjectKind::Placed)};
			}
		}
		std::uint64_t Confirmed = 0;
		for (int Session = 0; Session < 12; ++Session, ++Sessions)
		{
			MiniGame Game(Disk, Seed * 100 + static_cast<std::uint64_t>(Session));
			Game.Start();
			EXPECT(Game.LoadedCut >= Confirmed && Game.LoadedCut < History.size());
			Lost += History.size() - 1 - Game.LoadedCut;
			REQUIRE(Game.LoadedCut < History.size());
			Game.ExpectWorld(Truth(History[Game.LoadedCut]));

			Disk.StepsLeft = Dice.Chance(70) ? Dice.Below(30000) : ~0ull;
			Disk.Flaky = Dice.Chance(30) ? 4 : 0;
			for (int Round = 0; Round < 5 && !Disk.bCrashed; ++Round)
			{
				for (int Frame = 0; Frame < 25; ++Frame)
				{
					Game.PlayFrame();
				}
				if (Game.Save(History.size(), History))
				{
					Confirmed = History.size() - 1;
				}
				++Saves;
			}
			Crashes += Disk.bCrashed;
			Disk.Flaky = 0;
			Disk.Restart(static_cast<PowerCut>(Dice.Below(3)), Dice);
		}
	}
	std::printf("  %zu sessions, %zu saves, %zu crashes while saving, %zu unconfirmed saves lost\n", Sessions, Saves, Crashes, Lost);
	EXPECT(Crashes > 50);
}
