#include "SimDisk.h"

#include "Core/PersistSlots.h"

using namespace reuse::worldpersist;
using namespace reuse::worldpersist::testing;
using Load = SlotVault::LoadResult::Status;

namespace
{
const Key WorldKey{ObjectSpace(Scope::World), {1, 1}}, ProfileKey{ObjectSpace(Scope::Profile), {2, 2}};

ChangeSet Both(const std::string& Text)
{
	return {{WorldKey, MakeBlob("world " + Text)}, {ProfileKey, MakeBlob("player " + Text)}};
}

std::string TextOf(const StateMap& State, const Key& Where)
{
	const auto Found = State.find(Where);
	return Found == State.end() ? "" : std::string(Found->second->begin(), Found->second->end());
}

SlotInfo Titled(const char* Title, std::uint64_t Time = 1)
{
	SlotInfo Info;
	Info.Title = Title;
	Info.SavedAtMs = Time;
	return Info;
}
}

TEST(SlotNamesAreSafeFolders)
{
	std::string Clean;
	EXPECT(SlotVault::CleanName("My_Save-1", Clean) && Clean == "my_save-1");
	for (const char* Bad : {"", "..", "a/b", "a\\b", "a b", "a.b", "con", "NUL", "Com1", "lpt9", "\xc3\xa9", "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"})
	{
		EXPECT(!SlotVault::CleanName(Bad, Clean));
	}
	SimDisk Disk;
	SlotVault Vault(Disk);
	EXPECT(!Vault.Save("../../etc", {}, {}).bOk);
	EXPECT(Vault.Load("a/b").Result == Load::BadName);
	EXPECT(!Vault.Delete(".."));
	EXPECT(Disk.Files.empty());
}

TEST(SlotsAreIndependentAndProfilesAreShared)
{
	SimDisk Disk;
	{
		SlotVault Vault(Disk);
		EXPECT(Vault.LoadNewest().Result == Load::Empty);
		EXPECT(Vault.Save("one", Both("1"), Titled("First")).bOk);
		EXPECT(Vault.Save("two", Both("2"), Titled("Second")).bOk);
		// Nothing changed since: "one" still receives everything it does not have yet.
		EXPECT(Vault.Save("one", {}, Titled("First again")).bOk);
		EXPECT(Vault.Save("two", {{WorldKey, nullptr}}, Titled("Emptied")).bOk);
	}
	SlotVault Vault(Disk);
	const std::vector<SlotInfo> All = Vault.List();
	REQUIRE(All.size() == 2);
	EXPECT(All[0].Slot == "two" && All[0].Title == "Emptied" && All[0].Objects == 0);
	EXPECT(All[1].Slot == "one" && All[1].Title == "First again" && All[1].Objects == 1);

	EXPECT(TextOf(Vault.LoadProfiles().State, ProfileKey) == "player 2");
	EXPECT(TextOf(Vault.Load("ONE").State, WorldKey) == "world 2");
	EXPECT(TextOf(Vault.Load("two").State, WorldKey).empty());
	EXPECT(Vault.Load("three").Result == Load::Empty);

	EXPECT(Vault.Delete("two"));
	EXPECT(Vault.List().size() == 1);
	EXPECT(Vault.Load("two").Result == Load::Empty);
	EXPECT(TextOf(Vault.LoadProfiles().State, ProfileKey) == "player 2");
}

TEST(AutosavesRotateAndNeverReplaceTheNewest)
{
	SimDisk Disk;
	for (int Session = 0; Session < 4; ++Session)
	{
		SlotVault Vault(Disk);
		for (int I = 0; I < 5; ++I)
		{
			const std::vector<SlotInfo> Before = Vault.List();
			const std::string Text = std::to_string(Session * 5 + I);
			// The clock runs backwards. The order must not depend on it.
			const SlotVault::SaveResult Saved = Vault.Autosave(Both(Text), Titled("", 1000 - static_cast<std::uint64_t>(Session * 5 + I)));
			EXPECT(Saved.bOk);
			EXPECT(Before.empty() || Saved.Slot != Before[0].Slot);
			EXPECT(Before.size() < 3 || Saved.Slot == Before[2].Slot);
			EXPECT(TextOf(SlotVault(Disk).LoadNewest().State, WorldKey) == "world " + Text);
		}
	}
	EXPECT_EQ(SlotVault(Disk).List().size(), 3u);
}

