#include "SimDisk.h"

#include <chrono>
#include <functional>

using namespace reuse::worldpersist;
using namespace reuse::worldpersist::testing;
using Outcome = RecoveryReport::Outcome;

namespace
{
/** Small enough that a short scenario folds its journal several times. */
const StoreOptions Eager{300, 0.5};

ChangeSet RandomChanges(Random& Dice, std::uint64_t Tag)
{
	ChangeSet Changes;
	for (std::uint64_t I = 0, Count = 1 + Dice.Below(4); I < Count; ++I)
	{
		const Key Where = MakeKey(Dice.Below(8));
		const bool bKnown = std::any_of(Changes.begin(), Changes.end(), [&](const Change& C) { return C.Where == Where; });
		if (!bKnown)
		{
			Changes.push_back({Where, Dice.Chance(20) ? nullptr : MakeBlob(std::to_string(Tag) + std::string(Dice.Below(20), 'x'))});
		}
	}
	return Changes;
}

/** Commits and compacts until done or the disk stops. History[N] is the state after N commits. */
struct Scenario
{
	std::vector<StateMap> History{StateMap()};
	std::size_t Confirmed = 0;

	void Run(IFileSystem& Disk, std::uint64_t Seed, std::size_t Commits)
	{
		Random Dice(Seed);
		Store S(Disk, "slot", Eager);
		S.Open();
		for (std::size_t I = 0; I < Commits; ++I)
		{
			const ChangeSet Changes = RandomChanges(Dice, I);
			History.push_back(History.back());
			ApplyChanges(History.back(), Changes);
			if (!S.Commit(Changes, 1000 + I))
			{
				return;
			}
			++Confirmed;
			if (S.WantsCompaction() && !S.Compact(1000 + I))
			{
				return;
			}
		}
	}

	/** The state on disk must be one that existed, and no older than the last commit that was confirmed. */
	bool Explains(const Store& S) const
	{
		return S.Sequence() >= Confirmed && S.Sequence() < History.size() && SameState(S.State(), History[S.Sequence()]);
	}
};

/** A disk with some habits of its own. */
struct PassOn : IFileSystem
{
	SimDisk Disk;
	bool List(const std::string& Folder, std::vector<std::string>& Names) override { return Disk.List(Folder, Names); }
	ReadStatus Read(const std::string& Path, Bytes& Content) override { return Disk.Read(Path, Content); }
	bool Append(const std::string& Path, const std::uint8_t* Data, std::size_t Size) override { return Disk.Append(Path, Data, Size); }
	bool Flush(const std::string& Path) override { return Disk.Flush(Path); }
	bool Rename(const std::string& From, const std::string& To) override { return Disk.Rename(From, To); }
	bool Remove(const std::string& Path) override { return Disk.Remove(Path); }
};
}

TEST(StoreKeepsEverythingAcrossRestarts)
{
	SimDisk Disk;
	StateMap Expected;
	Random Dice(1);
	for (int Session = 0; Session < 40; ++Session)
	{
		Store S(Disk, "slot", Eager);
		const RecoveryReport& Report = S.Open();
		EXPECT(Report.Result == (Session == 0 ? Outcome::Empty : Outcome::Clean));
		EXPECT(!Report.LostSomething());
		EXPECT(SameState(S.State(), Expected));
		for (int I = 0; I < 5; ++I)
		{
			const ChangeSet Changes = RandomChanges(Dice, static_cast<std::uint64_t>(I));
			EXPECT(S.Commit(Changes, 1));
			ApplyChanges(Expected, Changes);
			EXPECT(!S.WantsCompaction() || S.Compact(1));
		}
	}
	// Old generations are removed: two snapshots, two journals.
	EXPECT_EQ(Disk.Files.size(), 4u);
}

