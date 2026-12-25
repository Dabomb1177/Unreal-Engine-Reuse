#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

/**
 * The state of a simulated world. Everything that is simulated is an integer: goods and people can
 * then be conserved exactly, and no value can become NaN. "Per mille" values run from 0 to 1000.
 */
namespace reuse::livingworld
{
using i32 = std::int32_t;
using i64 = std::int64_t;
using u64 = std::uint64_t;

/** Names an event, person, party or battle. Ids only grow, so they also order things in time. 0 is none. */
using Id = std::uint32_t;

constexpr i32 kNone = -1;
constexpr i32 kHoursPerDay = 24;
constexpr i32 kMaxRegions = 256;
constexpr i32 kMaxFactions = 64;
constexpr i32 kMaxPlayers = 256;
constexpr i32 kMaxLevel = 5;

enum class Good : std::uint8_t { Food, Medicine, Materials, Arms, Comforts };
constexpr i32 kGoods = 5;
using Stock = std::array<i64, kGoods>;

/** Multipliers around 1, saved with the world. */
struct Rules
{
	double Aggression = 1;  // eagerness for war and raids
	double Trade = 1;       // how much moves between places
	double Calamities = 1;  // blight and plague
	double Resistance = 1;  // unrest, rebellion and fear of the strong: what stops one power taking all
	double RumourSpeed = 1;
	double RumourError = 1; // how fast stories go wrong
	i32 DaysPerYear = 60;
	i32 CouncilDays = 4;    // a faction decides this often
	i32 MaxFactions = 32;   // ever; later rebels revive a fallen name instead
	i32 MaxEvents = 1500;   // remembered by the chronicle
};

enum class ActorKind : std::uint8_t { Nobody, Faction, Person, Player };

struct Actor
{
	ActorKind Kind = ActorKind::Nobody;
	std::uint32_t Ref = 0; // index of a faction or player, or the Id of a person

