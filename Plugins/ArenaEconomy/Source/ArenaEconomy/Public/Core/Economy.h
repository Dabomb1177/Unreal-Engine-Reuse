#pragma once

#include "Core/Random.h"
#include "Core/Rules.h"
#include "Core/SavedMatch.h"
#include "Core/Targets.h"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

/**
 * The running economy of one match, on the server. Everything a client can ask for goes through
 * Purchase, Withdraw and PickUp with a request number. A request that arrives twice, late or out of
 * order is answered again and never carried out again.
 *
 * Time is in seconds and passed in. It never runs backwards here, whatever the caller says.
 */
namespace reuse::arenaeconomy
{
/** What one player would pay for an offer now, and whether it would be sold. */
struct Quote
{
	Refusal Why = Refusal::None;
	Points Price = 0;
	Points Remaining = 0; // less than Price when others have paid a part
	double ReadyAt = 0;   // when a cooldown ends, or 0
};

struct Outcome
{
	Refusal Why = Refusal::None;
	Points Price = 0;
	Points Paid = 0;             // by this request, or returned by Withdraw
	std::uint64_t Purchase = 0;  // for Economy::Refund. 0 while a shared purchase is incomplete
	std::int32_t BoxItem = -1;   // what the box rolled or handed over
	bool bBoxLeft = false;       // the box moved away and the price was returned
	bool bRepeated = false;      // this is the earlier answer to the same request
};

enum class BoxPhase : std::uint8_t { Ready, Rolled, Moving };

struct BoxState
{
	BoxPhase Phase = BoxPhase::Ready;
	std::int32_t Place = 0;
	std::int32_t NextPlace = 0;
	std::int32_t Item = -1;
	std::int32_t Owner = -1;
	std::int32_t RollsHere = 0;
	double TakeFrom = 0; // the buyer can take the item
	double TeamFrom = 0; // everyone can
	double EndsAt = 0;   // of the current phase
};

/** What was set aside for a shared offer. Its price keeps following its formula until it is complete. */
struct SharedPayment
{
	struct Part { std::int32_t Player; Points Paid; };
	std::vector<Part> Parts;
	Points Paid() const;
};

struct BoxOdds
{
	struct Entry { std::int32_t Item; std::uint64_t Weight; double Chance; };
	std::vector<Entry> Entries;   // a chance is Weight / Total, times one minus MoveChance
	std::uint64_t Total = 0;
	double MoveChance = 0;
};

class Economy
{
public:
	/** Requests remembered for each player. One that is older than this is refused, never repeated. */
	static constexpr std::uint32_t RememberedRequests = 64;
	/** A request number may be at most this far ahead of the last one. */
	static constexpr std::uint32_t MostAhead = 4096;

	explicit Economy(std::uint64_t Seed = 1) { Dice.State = Seed; }

	/**
	 * Loads a definition. When it is called again, everything that still has the same name keeps its
	 * state, and players keep their numbers. On failure nothing changes.
	 */
	bool Configure(const Definition& New, std::vector<std::string>& Problems);
	/** Adds definitions to the current one, for example when another part of the map was loaded. */
	bool Extend(const Definition& More, std::vector<std::string>& Problems);

	/** Returns the player's number, or -1 when there is no room. The same key gets the same number and state back. */
	std::int32_t AddPlayer(std::string_view Key, double Now);
	/**
	 * Returns what the player paid towards shared purchases. The rest waits for the same key, unless
	 * bForGood: then the key is worth nothing any more, and nobody can ever get what this player had.
	 */
	void RemovePlayer(std::int32_t Who, double Now, bool bForGood = false);
	bool IsActive(std::int32_t Who) const { return Who >= 0 && std::size_t(Who) < Players.size() && Live.Buyers[std::size_t(Who)].bActive; }

	/** Ends what is due. Every other call that takes the time does this too. */
	void Advance(double Now);
	void StartRound(std::int32_t Round, double Now);

	// What a client may ask for. Request 0 is for trusted callers and is never treated as a repeat.
	/** False when the player asks too often. Call it once for every request from the network. */
	bool AllowRequest(std::int32_t Who, double Now);
	/** Whether this request was already answered, so it cannot change anything. */
	bool IsRepeat(std::int32_t Who, std::uint32_t Request) const;
	/** Answers and remembers a request that is refused for a reason only the caller knows, such as TooFar. */
	Outcome Refuse(std::int32_t Who, std::uint32_t Request, Refusal Why);
	/**
	 * Offered is 0 to pay whatever it costs. Otherwise it is the most the player agreed to pay, or the
	 * part to pay when the offer is shared.
	 */
	Outcome Purchase(std::int32_t Who, std::int32_t OfferIndex, Points Offered, std::uint32_t Request, double Now);
	/** Takes back everything this player paid towards a shared offer that is not complete. */
	Outcome Withdraw(std::int32_t Who, std::int32_t OfferIndex, std::uint32_t Request, double Now);
	Outcome PickUp(std::int32_t Who, std::int32_t BoxIndex, std::uint32_t Request, double Now);

	Quote GetQuote(std::int32_t Who, std::int32_t OfferIndex, double Now);
	BoxOdds GetOdds(std::int32_t Who, std::int32_t BoxIndex) const;
	/** The long run share of rolls that give a rare item, for a player who keeps nothing from the box. */
	double RareShare(std::int32_t Who, std::int32_t BoxIndex) const;

