#pragma once

#include "Core/BlackBoxJson.h"
#include "Core/BlackBoxParse.h"
#include "Core/BlackBoxRecording.h"

#include <functional>

/** Runs the parts of a question against a recording: which events, and the values they give. */
namespace reuse::blackbox
{
struct Row
{
	const EventRead* Event = nullptr;
	const DecodedChunk* Chunk = nullptr;

	const Value& Field(std::size_t I) const { return Chunk->Values[Event->FirstValue + I]; }
	const OptionRead& Choice(std::size_t I) const { return Chunk->Options[Event->FirstOption + I]; }
};

/** An event found by its id. Keeps the chunk it is in alive. */
struct FoundEvent
{
	std::shared_ptr<const DecodedChunk> Chunk;
	std::size_t Number = 0;

	explicit operator bool() const { return Chunk != nullptr; }
	Row Get() const { return {&Chunk->Events[Number], Chunk.get()}; }
};

/** Kinds of values that can be compared with each other. */
enum : std::uint32_t { ClassNumber = 1, ClassText = 2, ClassBool = 4, ClassEntity = 8, ClassEvent = 16, ClassPosition = 32 };

using Intervals = std::vector<std::pair<TimeUs, TimeUs>>; // sorted, not touching, ends included

/** A selection that has met a recording. */
struct Plan
{
	std::vector<char> Selected; // for each type of the recording
	TimeUs From = 0;
	TimeUs To = 0;
	std::optional<std::vector<EntityId>> Who; // sorted
	bool bNear = false;
	bool bNearSameEntity = false;
	std::map<EntityId, Intervals> Near; // by entity, or everything under 0
	std::optional<Expression> Where;

	/** The latest value of a field of another event type, kept up to date while events go by. */
	struct Context
	{
		std::vector<int> Slots;
		std::string PartName;
		bool bOwn = false;
		Value Latest;
		std::unordered_map<EntityId, Value> ByEntity;
	};
	std::vector<Context> Contexts;
};

class Scanner
{
public:
	explicit Scanner(Recording& InFrom);

	Recording& From;
	Problem Error;
	std::uint64_t ChunksRead = 0;

	/** Types that the recording lacks are skipped instead of reported when bLenient. */
	bool Resolve(const Selection& Wanted, Plan& Into, bool bLenient = false);
	bool Resolve(Operand& Of, Plan& Into);
	bool ResolveEntities(const EntityQuestion& Wanted, std::vector<EntityId>& Into);
	/** Finds the one event meant. */
	FoundEvent ResolveOne(const Reference& Wanted);

	/** Calls Use for every selected event in order of time, until it returns false. */
	void Visit(Plan& Of, const std::function<bool(const Row&)>& Use);
	Value Evaluate(const Operand& Of, const Row& At, const Plan& With) const;
	FoundEvent Find(EventId Id);

	/** As in answers and questions: 41, or 2/41 for number 41 of the second recording. */
	static std::string IdText(std::uint64_t Id);
	void WriteId(Json& Out, std::uint64_t Id) const;
	void WriteEntity(Json& Out, EntityId Id, bool bCopies = false) const;
	void WriteValue(Json& Out, const Value& V) const;
	/** The fields of an event as a JSON object, up to but without its closing bracket. */
	void WriteEvent(Json& Out, const Row& At) const;
	std::string SourceOf(std::uint64_t Id) const { return Sources[std::size_t(Id >> PartShift)]; }

	void Fail(std::string Message, int At, std::string Hint = "");

private:
	bool ResolveTypes(const Selection& Wanted, Plan& Into, bool bLenient);
	bool ResolveNear(const Within& Wanted, Plan& Into);
	bool Resolve(Expression& Of, Plan& Into);
	bool ResolveField(Operand& Of, const std::vector<char>& Among);
	bool Test(const Expression& Of, const Row& At, const Plan& With) const;
	Value Slot(int Where, const Row& At, const std::string& PartName) const;
	bool Compare(Comparison How, const Value& A, const Value& B) const;
	bool Passes(const Row& At, const Plan& With) const;

	std::vector<std::string> Sources; // a name for each recorded process
	std::vector<std::pair<std::size_t, std::shared_ptr<const DecodedChunk>>> Recent;
};

/** Best of the options that were not chosen, or null. */
const OptionRead* RunnerUp(const Row& At);
bool IsNumber(const Value& V);
double AsNumber(const Value& V); // of a number or a bool
/** An order of all values, with equal numbers equal whether whole or not. */
int Order(const Value& A, const Value& B);
bool TakesPart(const Row& At, const std::vector<EntityId>& SortedEntities);
}
