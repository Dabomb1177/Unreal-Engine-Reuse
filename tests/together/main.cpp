// Plays matches and prints one line of JSON for each. tests/test_together.py runs it.
//   together [--seed 1] [--seeds 1] [--players 4] [--from 1] [--rounds 15] [--hz 30] [--clutter 14] [--off Name]... [--verbose]
#include "Match.h"

#include <chrono>
#include <cstdlib>
#include <cstring>

using namespace together;

namespace
{
bool* Find(Switches& On, const char* Name)
{
	const std::pair<const char*, bool*> All[] = {{"HordeNav", &On.HordeNav}, {"AntiStuck", &On.AntiStuck}, {"Replacing", &On.Replacing},
		{"CrowdBudget", &On.CrowdBudget}, {"AntiStuckAsksHorde", &On.AntiStuckAsksHorde}, {"HordeIsTold", &On.HordeIsTold},
		{"HordeGetsBack", &On.HordeGetsBack}, {"DirectorKnowsWhy", &On.DirectorKnowsWhy}, {"FullRateWhileFreed", &On.FullRateWhileFreed},
		{"DoorTellsHorde", &On.DoorTellsHorde}, {"DoorTellsDirector", &On.DoorTellsDirector}, {"PoolForgetsPoints", &On.PoolForgetsPoints},
		{"DeadLeaveHorde", &On.DeadLeaveHorde}, {"HordePassesDowned", &On.HordePassesDowned}};
	for (const auto& [Known, Value] : All) { if (!std::strcmp(Name, Known)) { return Value; } }
	return nullptr;
}
}

int main(int Argc, char** Argv)
{
	std::setvbuf(stdout, nullptr, _IOLBF, 1 << 12);
	Setup How;
	int Seeds = 1;
	for (int I = 1; I < Argc; ++I)
	{
		const std::string Name = Argv[I];
		if (Name == "--verbose") { How.bVerbose = true; continue; }
		const char* Value = I + 1 < Argc ? Argv[++I] : "";
		if (Name == "--seed") { How.Seed = std::strtoull(Value, nullptr, 10); }
		else if (Name == "--seeds") { Seeds = std::atoi(Value); }
		else if (Name == "--players") { How.Players = std::clamp(std::atoi(Value), 1, 4); }
		else if (Name == "--from") { How.FirstRound = std::atoi(Value); }
		else if (Name == "--rounds") { How.LastRound = std::atoi(Value); }
		else if (Name == "--hz") { How.Hz = std::clamp(std::atof(Value), 5.0, 240.0); }
		else if (Name == "--clutter") { How.Clutter = std::atoi(Value); }
		else if (bool* Switch = Name == "--off" ? Find(How.On, Value) : nullptr) { *Switch = false; }
		else { std::fprintf(stderr, "unknown argument %s %s\n", Name.c_str(), Value); return 2; }
	}
	const Map Place;
	for (int I = 0; I < Seeds; ++I, ++How.Seed)
	{
		const auto Start = std::chrono::steady_clock::now();
		const Result R = Match(Place, How).Play();
		const double Took = std::chrono::duration<double>(std::chrono::steady_clock::now() - Start).count();
		const auto Number = [](const char* Name, double Value) { std::printf(", \"%s\": %.10g", Name, Value); };
		std::printf("{\"seed\": %llu, \"players\": %d, \"hz\": %g", static_cast<unsigned long long>(How.Seed), How.Players, How.Hz);
		Number("working_replaced", R.WorkingReplaced); Number("seen_appearing", R.SeenAppearing); Number("seen_moved", R.SeenMoved);
		Number("wrong_points", R.WrongPoints); Number("wrong_counts", R.WrongCounts); Number("over_budget", R.OverBudget);
		Number("endless_rounds", R.EndlessRounds); Number("left_lent", R.LeftLent);
		Number("moved_by_two", R.MovedByTwo); Number("slow_while_freed", R.SlowWhileFreed); Number("no_way_seconds", R.NoWaySeconds);
		Number("rounds", R.Rounds); Number("lost", R.bLost); Number("kills", R.Kills); Number("spawned", R.Spawned); Number("spawned_behind_doors", R.SpawnedBehindDoors);
		Number("replaced", R.Replaced); Number("replaced_in_view", R.ReplacedInView); Number("doors", R.Doors); Number("most_alive", R.MostAlive);
		Number("downs", R.Downs); Number("seconds", R.Seconds); Number("longest_round", R.LongestRound); Number("stuck_often", R.StuckOften);
		Number("stuck_seconds", R.StuckSeconds); Number("longest_stuck", R.LongestStuck); Number("longest_idle", R.LongestIdle); 
		Number("zombie_seconds", R.ZombieSeconds); Number("arrivals", R.Arrivals); Number("arrival_seconds", R.ArrivalSeconds / std::max(1, R.Arrivals));
		Number("noticed", R.Noticed); Number("freed", R.Freed); Number("given_up", R.GivenUp); Number("relocated", R.Relocated); Number("squeezed", R.Squeezed); Number("climbed_out", R.ClimbedOut); Number("over_downed", R.OverDowned);
		Number("moves_per_frame", R.MovesPerFrame); Number("most_sweeps", R.MostSweeps);
		std::printf(", \"hash\": \"%016llx\", \"took\": %.2f}\n", static_cast<unsigned long long>(R.Hash), Took);
	}
	return 0;
}
