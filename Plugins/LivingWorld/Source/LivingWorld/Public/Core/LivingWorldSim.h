#pragma once

#include "Core/LivingWorldTypes.h"

#include <span>
#include <string_view>

namespace reuse::livingworld
{
/** What a faction believes about a region: possibly old, and less exact the further away it is. */
struct Belief
{
	i32 Owner = kNone;
	i64 Soldiers = 0;
	i64 People = 0;
	i64 Food = 0;
	i32 Walls = 0;
	i32 Hunger = 0;
	i64 AgeDays = 0;
};

struct CatchUpResult
{
	i64 SimulatedHours = 0;
	i64 SkippedHours = 0;
};

/**
 * A world that goes on without players. Equal setups and equal calls give equal worlds.
 *
 * Add time with AddHours and spend it with StepOne, which does one small piece of work. All
 * queries may be made between any two steps.
 */
class World
{
public:
	/** Empty: nothing exists and nothing happens until Reset or Load. */
	World();
	explicit World(const Setup& InSetup) { Reset(InSetup); }

	/** Builds a new world and simulates its past. Bad setup values are corrected. */
	void Reset(const Setup& InSetup);
	/** The same, but the past is owed like any other time: the world is ready once StepOne returns false. */
	void Begin(const Setup& InSetup);

	void AddHours(i64 Hours);
	/** Returns false when no time is owed. */
	bool StepOne();
	void Run(i64 Hours);
	/** Owes the time that passed while nobody was there, up to a limit. */
	CatchUpResult CatchUp(i64 Hours, i32 MaxDays);
	i64 HoursOwed() const { return S.Until - S.Now; }

	/** Simulates these regions by the hour, with caravans spread along the road, and all others by the day. */
	void SetFocus(std::span<const i32> RegionsNearPlayers);

	/** Returns kNone for an empty key, or when every place is taken by someone the world still remembers. */
	i32 FindOrAddPlayer(std::string_view Key, std::string_view Name = {});
	i32 FindPlayer(std::string_view Key) const;
	DeedOutcome Report(const Deed& What);
	/** For games with their own monsters: how dangerous a region is, per mille. */
	bool SetDanger(i32 Region, i32 PerMille);
	/** All of history then speaks of it by that name. */
	bool NameRegion(i32 Region, std::string_view Name);
	/** The land closest to one of Near that is not in Taken, or kNone if there is none left. */
	i32 ChooseLand(std::span<const i32> Near, std::span<const i32> Taken) const;

	const State& Get() const { return S; }
	double Price(i32 Region, Good What) const;
	/** From -1000 to 1000. */
	i32 Attitude(i32 Who, i32 Other) const;
	i32 AttitudeToPlayer(i32 Who, i32 Player) const;
	PactKind PactBetween(i32 One, i32 Other) const;
	Belief Believes(i32 Who, i32 At) const;
	i32 TravelHours(i32 From, i32 To) const;
	std::span<const i32> Neighbours(i32 Region) const;

	const Event* FindEvent(Id Wanted) const;
	const Person* FindPerson(Id Wanted) const;
	const Party* FindParty(Id Wanted) const;

	/** The event, what caused it, what caused that, and so on. */
	std::vector<Id> CausesOf(Id Wanted) const;
	/** Best first. */
	std::vector<Arc> FindArcs() const;
	/** Most urgent first. Everything in them is true now. */
	std::vector<QuestSeed> FindQuests() const;

	std::string NameOf(Actor Who) const;
	std::string Describe(const Event& What) const;
	std::string Describe(const Rumour& What) const;
	/** One sentence per step from the event back to its first cause. */
	std::string Explain(Id Wanted) const;
	/** The most important events in order, and the arcs they form. */
	std::string TellHistory(i32 MaxEvents) const;

	std::vector<std::uint8_t> Save() const;
	/** Changes nothing and returns false if the data is not a valid world. */
	bool Load(std::span<const std::uint8_t> Data);
	u64 Hash() const;
	/** Checks every rule the state must obey. Explains the first one broken. */
	bool Validate(std::string* Why = nullptr) const;
	/** Counts everything there is. Equal to what the ledger says, always. */
	void CountAll(Stock& Goods, i64& People) const;

private:
	struct Option;
	enum class Outcome : std::uint8_t { Won, Lost, CalledOff };

	// Numbers
	std::uint32_t Next();
	double Unit() { return Next() / 4294967296.0; }
	bool Chance(double Probability) { return Unit() < Probability; }
	i32 Between(i32 Low, i32 High);
	i64 Round(double Value); // up or down at random, so that it is right on average

	// Setup
	void BuildMap(const Setup& InSetup);
	void BuildFactions(const Setup& InSetup);
	void BuildDerived();
	std::string NewName(i32 Which);

	// Regions
	void StepRegion(i32 Index);
	void Trade(i32 Index, double Days);
	void Emigrate(i32 Index, double Days);
	void DailyRegion(i32 Index);
	double DailyNeed(const Region& Place, i32 What) const;
	double PriceAt(const Region& Place, i32 What) const;
	double Misery(const Region& Place) const;
	void Make(Region& Place, i32 What, i64 Amount);
	void Use(Region& Place, i32 What, i64 Amount);
	void Die(i64& From, i64 Amount);

