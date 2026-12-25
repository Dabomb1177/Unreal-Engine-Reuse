// A disk in memory that can lose power at any byte, and the small helpers every test here uses.
#pragma once

#include "Core/PersistStorage.h"
#include "coretest.h"

#include <algorithm>
#include <map>
#include <string>
#include <vector>

namespace reuse::worldpersist::testing
{
struct Random
{
	std::uint64_t State;
	explicit Random(std::uint64_t Seed) : State(Seed * 0x9E3779B97F4A7C15ull + 1) {}
	std::uint64_t Next()
	{
		State ^= State << 13;
		State ^= State >> 7;
		State ^= State << 17;
		return State * 0x2545F4914F6CDD1Dull;
	}
	std::uint64_t Below(std::uint64_t Limit) { return (Next() >> 16) % Limit; }
	bool Chance(int Percent) { return Below(100) < static_cast<std::uint64_t>(Percent); }
};

/** What is left of data that was never flushed when the power goes. */
enum class PowerCut { KeepAll, DropAll, Scramble };

class SimDisk final : public IFileSystem
{
public:
	struct File
	{
		Bytes Data;
		std::size_t Durable = 0;
		bool operator==(const File&) const = default;
	};
	std::map<std::string, File> Files;

	/** Steps until the crash: one for each byte appended and one for each other operation. */
	std::uint64_t StepsLeft = ~0ull;
	std::uint64_t StepsUsed = 0;
	bool bCrashed = false;
	/** Fails operations without crashing, as a full or busy disk does. */
	bool bFull = false;
	bool bUnreadable = false;
	/** Every path that starts with this can be listed but not read, written or removed: another program holds it. */
	std::string Locked = "?";
	/** Percent of operations that report a failure by themselves. Some of them did their work all the same. */
	int Flaky = 0;
	Random Moods{1};
	/**
	 * Journaling file systems bring names to the disk in the order in which they were changed. Without this they
	 * arrive in any order, and only flushing a file makes sure that its own name lasts.
	 */
	bool bNamesInOrder = true;

	bool List(const std::string& Folder, std::vector<std::string>& Names) override
	{
		if (bCrashed || bUnreadable || Moody())
		{
			return false;
		}
		const std::string Prefix = Folder.empty() ? "" : Folder + "/";
		for (const auto& [Path, F] : Files)
		{
			if (Path.starts_with(Prefix))
			{
				const std::string Name = Path.substr(Prefix.size(), Path.find('/', Prefix.size()) - Prefix.size());
				if (Names.empty() || Names.back() != Name)
				{
					Names.push_back(Name);
				}
			}
		}
		return true;
	}

	ReadStatus Read(const std::string& Path, Bytes& Content) override
	{
		if (bCrashed || bUnreadable || Path.starts_with(Locked) || Moody())
		{
			return ReadStatus::Failed;
		}
		const auto Found = Files.find(Path);
		if (Found == Files.end())
		{
			return ReadStatus::Missing;
		}
		Content = Found->second.Data;
		return ReadStatus::Ok;
	}

	bool Append(const std::string& Path, const std::uint8_t* Data, std::size_t Size) override
	{
		if (bCrashed || Path.starts_with(Locked))
		{
			return false;
		}
		if (!Files.contains(Path))
		{
			Undo.push_back({Path, "", {}});
		}
		File& F = Files[Path];
		const bool bMoody = Moody();
		const std::size_t Taken = bFull ? Size / 2 : bMoody ? Moods.Below(Size + 1) : Size;
		const std::size_t Allowed = static_cast<std::size_t>(std::min<std::uint64_t>(Taken, StepsLeft));
		F.Data.insert(F.Data.end(), Data, Data + Allowed);
		Use(Size);
		return !bCrashed && !bFull && !bMoody;
	}

	bool Flush(const std::string& Path) override
	{
		const bool bMoody = Moody();
		if (!Use(1) || bFull || Path.starts_with(Locked) || (bMoody && Moods.Chance(50)))
		{
			return false;
		}
		Files[Path].Durable = Files[Path].Data.size();
		if (bNamesInOrder)
		{
			Undo.clear();
		}
		else
		{
			std::string Name = Path;
			for (std::size_t I = Undo.size(); I-- > 0;)
			{
				if (Undo[I].To == Name)
				{
					Name = Undo[I].From;
					Undo.erase(Undo.begin() + static_cast<std::ptrdiff_t>(I));
				}
			}
		}
		return !bMoody;
	}