TEST(AnAutosaveOfANewerGameDoesNotStopTheRotation)
{
	SimDisk Disk;
	SlotVault(Disk).Autosave(Both("0"), {});
	// Raise the format number in the first record of each file and repair its checksums.
	for (auto& [Path, F] : Disk.Files)
	{
		if (Path.starts_with("slots/") && !Path.starts_with("slots/autosave-1/info-"))
		{
			F.Data[48] = 9;
			const std::uint32_t BodyCrc = Crc32(F.Data.data() + 48, 12);
			std::memcpy(F.Data.data() + 40, &BodyCrc, 4);
			const std::uint32_t HeaderCrc = Crc32(F.Data.data(), 44);
			std::memcpy(F.Data.data() + 44, &HeaderCrc, 4);
		}
	}
	SlotVault Vault(Disk);
	for (int I = 1; I < 8; ++I)
	{
		const SlotVault::SaveResult Saved = Vault.Autosave(Both(std::to_string(I)), {});
		EXPECT(Saved.bOk && Saved.Slot != "autosave-1");
		EXPECT(TextOf(SlotVault(Disk).LoadNewest().State, WorldKey) == "world " + std::to_string(I));
	}
	const SlotVault::SaveResult Refused = Vault.Save("autosave-1", {}, {});
	EXPECT(!Refused.bOk && Refused.Problem.find("newer") != std::string::npos);
}

TEST(ABrokenSlotIsPassedOver)
{
	SimDisk Disk;
	SlotVault Vault(Disk);
	Vault.Save("old", Both("old"), {});
	Vault.Save("new", Both("new"), {});
	for (auto& [Path, F] : Disk.Files)
	{
		if (Path.starts_with("slots/new/") && Path.ends_with(".snap"))
		{
			F.Data[10] ^= 1;
		}
	}
	const SlotVault::LoadResult Result = SlotVault(Disk).LoadNewest();
	EXPECT(Result.Result == Load::Loaded && Result.Info.Slot == "old");
	REQUIRE(Result.Skipped.size() == 1);
	EXPECT(Result.Skipped[0].find("new: no usable snapshot") == 0);
}

TEST(ACleanlyCutJournalIsStillNoticed)
{
	SimDisk Disk;
	SlotVault Vault(Disk);
	Vault.Save("slot", Both("1"), Titled("", 10));
	const std::string Journal = "slots/slot/00000001.log";
	const std::size_t Size = Disk.Files.at(Journal).Data.size();
	Vault.Save("slot", Both("2"), Titled("", 20));
	Vault.Save("slot", Both("3"), Titled("", 30));
	Disk.Files.at(Journal).Data.resize(Size); // Exactly between two commits.
	const SlotVault::LoadResult Result = SlotVault(Disk).Load("slot");
	EXPECT(TextOf(Result.State, WorldKey) == "world 1");
	EXPECT(Result.Report.Result == RecoveryReport::Outcome::Repaired);
	EXPECT_EQ(Result.Report.LostCommits, 2u);
	EXPECT_EQ(Result.Report.LostUntilMs, 30u);
}

TEST(AFailedSaveIsMadeUpForByTheNextOne)
{
	SimDisk Disk;
	SlotVault Vault(Disk);
	EXPECT(Vault.Save("slot", Both("1"), {}).bOk);
	Disk.bFull = true;
	const SlotVault::SaveResult Failed = Vault.Save("slot", Both("2"), {});
	EXPECT(!Failed.bOk && !Failed.Problem.empty());
	Disk.bFull = false;
	Disk.bUnreadable = true;
	EXPECT(!SlotVault(Disk).Save("slot", Both("x"), {}).bOk);
	EXPECT(!SlotVault(Disk).Autosave(Both("x"), {}).bOk);
	Disk.bUnreadable = false;
	EXPECT(TextOf(SlotVault(Disk).Load("slot").State, WorldKey) == "world 1");
	EXPECT(Vault.Save("slot", {}, {}).bOk); // The changes were not forgotten.
	EXPECT(TextOf(SlotVault(Disk).Load("slot").State, WorldKey) == "world 2");
	Vault.TakeIn(Both("3"));
	EXPECT(TextOf(SlotVault(Disk).Load("slot").State, WorldKey) == "world 2");
	EXPECT(Vault.Save("slot", {}, {}).bOk);
	EXPECT(TextOf(SlotVault(Disk).Load("slot").State, WorldKey) == "world 3");
	EXPECT(TextOf(SlotVault(Disk).LoadProfiles().State, ProfileKey) == "player 3");
}