	// Parties
	Party& Send(PartyKind Kind, i32 Owner, i32 From, i32 Goal);
	void NextLeg(Party& Group, i64 StartHour);
	void StepParty(i32 Index);
	void Rob(Party& Group);
	bool Arrive(Party& Group);
	void GoHome(Party& Group);
	void Unload(Party& Group, Region& Place);
	void Disband(Party& Group, i32 At);
	bool IsFine(const Party& Group) const;
	void SplitParties();
	void MergeParties();

	// War
	bool Assault(Party& Army);
	void StepBattle(i32 Index);
	void FightRound(Battle& Fight);
	void EndBattle(i32 Index, Outcome Result);
	bool Sack(Party& Raiders);
	void TakeRegion(i32 Index, i32 NewOwner);
	/** Returns how many rise, and adds the call to arms to history if somebody made one. */
	i64 RiseUp(i32 Index, Actor Rouser = {}, bool Secret = false, Id* Call = nullptr);
	void CheckAlive(i32 Index, Id Cause, i32 Killer);
	i32 AddFaction(i32 Parent, i32 At, Id Founder);
	double Defence(const Region& Place) const;

	// Politics
	void Council(i32 Index);
	void Consider(Option& Best, const Option& New) const;
	void Execute(i32 Index, const Option& Choice);
	void Survey(i32 Index);
	void AnswerAllies(i32 Index);
	void Recruit(i32 Index);
	void Garrison(i32 Index);
	void ConsiderDiplomacy(i32 Index, Option& Best);
	void ConsiderWar(i32 Index, Option& Best);
	void ConsiderHome(i32 Index, Option& Best);
	double PactUtility(i32 Me, i32 Other, PactKind Kind) const;
	double PeaceUtility(i32 Me, i32 Other) const;
	double RegionValue(i32 Me, i32 Index) const;
	double WinChance(double Attack, double Defend) const { return Attack * Attack / (Attack * Attack + Defend * Defend + 1); }
	double AttackStrength(i32 Me, i32 Target) const;
	void MakePact(i32 One, i32 Other, PactKind Kind, EventKind Happened, Id Cause);
	void DeclareWar(i32 By, i32 On, Id Cause, Id Second);
	void EndWar(i32 One, i32 Other, Id Cause);
	Pact& PactRef(i32 One, i32 Other);
	const Pact& PactRef(i32 One, i32 Other) const;
	void Feel(i32 Who, Actor About, i64 Points, Id Because);
	View* ViewOf(i32 Who, Actor About);
	void CheckStanding(i32 Who, i32 Player, Id Cause);

	// People
	void StepPerson(i32 Index);
	Person& AddPerson(i32 InFaction, i32 At, Role Job, i32 Age);
	void Kill(Id Who, EventKind How, Actor By, i32 At, Id Cause, bool Secret);
	void Succeed(i32 InFaction, Id Cause);
	void Remember(Person& Who, Actor About, i32 Feeling, Id Because, Tie Lost = Tie::None);
	void KeepCourt(i32 InFaction);
	void Exile(i32 InFaction, i32 Killer, Id Because);
	Person* PersonRef(Id Wanted);
	Id PickPerson(i32 InFaction, Role Job) const;
	Traits NatureOf(i32 InFaction) const;

	// News
	Id Record(EventKind Kind, i32 At, Actor By, Actor To, i64 Amount, Id Cause, Id Second = 0, Id Person = 0, bool Secret = false);
	void SpreadRumours(i32 Index);
	void AddRumour(Region& Place, const Rumour& New);
	void Hear(i32 Who, Id What, Actor Blamed, i64 Amount);
	void Reveal(i32 Which);
	Actor Suspect(i32 At, const Event& What);
	void DeliverCouriers();
	void PruneEvents();
	void PrunePeople();
	void EndDay();

	// Telling
	std::string Tell(const Event& What, bool bShort = false) const;
	std::string Tell(const Event& What, Actor Blamed, i64 Amount) const;
	std::string TellActor(const Event& What, bool bDoer) const;
	std::string TellReason(const Event& What, Id& Told) const;

	i32 UnitCount() const;
	bool DoUnit(i32 Index);
	bool AnythingFine() const;
	bool IsDay() const { return S.Now % kHoursPerDay == 0; }
	i32 RegionCount() const { return i32(S.Regions.size()); }
	i32 FactionCount() const { return i32(S.Factions.size()); }

	State S;

	// Rebuilt from S, never saved.
	std::vector<i32> Links;               // neighbours of all regions, one after the other
	std::vector<i32> LinkHours;
	std::vector<i32> LinkStart;
	std::vector<i32> Shortest;            // travel hours between every two regions
	std::vector<std::int16_t> Towards;    // the neighbour to go to first
	std::vector<Belief> Reports;          // what the faction in council believes about each region
};
}