	bool Rename(const std::string& From, const std::string& To) override
	{
		const bool bMoody = Moody();
		if (!Use(1) || !Files.contains(From) || Files.contains(To) || From.starts_with(Locked) || (bMoody && Moods.Chance(50)))
		{
			return false;
		}
		Files[To] = Files[From];
		Files.erase(From);
		Undo.push_back({To, From, {}});
		return !bMoody;
	}

	bool Remove(const std::string& Path) override
	{
		if (!Use(1) || !Files.contains(Path) || Path.starts_with(Locked) || Moody())
		{
			return false;
		}
		Undo.push_back({"", Path, Files[Path]});
		Files.erase(Path);
		return true;
	}

	/** Turns this into what a restarted machine finds. */
	void Restart(PowerCut Mode, Random& Dice)
	{
		if (Mode != PowerCut::KeepAll)
		{
			// Creating, renaming and removing files also reaches the disk late.
			const std::size_t Lost = Mode == PowerCut::DropAll ? Undo.size() : Dice.Below(Undo.size() + 1);
			std::vector<std::string> Arrived;
			for (std::size_t Done = 0; !Undo.empty(); ++Done)
			{
				const Undone U = Undo.back();
				Undo.pop_back();
				const bool bNeeded = std::find(Arrived.begin(), Arrived.end(), U.To) != Arrived.end();
				if (bNamesInOrder || Mode == PowerCut::DropAll ? Done >= Lost : bNeeded || Dice.Chance(50))
				{
					Arrived.push_back(U.From); // What happened to the same file before must have arrived too.
					continue;
				}
				if (U.To.empty())
				{
					Files[U.From] = U.Removed;
				}
				else if (U.From.empty())
				{
					Files.erase(U.To);
				}
				else
				{
					Files[U.From] = Files[U.To];
					Files.erase(U.To);
				}
			}
			for (auto& [Path, F] : Files)
			{
				const std::size_t Loose = F.Data.size() - F.Durable;
				const std::size_t Kept = F.Durable + (Mode == PowerCut::DropAll ? 0 : Dice.Below(Loose + 1));
				if (Mode == PowerCut::Scramble && Dice.Chance(50))
				{
					// The file got its new length, but some of the content never arrived.
					const bool bZeros = Dice.Chance(50);
					for (std::size_t I = Kept; I < F.Data.size(); ++I)
					{
						F.Data[I] = bZeros ? std::uint8_t(0) : static_cast<std::uint8_t>(Dice.Next() >> 32);
					}
				}
				else
				{
					F.Data.resize(Kept);
				}
			}
		}
		for (auto& [Path, F] : Files)
		{
			F.Durable = F.Data.size();
		}
		Undo.clear();
		StepsLeft = ~0ull;
		StepsUsed = 0;
		bCrashed = false;
	}

private:
	/** Created: To. Renamed: From and To. Removed: From. */
	struct Undone
	{
		std::string To;
		std::string From;
		File Removed;
	};

	bool Moody() { return Flaky > 0 && Moods.Chance(Flaky); }

	bool Use(std::uint64_t Steps)
	{
		if (bCrashed || Steps > StepsLeft)
		{
			StepsLeft = 0;
			bCrashed = true;
			return false;
		}
		StepsLeft -= Steps;
		StepsUsed += Steps;
		return true;
	}

	std::vector<Undone> Undo;
};

inline Key MakeKey(std::uint64_t N, std::uint8_t Space = 0) { return {Space, {N, N * 7 + 1}}; }

inline Blob MakeBlob(std::string_view Text) { return std::make_shared<const Bytes>(Text.begin(), Text.end()); }

inline bool SameState(const StateMap& L, const StateMap& R)
{
	return L.size() == R.size() && std::all_of(L.begin(), L.end(), [&R](const auto& Entry)
	{
		const auto Other = R.find(Entry.first);
		return Other != R.end() && SameBlob(Entry.second, Other->second);
	});
}
}