TEST(ProfilesThatCouldNotBeReadAreNotReplaced)
{
	SimDisk Disk;
	EXPECT(SlotVault(Disk).Save("slot", {{ProfileKey, MakeBlob("a hundred hours")}}, {}).bOk);

	// A virus scanner holds the file while the game starts, and lets go of it before the first save.
	SlotVault Vault(Disk);
	Disk.Locked = "profiles/";
	EXPECT(Vault.LoadProfiles().Result == Load::Failed);
	Disk.Locked = "?";
	const SlotVault::SaveResult Saved = Vault.Save("slot", {{WorldKey, MakeBlob("world")}, {Key{ProfileKey.Space, {3, 3}}, MakeBlob("newcomer")}}, {});
	EXPECT(!Saved.bOk && Saved.Problem.find("profiles") != std::string::npos);
	EXPECT(TextOf(SlotVault(Disk).LoadProfiles().State, ProfileKey) == "a hundred hours");
	EXPECT(TextOf(SlotVault(Disk).Load("slot").State, WorldKey) == "world"); // The world is not held up by it.

	// Once they were read, everything is saved again.
	EXPECT(TextOf(Vault.LoadProfiles().State, ProfileKey) == "a hundred hours");
	EXPECT(Vault.Save("slot", {{Key{ProfileKey.Space, {3, 3}}, MakeBlob("newcomer")}}, {}).bOk);
	EXPECT_EQ(SlotVault(Disk).LoadProfiles().State.size(), 2u);

	// Nobody asked for the profiles first: they are still not forgotten.
	EXPECT(SlotVault(Disk).Save("slot", {{ProfileKey, MakeBlob("more")}}, {}).bOk);
	EXPECT_EQ(SlotVault(Disk).LoadProfiles().State.size(), 2u);
}

TEST(AnAutosaveThatCouldNotBeReadIsNotReplaced)
{
	for (const char* Locked : {"slots/autosave-3/", "slots/autosave-3/0", "slots"})
	{
		SimDisk Disk;
		{
			SlotVault Vault(Disk);
			for (int I = 1; I <= 3; ++I)
			{
				Vault.Autosave(Both(std::to_string(I)), Titled("", 1000 + static_cast<std::uint64_t>(I)));
			}
		}
		SlotVault Vault(Disk);
		const bool bNothing = std::string(Locked) == "slots";
		Disk.Locked = Locked;
		Disk.bUnreadable = bNothing;
		const SlotVault::LoadResult Start = Vault.LoadNewest();
		Disk.Locked = "?";
		Disk.bUnreadable = false;
		if (bNothing)
		{
			EXPECT(Start.Result == Load::Failed && Start.Report.Result == RecoveryReport::Outcome::Unreadable);
		}
		else
		{
			EXPECT(TextOf(Start.State, WorldKey) == "world 2" && Start.Skipped.size() == 1);
		}
		for (int I = 4; I < 12; ++I)
		{
			const std::vector<SlotInfo> Before = Vault.List();
			const SlotVault::SaveResult Saved = Vault.Autosave(Both(std::to_string(I)), Titled("", 2000 + static_cast<std::uint64_t>(I)));
			EXPECT(Saved.bOk && Saved.Slot != Before[0].Slot);
			EXPECT(TextOf(SlotVault(Disk).LoadNewest().State, WorldKey) == "world " + std::to_string(I));
		}
		EXPECT(TextOf(SlotVault(Disk).Load("autosave-3").State, WorldKey) == "world 3");
		// Not for ever: the next start can read it, and it is an old save like any other.
		SlotVault Next(Disk);
		Next.LoadNewest();
		for (int I = 0; I < 6; ++I)
		{
			Next.Autosave(Both("later"), Titled("", 3000));
		}
		EXPECT(TextOf(SlotVault(Disk).Load("autosave-3").State, WorldKey) == "world later");
	}
}

TEST(ASlotThatCannotBeReadDoesNotStopTheOthers)
{
	SimDisk Disk;
	SlotVault(Disk).Save("mine", Both("1"), Titled("", 5000));
	Disk.Locked = "slots/mine/";
	SlotVault Vault(Disk);
	EXPECT(Vault.Save("other", Both("2"), Titled("", 6000)).bOk);
	Disk.Locked = "?";
	// Its number could not be read, and still the order is right.
	EXPECT(SlotVault(Disk).LoadNewest().Info.Slot == "other");
	EXPECT(TextOf(SlotVault(Disk).Load("mine").State, WorldKey) == "world 1");

	// A deleted slot of which one file is held by another program.
	Disk.Locked = "slots/mine/00000001.snap";
	EXPECT(!Vault.Delete("mine"));
	EXPECT(Vault.List().size() == 1 && Vault.List()[0].Slot == "other");
	EXPECT(Vault.Load("mine").Result == Load::Empty);
	EXPECT(Vault.Save("other", Both("3"), Titled("", 7000)).bOk);
	EXPECT(!Vault.Save("mine", Both("4"), Titled("", 8000)).bOk);
	Disk.Locked = "?";
	EXPECT(Vault.Save("mine", {}, Titled("", 9000)).bOk);
	EXPECT(TextOf(SlotVault(Disk).LoadNewest().State, WorldKey) == "world 4");
}

