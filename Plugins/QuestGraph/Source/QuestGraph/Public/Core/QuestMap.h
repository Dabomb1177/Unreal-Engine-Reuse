#pragma once

#include "Core/QuestProgram.h"

/**
 * What a quest file expects of the map and of the game's code. The checker takes all of that for granted, so a file
 * that passes can still be impossible to play: here is what it needs, and whether the map has it.
 */
namespace reuse::questgraph
{
/** A trigger as it stands on the map. Event and Fact are empty where they are not set. */
struct MapTrigger
{
	std::string Name; // for messages
	std::string Event;
	std::string Fact, Inside, Outside;
};

/** For each fact whether any condition asks for it. */
std::vector<bool> FactsThatAreRead(const Program& P);

/** Everything that the map and the code have to provide, a line each. */
std::vector<std::string> NeedsOf(const Program& P);

/**
 * What does not fit together: events, facts and values that the file does not know, and those that it needs and no
 * trigger provides. Facts and events with `from code` and `world event`s need no trigger.
 */
std::vector<std::string> CompareMap(const Program& P, const std::vector<MapTrigger>& Triggers);
}
