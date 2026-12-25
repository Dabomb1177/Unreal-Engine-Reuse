#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

/** Shared vocabulary of the recorder, the files and the queries. */
namespace reuse::blackbox
{
using TimeUs = std::int64_t;   // microseconds since the recording started
using EventId = std::uint64_t; // unique in one recording; 0 is "none"
using EntityId = std::uint64_t; // chosen by the caller, 1 to MaxEntityId; 0 is "none"
using TypeId = std::uint16_t;  // 0 is "none"
using Bytes = std::vector<std::uint8_t>;

inline constexpr EntityId MaxEntityId = (std::uint64_t(1) << 48) - 1;
inline constexpr std::size_t MaxTypes = 512; // in one recording
inline constexpr std::size_t MaxFields = 32;
inline constexpr std::size_t MaxOptions = 32;
inline constexpr std::size_t MaxText = 1024;

enum class Kind : std::uint8_t { None, Int, Float, Bool, Text, Entity, Event, Position };

/** One typed value. Text is borrowed: it must live as long as the value is used. */
struct Value
{
	Kind Type = Kind::None;
	union
	{
		std::int64_t Int; // Int, Bool, Entity and Event
		double Float;
		std::array<std::int32_t, 3> Tenths; // Position, in tenths of a centimetre
		std::string_view Text;
	};

	Value() : Int(0) {}
	static Value OfInt(std::int64_t V) { return Whole(Kind::Int, V); }
	static Value OfBool(bool V) { return Whole(Kind::Bool, V); }
	static Value OfEntity(EntityId V) { return Whole(Kind::Entity, std::int64_t(V)); }
	static Value OfEvent(EventId V) { return Whole(Kind::Event, std::int64_t(V)); }
	static Value OfFloat(double V) { Value R; R.Type = Kind::Float; R.Float = V; return R; }
	static Value OfText(std::string_view V) { Value R; R.Type = Kind::Text; R.Text = V; return R; }
	/** Centimetres. Anything that is not a number makes the whole position empty. */
	static Value OfPosition(double X, double Y, double Z);

private:
	static Value Whole(Kind Type, std::int64_t V) { Value R; R.Type = Type; R.Int = V; return R; }
};

struct Field
{
	std::string Name;
	Kind Type = Kind::Float;
	bool operator==(const Field&) const = default;
};

/** Important events are never sampled, survive full buffers, and are kept longest. */
enum class Lane : std::uint8_t { Detail, Main };

struct Schema
{
	std::string Name;
	std::vector<Field> Fields;
	Lane Keep = Lane::Detail;
	/** The fields are the inputs of a decision, and each event carries the options considered. */
	bool bDecision = false;
	/** Detail events above this rate are sampled and weighted. 0 never samples. Counted for each thread. */
	std::uint32_t MaxPerSecond = 0;
};

/** One thing a decision could have chosen. */
struct Option
{
	std::string_view Name;
	double Score = 0; // not a number: it was not available
	/** How much the score changes for one unit of each input, in input order. Empty when unknown. */
	std::span<const double> Weights;
};

/** Names in queries hold letters, digits and underscores. Everything else becomes an underscore. */
std::string CleanName(std::string_view Name);

/**
 * Removes what could identify a person: network addresses, e-mail addresses, home folders, platform
 * account numbers and, when given, player names.
 */
std::string Scrub(std::string_view Text, std::span<const std::string> PlayerNames = {});
}
