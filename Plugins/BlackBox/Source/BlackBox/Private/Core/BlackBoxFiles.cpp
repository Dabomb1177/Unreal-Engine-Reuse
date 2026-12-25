#include "Core/BlackBoxFiles.h"

#include <algorithm>
#include <map>
#include <set>
#include <tuple>

namespace reuse::blackbox
{
namespace
{
constexpr std::string_view FileEnding = ".bbox";
constexpr std::string_view LaneNames[] = {"detail", "main"};

struct FileParts
{
	std::string_view Stem;
	Lane Which = Lane::Detail;
	std::string_view Segment;
};

/** Splits "Stem.main.0001.bbox". False for every other name. */
bool SplitName(std::string_view Name, FileParts& Parts)
{
	if (!Name.ends_with(FileEnding))
	{
		return false;
	}
	Name.remove_suffix(FileEnding.size());
	const std::size_t SegmentDot = Name.rfind('.');
	const std::size_t LaneDot = SegmentDot == Name.npos || SegmentDot == 0 ? Name.npos : Name.rfind('.', SegmentDot - 1);
	if (LaneDot == Name.npos)
	{
		return false;
	}
	Parts.Segment = Name.substr(SegmentDot + 1);
	Parts.Stem = Name.substr(0, LaneDot);
	const std::string_view LaneName = Name.substr(LaneDot + 1, SegmentDot - LaneDot - 1);
	Parts.Which = LaneName == LaneNames[1] ? Lane::Main : Lane::Detail;
	return (LaneName == LaneNames[0] || LaneName == LaneNames[1]) && !Parts.Segment.empty()
		&& std::all_of(Parts.Segment.begin(), Parts.Segment.end(), [](char C) { return C >= '0' && C <= '9'; });
}
}

std::string FileName(std::string_view Stem, Lane Which, std::uint32_t Segment)
{
	std::string Digits = std::to_string(Segment);
	Digits.insert(0, Digits.size() < 4 ? 4 - Digits.size() : 0, '0');
	return std::string(Stem) + "." + std::string(LaneNames[std::size_t(Which)]) + "." + Digits + std::string(FileEnding);
}

std::vector<std::string> PlanRotation(std::vector<StoredFile> Files, std::uint64_t MaxTotalBytes,
	std::span<const std::string> InUse)
{
	std::erase_if(Files, [](const StoredFile& F) { FileParts Parts; return !SplitName(F.Name, Parts); });
	std::sort(Files.begin(), Files.end(), [](const StoredFile& A, const StoredFile& B)
	{
		FileParts X, Y;
		SplitName(A.Name, X);
		SplitName(B.Name, Y);
		const auto Key = [](const FileParts& P, const StoredFile& F)
		{
			return std::make_tuple(P.Stem, P.Segment.size(), P.Segment, std::string_view(F.Name));
		};
		return Key(X, A) < Key(Y, B);
	});
	std::uint64_t Total = 0, Main = 0;
	std::set<std::string_view> Busy(InUse.begin(), InUse.end()), Running;
	std::map<std::pair<std::string_view, Lane>, std::string_view> Newest; // of each recording and lane
	for (const StoredFile& F : Files)
	{
		FileParts Parts;
		SplitName(F.Name, Parts);
		Total += F.Size;
		Main += Parts.Which == Lane::Main ? F.Size : 0;
		Newest[{Parts.Stem, Parts.Which}] = F.Name;
		if (F.IdleSeconds < 60)
		{
			Busy.insert(F.Name);
			Running.insert(Parts.Stem);
		}
	}
	for (const auto& [Which, Name] : Newest)
	{
		if (Running.contains(Which.first))
		{
			Busy.insert(Name); // open, even if nothing important has happened for a while
		}
	}
	std::vector<std::string> Doomed;
	const auto Delete = [&](Lane Which, auto Enough)
	{
		for (const StoredFile& F : Files)
		{
			FileParts Parts;
			SplitName(F.Name, Parts);
			if (Parts.Which == Which && !Enough() && Busy.insert(F.Name).second) // which also keeps it from being deleted twice
			{
				Total -= F.Size;
				Main -= Which == Lane::Main ? F.Size : 0;
				Doomed.push_back(F.Name);
			}
		}
	};
	Delete(Lane::Main, [&] { return Total <= MaxTotalBytes || Main <= MaxTotalBytes / 2; });
	Delete(Lane::Detail, [&] { return Total <= MaxTotalBytes; });
	Delete(Lane::Main, [&] { return Total <= MaxTotalBytes; });
	return Doomed;
}
}
