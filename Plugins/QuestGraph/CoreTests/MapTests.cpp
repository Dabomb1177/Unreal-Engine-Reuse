#include "Core/QuestMap.h"
#include "QuestReference.h"

using namespace questtest;

namespace
{
const std::string Vault = R"(world fact power: bool only rises from code
world player fact zone: outside | altar | vault
world player fact floor: 0..3
world player fact down: bool from code
world player fact unused: bool
event take_fuse
event pull_lever
event board_truck from code
event nobody_listens
world event boss_killed
quest q
  step a
    on take_fuse
    reward points 500 to player
  step b
    on pull_lever if player.zone == altar and player.floor > 1
  step c
    on board_truck if player.zone == vault and not player.down
  step d
    on boss_killed if power
    reward trophy
)";

const std::vector<MapTrigger> Complete{{"Shelf", "take_fuse", "", "", ""}, {"Lever", "pull_lever", "", "", ""},
	{"Altar", "", "zone", "altar", "outside"}, {"Door", "", "zone", "vault", "outside"}, {"Stairs", "", "floor", "2", "1"}};

std::string Lines(const std::vector<std::string>& Texts)
{
	std::string All;
	for (const std::string& Text : Texts)
	{
		All += Text + "\n";
	}
	return All;
}

std::string With(std::vector<MapTrigger> Triggers, const MapTrigger& Extra)
{
	Triggers.push_back(Extra);
	return Lines(CompareMap(*Read(Vault), Triggers));
}
}

TEST(SaysWhatTheMapLacks)
{
	const std::shared_ptr<const Program> P = Read(Vault);
	REQUIRE(P);
	EXPECT_EQ(Lines(CompareMap(*P, Complete)), "");
	EXPECT_EQ(Lines(CompareMap(*P, {})),
		"no trigger on the map raises event take_fuse (line 6), which step a waits for. Place one, or write `from code` behind the event if code raises it\n"
		"no trigger on the map raises event pull_lever (line 7), which step b waits for. Place one, or write `from code` behind the event if code raises it\n"
		"no trigger on the map sets fact zone (line 2) to altar. Place one, or write `from code` behind the fact if code sets it\n"
		"no trigger on the map sets fact zone (line 2) to vault. Place one, or write `from code` behind the fact if code sets it\n"
		"no trigger on the map sets fact floor (line 3). Place one, or write `from code` behind the fact if code sets it\n");
}

TEST(SaysWhatTheFileDoesNotKnow)
{
	EXPECT_EQ(With(Complete, {"Box", "take_fuze", "", "", ""}),
		"trigger Box raises event take_fuze, which the quest file does not have; did you mean take_fuse?\n");
	EXPECT_EQ(With(Complete, {"Box", "", "zoned", "altar", "outside"}),
		"trigger Box sets fact zoned, which the quest file does not have; did you mean zone?\n");
	EXPECT_EQ(With(Complete, {"Box", "", "zone", "alter", "outside"}),
		"trigger Box sets fact zone to alter, which is none of its values; did you mean altar?\n");
	EXPECT_EQ(With(Complete, {"Box", "", "zone", "altar", "false"}),
		"trigger Box sets fact zone to false, which is none of its values\n");
	EXPECT_EQ(With(Complete, {"Box", "", "power", "true", "false"}),
		"trigger Box sets fact power, which is not a `world player` fact, so a trigger cannot keep it for each player\n");
	EXPECT_EQ(With(Complete, {"Box", "", "", "", ""}), "trigger Box has neither an Event nor a Fact, so it does nothing\n");
	EXPECT_EQ(With(Complete, {"Box", "player_left", "", "", ""}), "trigger Box raises event player_left, which happens by itself and cannot be raised\n");
	// These are fine: an event that nothing waits for now, one that code raises too, and one that nobody has done.
	EXPECT_EQ(With(Complete, {"Box", "nobody_listens", "", "", ""}), "");
	EXPECT_EQ(With(Complete, {"Box", "board_truck", "", "", ""}), "");
	EXPECT_EQ(With(Complete, {"Box", "boss_killed", "", "", ""}), "");
}

TEST(ListsWhatAFileNeeds)
{
	EXPECT_EQ(Lines(NeedsOf(*Read(Vault))),
		"trigger with Event = take_fuse\n"
		"trigger with Event = pull_lever\n"
		"trigger with Fact = zone, ValueInside = altar, ValueOutside = outside\n"
		"trigger with Fact = zone, ValueInside = vault, ValueOutside = outside\n"
		"trigger with Fact = floor\n"
		"code that calls RaiseEvent: board_truck\n"
		"code that calls RaiseEvent: boss_killed\n"
		"code that calls SetFact: power\n"
		"code that calls SetFact: down (for a player)\n"
		"code bound to OnReward: points (amount)\n"
		"code bound to OnReward: trophy\n");
}