TEST(SlotsOnADiskThatFailsNowAndThen)
{
	std::size_t Good = 0, Bad = 0;
	for (std::uint64_t Seed = 0; Seed < 150; ++Seed)
	{
		Random Dice(Seed);
		SimDisk Disk;
		Disk.Moods = Random(Seed + 5000);
		SlotVault Vault(Disk, {{400, 0.5}, 2 + static_cast<std::uint32_t>(Dice.Below(3))});
		Vault.LoadProfiles();
		Disk.Flaky = 1 + static_cast<int>(Dice.Below(8));
		int Confirmed = 0, PlayerConfirmed = 0;
		for (int I = 1; I <= 25; ++I)
		{
			const SlotInfo Info = Titled("", static_cast<std::uint64_t>(I) * 1000);
			const bool bAuto = Dice.Chance(60);
			const SlotVault::SaveResult Saved = bAuto ? Vault.Autosave(Both(std::to_string(I)), Info) : Vault.Save("mine", Both(std::to_string(I)), Info);
			(Saved.bOk ? Good : Bad) += 1;
			EXPECT(Saved.bOk == Saved.Problem.empty());
			if (Saved.bOk)
			{
				Confirmed = PlayerConfirmed = I;
			}
			SimDisk After = Disk;
			After.Flaky = 0;
			After.Restart(static_cast<PowerCut>(Dice.Below(3)), Dice);
			SlotVault Reader(After);
			const std::string World = TextOf(Reader.LoadNewest().State, WorldKey), Player = TextOf(Reader.LoadProfiles().State, ProfileKey);
			// A save that failed may have reached the disk all the same.
			EXPECT((World.empty() ? 0 : std::stoi(World.substr(6))) >= Confirmed);
			EXPECT((Player.empty() ? 0 : std::stoi(Player.substr(7))) >= PlayerConfirmed);
		}
	}
	std::printf("  %zu saves confirmed, %zu refused\n", Good, Bad);
	EXPECT(Good > 500 && Bad > 500);
}

TEST(CrashesWhileSavingListingOrDeletingSlots)
{
	std::size_t Checked = 0;
	const auto Play = [](SimDisk& Disk, std::vector<std::string>& Confirmed)
	{
		SlotVault Vault(Disk);
		for (int I = 1; I <= 4; ++I)
		{
			if (Vault.Autosave(Both(std::to_string(I)), {}).bOk)
			{
				Confirmed.push_back(std::to_string(I));
			}
		}
		if (Vault.Delete("autosave-1"))
		{
			Confirmed.push_back("deleted");
		}
		if (Vault.Autosave(Both("5"), {}).bOk)
		{
			Confirmed.push_back("5");
		}
	};
	SimDisk Whole;
	std::vector<std::string> All;
	Play(Whole, All);
	EXPECT_EQ(All.size(), 6u);
	for (const PowerCut Mode : {PowerCut::KeepAll, PowerCut::DropAll, PowerCut::Scramble})
	{
		for (std::uint64_t Step = 0; Step < Whole.StepsUsed; Step += 3)
		{
			Random Dice(Step);
			SimDisk Disk;
			Disk.StepsLeft = Step;
			std::vector<std::string> Confirmed;
			Play(Disk, Confirmed);
			Disk.Restart(Mode, Dice);
			++Checked;

			SlotVault Vault(Disk);
			const SlotVault::LoadResult Newest = Vault.LoadNewest();
			int Reached = 0;
			for (const std::string& C : Confirmed)
			{
				Reached = C == "deleted" ? Reached : std::stoi(C);
			}
			// Autosave 4 went to the first slot, which was then deleted.
			const bool bDeleted = std::find(Confirmed.begin(), Confirmed.end(), "deleted") != Confirmed.end();
			const int Found = Newest.Result == Load::Loaded ? std::stoi(TextOf(Newest.State, WorldKey).substr(6)) : 0;
			EXPECT(Found <= Reached + 1);
			EXPECT(Found >= Reached || (Found == 3 && Reached == 4));
			EXPECT(!bDeleted || Found != 4);
			const std::string Player = TextOf(Vault.LoadProfiles().State, ProfileKey);
			EXPECT(Reached == 0 || (Player.size() > 7 && std::stoi(Player.substr(7)) >= Reached));
			EXPECT(Vault.Save("after", Both("9"), {}).bOk);
			EXPECT(TextOf(SlotVault(Disk).LoadNewest().State, WorldKey) == "world 9");
		}
	}
	std::printf("  %zu crashes\n", Checked);
}