	bool operator==(const Actor&) const = default;
	explicit operator bool() const { return Kind != ActorKind::Nobody; }
	static Actor OfFaction(i32 Index) { return Index < 0 ? Actor{} : Actor{ActorKind::Faction, std::uint32_t(Index)}; }
	static Actor OfPerson(Id Person) { return Person ? Actor{ActorKind::Person, Person} : Actor{}; }
	static Actor OfPlayer(i32 Index) { return Index < 0 ? Actor{} : Actor{ActorKind::Player, std::uint32_t(Index)}; }
};

enum class EventKind : std::uint8_t
{
	Founded, Restored, Destroyed, Splintered, Rebellion, RebellionCrushed,
	Settled, Exodus, Blight, Plague, Famine,
	TradePact, Alliance, PeaceMade, Aid, TributePaid, TributeRefused,
	TreatyBroken, AllyAbandoned, WarDeclared, Raid, RaidRepelled, CaravanLost, Conquest, AssaultRepelled,
	Succession, DiedOfAge, FellInBattle, Murdered, AttemptFailed, BountyPlaced,
	PlayerGave, PlayerStole, PlayerKilled, PlayerKilledNotable, PlayerSaved, PlayerSecured, PlayerRevealed,
	PlayerMediated, PlayerRoused, Outlawed, Honoured,
	Count
};

/** Something that happened, as it truly happened. */
struct Event
{
	Id Self = 0;
	i64 Hour = 0;
	EventKind Kind = EventKind::Founded;
	i32 Region = kNone;
	Actor By;
	Actor To;
	std::array<i32, 2> Sides{kNone, kNone}; // the factions of By and To on that day
	Actor Blamed;                  // who people on the spot say did it: By, unless it is secret
	Id Person = 0;                 // the notable most concerned, if any
	i64 Amount = 0;                // people, soldiers or goods, by kind
	std::array<Id, 2> Causes{};    // earlier events, most important first
	i32 Force = 1000;              // per mille of an ordinary event of its kind
	i32 Weight = 0;                // how much it matters to history
	u64 HeardBy = 0;               // one bit for each faction
	bool Secret = false;           // nobody saw who did it
	bool Mistaken = false;         // By acted because it blamed the wrong side for the cause
};

/** What people in one region say about an event. */
struct Rumour
{
	Id Event = 0;
	Actor Blamed;     // may be wrong
	i64 Amount = 0;   // usually exaggerated
	i32 Strength = 0; // per mille; forgotten at 0
	i32 Hops = 0;
	i64 HeardDay = 0;
};

/** What a visitor to a region would have reported on one day. */
struct Sighting
{
	i32 Owner = kNone;
	i64 Soldiers = 0;
	i64 People = 0;
	i64 Food = 0;
	i32 Walls = 0;
	i32 Hunger = 0;
};
constexpr i32 kSightings = 16;
constexpr i32 kSightingDays = 3;

struct Region
{
	std::string Name;
	i32 X = 0, Y = 0;                     // layout only
	i32 Owner = kNone;
	i32 Homeland = kNone;                 // the faction its people feel they belong to
	i64 People = 0;                       // civilians
	i64 Soldiers = 0;                     // the owner's
	Stock Goods{};
	std::array<i32, kGoods> Yield{};      // daily output of 1000 workers on empty land
	std::array<i32, kGoods> Labour{};     // per mille of the workers
	i32 Land = 1000;                      // the number of workers that halves their output
	i32 Walls = 0, Works = 0, Stores = 0; // built levels
	i32 Hunger = 0;                       // per mille of the need for food not met, smoothed
	i32 Want = 0;                         // the same for medicine and comforts
	i32 Unrest = 0, Danger = 0, Ruin = 0; // per mille
	i32 Wildness = 0;                     // where Danger settles without anyone's help
	i64 BlightUntil = 0;                  // day
	i64 FamineDay = -1000, RobbedDay = -1000; // when people last spoke of one
	i64 TakenDay = 0;
	i64 SteppedTo = 0;                    // hour
	Id Woe = 0;                           // the event that best explains why life here is bad
	bool Fine = false;                    // simulated by the hour because players are close
	std::vector<Rumour> Rumours;
	std::array<Sighting, kSightings> Seen{};
};

struct Road
{
	i32 A = 0, B = 0;
	i32 Hours = 0;
};

enum class PactKind : std::uint8_t { None, Truce, Trade, Alliance, War };

/** What holds between two factions. Stored once, with the lower index. */
struct Pact
{
	PactKind Kind = PactKind::None;
	i64 Since = 0;                // day it began; without a pact, the day tribute was last refused
	i64 Until = 0;                // day a truce ends
	Id Cause = 0;                 // the event that began it
	bool FirstStarted = false;    // in a war, whether the lower index attacked
	std::array<i32, 2> Weary{};   // per mille, of the lower and higher index
};

/** What one faction thinks of another, or of a player. */
struct View
{
	i64 Deeds = 0;                // thousandths of an opinion point; fades
	i64 GrievanceWeight = 0, FavourWeight = 0;
	Id Grievance = 0, Favour = 0; // the worst and best thing done, still felt
	i64 SeenSoldiers = 0;         // by the last council, from possibly old reports
	i32 SeenRegions = 0;
};

struct Faction
{
	std::string Name;
	bool Alive = false;
	i32 Capital = kNone;
	Id Leader = 0;
	i32 Parent = kNone;           // the faction it broke away from
	Id Origin = 0;                // the event that created it
	i64 FoundedDay = 0, EndedDay = -1;
	i32 Regions = 0;              // counted once a day
	i32 PeakRegions = 0;
	i64 PeakDay = 0;
	i32 Falls = 0;                // how often it has lost its last land
	i32 Restless = 0;             // per mille; grows in peace
	std::vector<View> Views;
	std::vector<Pact> Pacts;
};

enum class Role : std::uint8_t { Leader, Commander, Envoy, Steward };
enum class BondKind : std::uint8_t { Kin, Friend, Rival };

struct Bond
{
	Id Person = 0;
	BondKind Kind = BondKind::Kin;
};

/** What somebody who died was to the one who remembers it. */
enum class Tie : std::uint8_t { None, Kin, Friend };

struct Memory
{
	Actor About;
	i32 Feeling = 0; // -1000 to 1000; fades
	Id Event = 0;
	Tie Lost = Tie::None;
};

/** Each from -100 to 100. */
struct Traits
{
	i32 Aggression = 0, Greed = 0, Honour = 0, Caution = 0, Kindness = 0;
};

struct Person
{
	Id Self = 0;
	std::string Name;
	i32 Faction = kNone;  // kNone in exile
	i32 Past = kNone;     // the faction an exile lost
	i32 Region = 0;
	Role Job = Role::Steward;
	i64 BornDay = 0;
	i64 DiedDay = -1;
	bool Dead = false;
	Id Death = 0;         // the event
	Traits Nature;
	std::vector<Bond> Bonds;
	std::vector<Memory> Memories;
};

enum class PartyKind : std::uint8_t { Caravan, Convoy, Army, Raiders, Migrants, Settlers, Troops };

/** People on the road. Far from players one party can stand for several caravans. */
struct Party
{
	Id Self = 0;
	PartyKind Kind = PartyKind::Caravan;
	i32 Owner = kNone;
	i32 Home = 0;
	i32 From = 0, To = 0;  // the road it is on
	i32 Goal = 0;
	i64 DepartHour = 0, ArriveHour = 0;
	i64 CheckedTo = 0;     // the road was safe up to this hour
	i64 People = 0, Soldiers = 0;
	Stock Cargo{};
	i32 Count = 1;         // caravans in it; 0 once it is gone
	bool Returning = false;
	Id Commander = 0;
	Id Cause = 0;
};

struct Battle
{
	Id Self = 0;
	i32 Region = 0;
	i32 Attacker = kNone;
	i32 Home = 0;          // where the attackers retreat to
	i64 Soldiers = 0;      // attackers still fighting
	i64 Brought = 0;       // attackers who came
	i64 Defended = 0;      // defenders at the start
	i64 Militia = 0;       // townspeople still fighting beside the garrison; they stay counted as people
	i64 FoughtTo = 0;      // hour
	i64 StartHour = 0;
	Id Commander = 0;
	Id Cause = 0;
	bool Uprising = false;
	bool Over = false;
};

/** News on its way to a faction that is directly concerned. */
struct Courier
{
	Id Event = 0;
	i32 Faction = 0;
	i64 ArriveHour = 0;
};

/** A faction blames the wrong one. */
struct Misbelief
{
	i32 Faction = 0;
	Id Event = 0;
	Actor Blamed;
	i64 Effect = 0; // what it did to the opinion of the blamed, to be undone
	i64 Day = 0;
};

struct Player
{
	std::string Key;         // never shown to anyone
	std::string Name;        // what people call them
	std::vector<View> Views; // what each faction thinks
	std::vector<std::int8_t> Standing; // what each faction has declared: -1 outlaw, 1 honoured
	i64 LastSeenDay = 0;
};

/** Every way goods and people enter or leave the world. */
struct Ledger
{
	Stock StartGoods{}, Made{}, Used{}, Lost{}, FromPlayers{}, ToPlayers{};
	i64 StartPeople = 0, Born = 0, Died = 0;
};

struct State
{
	Rules Tuning;
	u64 Random = 0;
	i64 Now = 0;   // hour
	i64 Until = 0; // the hour to simulate up to
	i32 Phase = 0, Index = 0; // where the current hour's work was interrupted
	Id NextId = 1;
	std::vector<Region> Regions;
	std::vector<Road> Roads;
	std::vector<Faction> Factions;
	std::vector<Person> People;
	std::vector<Party> Parties;
	std::vector<Battle> Battles;
	std::vector<Event> Events; // the chronicle, oldest first
	std::vector<Courier> Couriers;
	std::vector<Misbelief> Misbeliefs;
	std::vector<Player> Players;
	Ledger Book;

