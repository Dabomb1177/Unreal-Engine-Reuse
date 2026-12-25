#pragma once

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace reuse::arenaeconomy
{
/**
 * Who hurt which enemy, how much, and how often that was paid. Remembers the enemies touched last,
 * up to a fixed number. A dead one stays known, so reporting a kill twice pays once.
 */
class TargetBook
{
public:
	struct Helper
	{
		std::int32_t Player = -1;
		double Damage = 0;
		double LastHit = 0;
		std::vector<std::uint16_t> Paid; // for each earning rule
	};

	struct Target
	{
		std::uint64_t Id = 0;
		bool bDead = false;
		double Damage = 0;
		std::vector<Helper> Helpers;

	private:
		friend class TargetBook;
		std::int32_t Newer = -1;
		std::int32_t Older = -1;
	};

	void Reset(std::size_t NewCapacity, std::size_t InRules);
	/** Finds or creates the target and makes it the most recent. The reference is valid until the next call. */
	Target& Touch(std::uint64_t Id);
	Helper& HelperOf(Target& Of, std::int32_t Player) const;
	void Forget(std::uint64_t Id);
	void ForgetPlayer(std::int32_t Player);
	std::size_t Size() const { return ById.size(); }
	std::size_t Capacity() const { return Targets.size(); }

private:
	void Unlink(std::int32_t Slot);
	void LinkNewest(std::int32_t Slot);
	Target& At(std::int32_t Slot) { return Targets[std::size_t(Slot)]; }

	std::vector<Target> Targets;
	std::vector<std::int32_t> Free;
	std::unordered_map<std::uint64_t, std::int32_t> ById;
	std::size_t Rules = 0;
	std::int32_t Newest = -1;
	std::int32_t Oldest = -1;
};
}