TEST(ACrashAtAnyByteLeavesAStateThatExisted)
{
	constexpr std::size_t Commits = 14;
	SimDisk Whole;
	Scenario Full;
	Full.Run(Whole, 7, Commits);
	EXPECT_EQ(Full.Confirmed, Commits);
	const std::uint64_t Steps = Whole.StepsUsed;
	std::size_t Kept = 0, Checked = 0, LostUnconfirmed = 0;

	for (int Way = 0; Way < 5; ++Way)
	{
		const PowerCut Mode = Way == 0 ? PowerCut::KeepAll : Way < 3 ? PowerCut::DropAll : PowerCut::Scramble;
		for (std::uint64_t Step = 0; Step <= Steps; ++Step)
		{
			Random Dice(Step * 5 + static_cast<std::uint64_t>(Way));
			SimDisk Disk;
			Disk.bNamesInOrder = Way % 2 == 0;
			Disk.StepsLeft = Step;
			Scenario Run;
			Run.Run(Disk, 7, Commits);
			Disk.Restart(Mode, Dice);
			const std::map<std::string, SimDisk::File> Before = Disk.Files;

			Store S(Disk, "slot", Eager);
			const RecoveryReport Report = S.Open();
			EXPECT(Report.Result != Outcome::Unrecoverable && Report.CanWrite());
			EXPECT(Run.Explains(S));
			EXPECT(Before == Disk.Files); // Looking changes nothing.
			// Whatever the report calls lost was never confirmed to anyone.
			EXPECT(S.Sequence() + Report.LostCommits <= Run.Confirmed + 1);
			++Checked;
			Kept += S.Sequence() > Run.Confirmed;
			LostUnconfirmed += Report.LostSomething();

			// Life goes on after the crash, also when the power fails a second time.
			StateMap Expected = S.State();
			const ChangeSet More = {{MakeKey(3), MakeBlob("after the crash")}};
			Disk.StepsLeft = Dice.Chance(50) ? ~0ull : Dice.Below(900);
			const bool bConfirmed = S.Commit(More, 5000);
			Disk.Restart(Mode, Dice);
			Store Again(Disk, "slot", Eager);
			Again.Open();
			const bool bOld = SameState(Again.State(), Expected);
			ApplyChanges(Expected, More);
			EXPECT(SameState(Again.State(), Expected) || (bOld && !bConfirmed));
		}
	}
	std::printf("  %zu crashes over %llu steps; %zu kept an unconfirmed commit, %zu reported an unfinished one\n",
		Checked, static_cast<unsigned long long>(Steps), Kept, LostUnconfirmed);
	EXPECT(Kept > 0 && LostUnconfirmed > 0);
}

TEST(AnySingleDamagedByteIsFoundAndSurvived)
{
	SimDisk Disk;
	Scenario Run;
	Run.Run(Disk, 11, 24);
	std::size_t Repaired = 0, NothingLost = 0;
	for (const auto& [Path, F] : Disk.Files)
	{
		for (std::size_t I = 0; I < F.Data.size(); ++I)
		{
			SimDisk Bad = Disk;
			Bad.Files[Path].Data[I] ^= 0x10;
			Store S(Bad, "slot", Eager);
			const RecoveryReport Report = S.Open();
			EXPECT(S.Sequence() < Run.History.size() && SameState(S.State(), Run.History[S.Sequence()]));
			// Nothing is silently missing.
			EXPECT(S.Sequence() == Run.Confirmed || Report.LostSomething());
			EXPECT(S.Sequence() + Report.LostCommits <= Run.Confirmed);
			Repaired += Report.Result == Outcome::Repaired;
			NothingLost += Report.Result == Outcome::Repaired && !Report.LostSomething();
			// A damaged snapshot never costs anything: the previous generation leads to the same state.
			EXPECT(!Path.ends_with(".snap") || S.Sequence() == Run.Confirmed);
		}
	}
	std::printf("  %zu damaged copies repaired, %zu of them without any loss\n", Repaired, NothingLost);
	EXPECT(NothingLost > 0 && Repaired > NothingLost);
}