	// What the game itself decides.
	Points GivePoints(std::int32_t Who, Points Amount, std::string_view Source, double Now);
	/** Takes up to Amount and returns what was taken. */
	Points TakePoints(std::int32_t Who, Points Amount, std::string_view Source, double Now);
	/** Gives back the price of a purchase, once, to everyone who paid. The effects stay. */
	Points Refund(std::uint64_t Purchase, double Now);
	/** Gives back what was paid towards a shared offer so far, such as when nothing sells it any more. */
	void ReturnShared(std::int32_t OfferIndex, double Now);
	Refusal GiveItem(std::int32_t Who, std::int32_t ItemIndex, std::int32_t Count, double Now);
	Refusal TakeItem(std::int32_t Who, std::int32_t ItemIndex, std::int32_t Count, double Now);
	bool SetHeld(std::int32_t Who, std::int32_t ItemIndex);
	bool OpenDoor(std::int32_t DoorIndex, double Now);
	bool SetVariable(std::int32_t VariableIndex, double Value, double Now);

	// Earning. All return the points paid to Who.
	Points ReportHit(std::int32_t Who, std::uint64_t Target, double Damage, std::string_view Tag, double Now);
	/** Pays the killer and everyone who helped enough. Who can be -1 when nobody is credited. */
	Points ReportKill(std::int32_t Who, std::uint64_t Target, std::string_view Tag, double Now);
	/** Pays a Manual rule, such as a repair. Target 0 is none. */
	Points Earn(std::int32_t Who, std::int32_t Rule, std::uint64_t Target, double Now);
	/** Call it when an enemy with this number is used again for a new one. */
	void ForgetTarget(std::uint64_t Target) { Targets.Forget(Target); }

	std::vector<std::uint8_t> Save() const;
	/**
	 * On failure nothing changes. Players who are connected keep their numbers. What belongs to a name
	 * that is not defined is kept, saved again and applied when Extend or Configure defines it. Notes
	 * list those names.
	 */
	bool Restore(const std::vector<std::uint8_t>& Bytes, double Now, std::vector<std::string>& Notes);

	const Rules& GetRules() const { return R; }
	const World& GetState() const { return Live; }
	const Ledger& GetLedger() const { return Money; }
	const BoxState& GetBox(std::int32_t BoxIndex) const { return Boxes[std::size_t(BoxIndex)]; }
	const SharedPayment& GetShared(std::int32_t OfferIndex) const { return Shared[std::size_t(OfferIndex)]; }
	const Buyer& GetBuyer(std::int32_t Who) const { return Live.Buyers[std::size_t(Who)]; }
	std::string_view GetKey(std::int32_t Who) const { return Players[std::size_t(Who)].Key; }
	std::uint32_t LastRequest(std::int32_t Who) const { return Players[std::size_t(Who)].LastRequest; }
	std::size_t NumPlayers() const { return Players.size(); }
	double Time() const { return Clock; }

	/** Everything that happened since the last call, in order. */
	void TakeEvents(Events& Result);
	/** Changes whenever a quote could have changed, except by time alone. */
	std::uint64_t Revision() const { return Changes; }

private:
	struct Answered { std::uint32_t Request = 0; std::uint64_t Content = 0; Outcome Result; };

	struct Player
	{
		std::string Key; // empty when this player was forgotten
		double LeftAt = 0;
		std::uint32_t LastRequest = 0;
		double Tokens = 0;
		double TokensAt = 0;
		std::vector<double> OfferReadyAt;
		std::vector<Points> EarnedThisRound;
		std::vector<double> EarnReadyAt;
		std::vector<std::int32_t> Dry; // rolls since a rare item, for each box
		std::array<Answered, RememberedRequests> Answers;
		SavedMatch::Player Waiting; // see Economy::Waiting
	};

	template <class TAction> Outcome Once(std::int32_t Who, std::uint32_t Request, std::uint64_t Content, TAction&& Action);
	template <class TChange> Refusal Change(TChange&& Body);
	Quote Evaluate(std::int32_t Who, std::int32_t OfferIndex, bool bToBuy);
	Outcome Buy(std::int32_t Who, std::int32_t OfferIndex, Points Offered, std::uint32_t Request);
	bool MoveBox(std::int32_t BoxIndex);
	std::int32_t Roll(std::int32_t Who, std::int32_t BoxIndex);
	double MoveChance(std::int32_t BoxIndex) const;
	void ReturnPart(std::int32_t OfferIndex, std::int32_t Who);
	void ReturnParts(std::int32_t OfferIndex);
	void ReturnUnsellable();
	void Commit();
	void Tell(const Event& What);
	std::int32_t FindRule(Trigger When, std::string_view Tag) const;
	Points Pay(std::int32_t Who, std::int32_t Rule, TargetBook::Target* Target);
	void Reset(std::int32_t Who);
	std::int32_t NewSlot();
	SavedMatch Collect() const;
	void Install(const SavedMatch& From, bool bSameMatch, std::vector<std::string>& Notes);
	void PrepareTables();

	Definition Original; // as it was passed in, without what effects declared
	Rules R;
	World Live;
	World Scratch; // the world as it would be after a purchase, kept to reuse its memory
	Events ScratchEvents;
	std::vector<std::int32_t> Payers;
	mutable std::vector<std::uint64_t> Weights;
	Ledger Money;
	Random Dice;
	TargetBook Targets;
	std::vector<Player> Players; // the same numbers as Live.Buyers and the accounts of Money
	std::vector<BoxState> Boxes;
	std::vector<SharedPayment> Shared; // for each offer
	std::vector<double> TeamReadyAt;
	std::vector<std::int32_t> OfferSource;
	std::vector<std::int32_t> EarnSource;
	SavedMatch Waiting; // what was saved about names that nothing defines yet, with the times at which something ends
	Events Pending;
	double Clock = 0;
	std::uint64_t Changes = 0;
};
}