	i64 Day() const { return Now / kHoursPerDay; }
};

// ------------------------------------------------------------------ setup

struct RegionSetup
{
	std::string Name{};
	i32 X = 0, Y = 0;
	i64 People = 0;                      // 0: chosen by the generator
	std::array<i32, kGoods> Yield{};     // all 0: chosen by the generator
	i32 Owner = kNone;                   // index into Setup::Factions
};

struct FactionSetup
{
	std::string Name{};
	std::string LeaderName{};
	i32 Capital = kNone;                 // index into Setup::Regions
	Traits Nature{};
	bool RandomNature = true;
};

/** Anything left empty is generated from the seed. */
struct Setup
{
	Rules Tuning{};
	u64 Seed = 1;
	i32 RegionCount = 24;  // used when Regions is empty
	i32 MoreRegions = 0;   // generated around the given Regions
	i32 FactionCount = 6;
	i32 PeoplePerRegion = 800;
	i32 HistoryDays = 240; // simulated before the game starts, so that the world has a past
	std::vector<RegionSetup> Regions{};
	std::vector<Road> Roads{};
	std::vector<FactionSetup> Factions{};
};

// ------------------------------------------------------------------ stories

enum class ArcKind : std::uint8_t { Feud, Revenge, RiseAndFall, Betrayal };

struct Arc
{
	ArcKind Kind = ArcKind::Feud;
	Actor Hero, Rival;
	std::vector<Id> Events; // oldest first
	bool Ongoing = false;
	i32 Score = 0;
	std::string Title;
};

enum class QuestKind : std::uint8_t
{
	FeedTheHungry, TurnTheArmy, GuardCaravan, Avenge, MakePeace, RestoreExile, RevealTruth, ClearRoad
};

struct QuestSeed
{
	u64 Key = 0;          // the same quest keeps the same key
	QuestKind Kind = QuestKind::FeedTheHungry;
	Id Giver = 0;         // a living person
	i32 Faction = kNone;  // on whose behalf
	i32 Region = kNone;
	Actor Against{};
	Id Target = 0;        // who must die, or who leads the army
	Id Party = 0;
	Id Motive = 0;        // the event behind it
	i64 Amount = 0;
	i64 DeadlineHour = 0; // 0: none
	i32 Stakes = 0;       // per mille
	std::string Title{}, Motivation{}, Consequence{};
};

// ------------------------------------------------------------------ players

enum class DeedKind : std::uint8_t
{
	GiveGoods,    // Region, What, Amount
	TakeGoods,    // Region, What, Amount
	KillSoldiers, // Region, Amount; Faction for those who attack the region
	KillPerson,   // Person
	SavePerson,   // Person
	SecureRegion, // Region, Amount: per mille of danger removed
	DestroyParty, // Party; its cargo goes to the players
	RevealTruth,  // Event, Faction: tell that faction who really did it
	MakePeace,    // Faction, OtherFaction
	RaiseRebellion // Region: call its people to arms against their rulers
};

struct Deed
{
	DeedKind Kind = DeedKind::GiveGoods;
	i32 Player = kNone;
	i32 Region = kNone;
	i32 Faction = kNone, OtherFaction = kNone;
	Id Person = 0, Party = 0, Event = 0;
	Good What = Good::Food;
	i64 Amount = 0;
	bool Witnessed = true; // false: others will guess who did it
};

enum class DeedResult : std::uint8_t { Done, NoSuchPlayer, NoSuchTarget, BadAmount, Refused };

struct DeedOutcome
{
	DeedResult Result = DeedResult::Refused;
	Id Event = 0;
	i64 Amount = 0; // what really changed hands or died
};
}