TEST(TheReportSaysExactlyWhatWasLost)
{
	SimDisk Disk;
	Store S(Disk, "slot");
	S.Open();
	std::vector<std::size_t> Ends;
	const std::string Journal = "slot/00000001.log";
	for (std::uint64_t I = 1; I <= 6; ++I)
	{
		EXPECT(S.Commit({{MakeKey(I), MakeBlob("a")}, {MakeKey(I + 10), MakeBlob("b")}}, I * 1000));
		Ends.push_back(Disk.Files[Journal].Data.size());
	}
	SimDisk Bad = Disk;
	Bad.Files[Journal].Data[Ends[3] - 1] ^= 1; // The last byte of commit 4.
	Store Reader(Bad, "slot");
	const RecoveryReport& Report = Reader.Open();
	EXPECT(Report.Result == Outcome::Repaired);
	EXPECT_EQ(Report.Sequence, 3u);
	EXPECT_EQ(Report.TimeMs, 3000u);
	EXPECT_EQ(Report.LostCommits, 3u);
	EXPECT_EQ(Report.LostEntries, 6u);
	EXPECT_EQ(Report.LostUntilMs, 6000u);
	REQUIRE(Report.Damages.size() == 1);
	EXPECT_EQ(Report.Damages[0].Offset, Ends[2]);
	EXPECT_EQ(Report.Damages[0].BytesUnused, Ends[5] - Ends[2]);
	EXPECT(Report.Describe().find("lost 3 later commits") != std::string::npos);

	Bad = Disk;
	Bad.Files[Journal].Data.resize(Ends[5] - 1);
	Store Cut(Bad, "slot");
	Cut.Open();
	EXPECT(Cut.Report().Damages.at(0).What == Damage::Kind::CutShort);
	EXPECT_EQ(Cut.Report().LostCommits, 1u);
}

TEST(RandomGarbageNeverBecomesState)
{
	Random Dice(99);
	SimDisk Disk;
	Scenario Run;
	Run.Run(Disk, 5, 30);
	std::map<Outcome, int> Seen;
	for (int Round = 0; Round < 6000; ++Round)
	{
		SimDisk Bad = Disk;
		for (std::uint64_t Hit = 0, Hits = 1 + Dice.Below(5); Hit < Hits; ++Hit)
		{
			auto Victim = Bad.Files.begin();
			std::advance(Victim, static_cast<std::ptrdiff_t>(Dice.Below(Bad.Files.size())));
			Bytes& Data = Victim->second.Data;
			const auto Spot = Data.begin() + static_cast<std::ptrdiff_t>(Dice.Below(Data.size() + 1));
			switch (Dice.Below(6))
			{
			case 0: Data.resize(Dice.Below(Data.size() + 1)); break;
			case 1: Data.insert(Spot, Dice.Below(40), static_cast<std::uint8_t>(Dice.Next())); break;
			case 2: Data.erase(Spot, Data.begin() + std::min<std::ptrdiff_t>(Spot - Data.begin() + 7, std::ssize(Data))); break;
			case 3: // A valid piece of another file.
			{
				const Bytes Other = std::next(Bad.Files.begin(), static_cast<std::ptrdiff_t>(Dice.Below(Bad.Files.size())))->second.Data;
				const std::size_t From = Dice.Below(Other.size() + 1);
				Data.insert(Spot, Other.begin() + static_cast<std::ptrdiff_t>(From), Other.end());
				break;
			}
			case 4: std::swap(Data, std::next(Bad.Files.begin(), static_cast<std::ptrdiff_t>(Dice.Below(Bad.Files.size())))->second.Data); break;
			default:
				if (Spot != Data.end())
				{
					*Spot = static_cast<std::uint8_t>(Dice.Next());
				}
			}
		}
		Store S(Bad, "slot", Eager);
		const RecoveryReport& Report = S.Open();
		++Seen[Report.Result];
		const bool bExisted = S.Sequence() < Run.History.size() && SameState(S.State(), Run.History[S.Sequence()]);
		EXPECT(bExisted || (Report.Result == Outcome::Unrecoverable && S.State().empty()));
		// Even a store with nothing left can be used again.
		EXPECT(S.Commit({{MakeKey(1), MakeBlob("new")}}, 1));
	}
	std::printf("  %d clean, %d repaired, %d unrecoverable\n", Seen[Outcome::Clean], Seen[Outcome::Repaired], Seen[Outcome::Unrecoverable]);
	EXPECT(Seen[Outcome::Repaired] > 0 && Seen[Outcome::Unrecoverable] > 0);
}

