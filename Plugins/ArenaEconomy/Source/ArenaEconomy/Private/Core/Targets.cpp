#include "Core/Targets.h"

#include <algorithm>

namespace reuse::arenaeconomy
{
void TargetBook::Reset(std::size_t NewCapacity, std::size_t InRules)
{
	Targets.assign(std::max<std::size_t>(NewCapacity, 1), {});
	Free.clear();
	for (std::size_t N = Targets.size(); N > 0; --N)
	{
		Free.push_back(std::int32_t(N) - 1);
	}
	ById.clear();
	ById.reserve(Targets.size());
	Rules = InRules;
	Newest = Oldest = -1;
}

void TargetBook::Unlink(std::int32_t Slot)
{
	Target& T = At(Slot);
	(T.Newer >= 0 ? At(T.Newer).Older : Newest) = T.Older;
	(T.Older >= 0 ? At(T.Older).Newer : Oldest) = T.Newer;
	T.Newer = T.Older = -1;
}

void TargetBook::LinkNewest(std::int32_t Slot)
{
	At(Slot).Older = Newest;
	(Newest >= 0 ? At(Newest).Newer : Oldest) = Slot;
	Newest = Slot;
}

TargetBook::Target& TargetBook::Touch(std::uint64_t Id)
{
	if (const auto Found = ById.find(Id); Found != ById.end())
	{
		if (Found->second != Newest)
		{
			Unlink(Found->second);
			LinkNewest(Found->second);
		}
		return At(Found->second);
	}
	if (Free.empty())
	{
		Forget(At(Oldest).Id);
	}
	const std::int32_t Slot = Free.back();
	Free.pop_back();
	At(Slot).Id = Id;
	At(Slot).bDead = false;
	At(Slot).Damage = 0;
	At(Slot).Helpers.clear();
	ById.emplace(Id, Slot);
	LinkNewest(Slot);
	return At(Slot);
}

TargetBook::Helper& TargetBook::HelperOf(Target& Of, std::int32_t Player) const
{
	const auto Found = std::find_if(Of.Helpers.begin(), Of.Helpers.end(), [Player](const Helper& H) { return H.Player == Player; });
	if (Found != Of.Helpers.end())
	{
		return *Found;
	}
	Of.Helpers.push_back({Player, 0, 0, std::vector<std::uint16_t>(Rules)});
	return Of.Helpers.back();
}

void TargetBook::Forget(std::uint64_t Id)
{
	if (const auto Found = ById.find(Id); Found != ById.end())
	{
		Unlink(Found->second);
		Free.push_back(Found->second);
		ById.erase(Found);
	}
}

void TargetBook::ForgetPlayer(std::int32_t Player)
{
	for (Target& T : Targets)
	{
		std::erase_if(T.Helpers, [Player](const Helper& H) { return H.Player == Player; });
	}
}
}
