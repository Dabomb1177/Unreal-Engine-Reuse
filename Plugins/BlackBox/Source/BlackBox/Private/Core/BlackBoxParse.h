#pragma once

#include "Core/BlackBoxTypes.h"

#include <optional>

/** The query language as text. README.md describes it; Tools/blackbox.py parses the same way. */
namespace reuse::blackbox
{
/** Why a question cannot be answered. At is the position of the character, from 1; 0 when there is none. */
struct Problem
{
	std::string Message;
	int At = 0;
	std::string Hint;

	explicit operator bool() const { return !Message.empty(); }
};

/** Something with a value for each event. */
struct Operand
{
	enum class What : std::uint8_t { Constant, Field, Last, Own, Bucket };

	What Is = What::Constant;
	Value Constant; // its text is in Text
	std::string Text;
	std::string TypeName; // of Last and Own
	std::string FieldName;
	std::string PartName; // x, y, z, kind, name
	double Width = 0; // of Bucket, in seconds
	int At = 0;
	std::string Label;

	// Filled in when the question meets a recording.
	std::vector<int> Slots; // for each type, where the value is
	std::uint32_t Classes = 0;
	std::size_t Context = 0;
};

enum class Comparison : std::uint8_t { Equal, NotEqual, Less, LessEqual, Greater, GreaterEqual, Contains };

struct Expression
{
	enum class What : std::uint8_t { And, Or, Not, Compare, In, Has, Test };

	What Is = What::Test;
	Comparison How = Comparison::Equal;
	std::vector<Expression> Parts;
	std::vector<Operand> Operands;
	int At = 0;
};

struct NamedAt
{
	std::string Text;
	int At = 0;
};

/** An entity, or all entities of a kind: 41, zombie, zombie 41, "BP_Zombie_C_41", #2/41. */
struct EntityQuestion
{
	std::string Name;
	std::optional<std::uint64_t> Id; // global
	int At = 0;
};

struct Selection;

/** Points at events: #123, first damage, (last downed where ...), (downed). */
struct Reference
{
	enum class What : std::uint8_t { Id, First, Last, All };

	What Is = What::All;
	EventId Id = 0;
	std::vector<Selection> Events; // one, unless Is is Id
	int At = 0;
};

struct Within
{
	enum class What : std::uint8_t { Before, After, Around };

	What Is = What::Before;
	double Seconds = 0;
	Reference Of;
	bool bSameEntity = false;
};

/** Which events, and how the answer is arranged. */
struct Selection
{
	bool bAll = false;
	std::vector<NamedAt> Types;
	std::vector<NamedAt> Except;
	std::optional<EntityQuestion> For;
	std::optional<double> From, To, Last;
	int TimeAt = 0;
	std::optional<Within> Near;
	std::optional<Expression> Where;
	std::vector<Operand> By;
	std::string OrderBy; // the label of a column
	std::optional<Operand> OrderField; // empty when the column is a function
	int OrderAt = 0;
	bool bDescending = false;
	std::optional<std::size_t> Limit;
};

struct Aggregate
{
	enum class What : std::uint8_t { Count, Sum, Average, Least, Most, Percentile, Distinct };

	What Is = What::Count;
	int Percent = 0;
	Operand Of;
	std::string Label;
};

struct Query
{
	enum class What : std::uint8_t { Info, Types, Entities, Events, Stats, Why, Explain, Trace, Outliers, Changes, Compare };

	What Is = What::Info;
	Selection Events;
	std::vector<Aggregate> Aggregates;
	Reference Of; // Explain, Trace
	std::optional<EntityQuestion> Who;
	std::optional<double> When;
};

Problem Parse(std::string_view Text, Query& Into);

/** Seconds as microseconds, rounded; out of range becomes the nearest possible time. */
TimeUs ToTime(double Seconds);
}