TEST(AFullDiskLosesNothingThatWasConfirmed)
{
	Random Dice(3);
	SimDisk Disk;
	Store S(Disk, "slot", Eager);
	S.Open();
	StateMap Expected;
	int Failures = 0;
	for (std::uint64_t I = 0; I < 200; ++I)
	{
		Disk.bFull = Dice.Chance(30);
		const ChangeSet Changes = RandomChanges(Dice, I);
		if (S.Commit(Changes, I))
		{
			ApplyChanges(Expected, Changes);
		}
		else
		{
			++Failures;
		}
		if (S.WantsCompaction())
		{
			S.Compact(I);
		}
		EXPECT(SameState(S.State(), Expected));
		Disk.bFull = false;

		// Every so often, look at the disk through fresh eyes, and with the newest snapshot destroyed.
		if (I % 5 == 0 && S.Sequence() > 0)
		{
			Store Reader(Disk, "slot", Eager);
			Reader.Open();
			EXPECT(SameState(Reader.State(), Expected));
			SimDisk Bad = Disk;
			std::string Newest;
			int Snapshots = 0;
			for (const auto& [Path, F] : Bad.Files)
			{
				if (Path.ends_with(".snap"))
				{
					Newest = Path;
					++Snapshots;
				}
			}
			if (Snapshots > 1)
			{
				Bad.Files[Newest].Data[60] ^= 1;
				Store Fallback(Bad, "slot", Eager);
				Fallback.Open();
				EXPECT(SameState(Fallback.State(), Expected));
			}
		}
	}
	EXPECT(Failures > 20);
}

TEST(ADiskThatFailsNowAndThenLosesNothingThatWasConfirmed)
{
	std::size_t Failures = 0, Confirmed = 0;
	for (std::uint64_t Seed = 0; Seed < 300; ++Seed)
	{
		Random Dice(Seed);
		SimDisk Disk;
		Disk.Moods = Random(Seed + 1000);
		Store S(Disk, "slot", Eager);
		S.Open();
		Disk.Flaky = 1 + static_cast<int>(Dice.Below(25));
		// What the disk may show: the last confirmed state, or what was tried since then.
		StateMap Known;
		std::vector<StateMap> Allowed{Known};
		for (std::uint64_t I = 0; I < 40; ++I)
		{
			const ChangeSet Changes = RandomChanges(Dice, I);
			StateMap Next = Known;
			ApplyChanges(Next, Changes);
			if (S.Commit(Changes, I))
			{
				Known = Next;
				Allowed.clear();
				++Confirmed;
			}
			else
			{
				++Failures;
			}
			Allowed.push_back(Next);
			EXPECT(SameState(S.State(), Known));
			if (S.WantsCompaction())
			{
				S.Compact(I);
			}
			EXPECT(SameState(S.State(), Known));

			SimDisk After = Disk;
			After.Flaky = 0;
			After.Restart(static_cast<PowerCut>(Dice.Below(3)), Dice);
			Store Reader(After, "slot", Eager);
			Reader.Open();
			EXPECT(std::any_of(Allowed.begin(), Allowed.end(), [&](const StateMap& State) { return SameState(State, Reader.State()); }));
			if (Dice.Chance(5))
			{
				// A restart. Now only what is on the disk counts.
				Disk = After;
				Disk.Flaky = 0;
				S.Open();
				Disk.Flaky = 1 + static_cast<int>(Dice.Below(25));
				Known = S.State();
				Allowed = {Known};
			}
		}
	}
	std::printf("  %zu commits confirmed, %zu refused\n", Confirmed, Failures);
	EXPECT(Confirmed > 2000 && Failures > 1000);
}

TEST(FailedSnapshotsDoNotFillTheDisk)
{
	SimDisk Disk;
	Store S(Disk, "slot", Eager);
	S.Open();
	EXPECT(S.Commit({{MakeKey(1), MakeBlob("x")}}, 1));
	const auto Before = Disk.Files;
	Disk.bFull = true;
	for (std::uint64_t I = 0; I < 20; ++I)
	{
		EXPECT(!S.Compact(I));
	}
	EXPECT(Disk.Files == Before);
}

TEST(AFileThatWasListedButIsNotThereMeansTheDiskCannotBeTrusted)
{
	/** Says that a file is missing although it lists it, as happens when the game may not look at it. */
	struct Shy final : PassOn
	{
		std::string Hidden;
		ReadStatus Read(const std::string& Path, Bytes& Content) override { return Path == Hidden ? ReadStatus::Missing : Disk.Read(Path, Content); }
	} Files;
	Store First(Files, "slot");
	First.Open();
	EXPECT(First.Commit({{MakeKey(1), MakeBlob("x")}}, 1));
	for (const char* Name : {"slot/00000001.snap", "slot/00000001.log"})
	{
		Files.Hidden = Name;
		Store Second(Files, "slot");
		EXPECT(Second.Open().Result == Outcome::Unreadable);
		EXPECT(!Second.Commit({{MakeKey(1), MakeBlob("y")}}, 2));
	}
}

TEST(ADyingDiskThatClaimsSuccessDoesNotCostTheOldSnapshot)
{
	/** Stores something else than it was given and does not say so. */
	struct Dying final : PassOn
	{
		bool bBad = false;
		bool Append(const std::string& Path, const std::uint8_t* Data, std::size_t Size) override
		{
			Bytes Content(Data, Data + Size);
			Content[Size / 2] ^= bBad ? 1 : 0;
			return Disk.Append(Path, Content.data(), Size);
		}
	} Files;
	Store S(Files, "slot");
	S.Open();
	EXPECT(S.Commit({{MakeKey(1), MakeBlob("x")}}, 1));
	const auto Before = Files.Disk.Files;
	Files.bBad = true;
	EXPECT(!S.Compact(2));
	EXPECT(Files.Disk.Files == Before);
	Files.bBad = false;
	EXPECT(S.Compact(3) && S.Commit({{MakeKey(2), MakeBlob("y")}}, 4));
	Store Again(Files, "slot");
	EXPECT(!Again.Open().LostSomething() && SameState(Again.State(), S.State()));
}

TEST(ABusyDiskIsNotMistakenForAnEmptyOne)
{
	SimDisk Disk;
	Store First(Disk, "slot");
	EXPECT(!First.Commit({{MakeKey(1), MakeBlob("too early")}}, 1)); // Not opened yet.
	First.Open();
	EXPECT(First.Commit({{MakeKey(1), MakeBlob("x")}}, 1));
	const auto Before = Disk.Files;

	Disk.bUnreadable = true;
	Store Second(Disk, "slot");
	EXPECT(Second.Open().Result == Outcome::Unreadable);
	Disk.bUnreadable = false;
	EXPECT(!Second.Commit({{MakeKey(1), MakeBlob("y")}}, 2));
	EXPECT(!Second.Compact(2));
	EXPECT(Disk.Files == Before);
}

TEST(FilesFromANewerFormatAreLeftAlone)
{
	SimDisk Disk;
	Store First(Disk, "slot");
	First.Open();
	EXPECT(First.Commit({{MakeKey(1), MakeBlob("x")}}, 1));
	// Raise the version in the first record and repair its checksums: valid, but from the future.
	for (auto& [Path, F] : Disk.Files)
	{
		F.Data[48] = 9;
		const std::uint32_t BodyCrc = Crc32(F.Data.data() + 48, 12);
		std::memcpy(F.Data.data() + 40, &BodyCrc, 4);
		const std::uint32_t HeaderCrc = Crc32(F.Data.data(), 44);
		std::memcpy(F.Data.data() + 44, &HeaderCrc, 4);
	}
	const auto Before = Disk.Files;
	Store Second(Disk, "slot");
	EXPECT(Second.Open().Result == Outcome::NewerFormat);
	EXPECT(!Second.Commit({{MakeKey(1), MakeBlob("y")}}, 2));
	EXPECT(Disk.Files == Before);
}
