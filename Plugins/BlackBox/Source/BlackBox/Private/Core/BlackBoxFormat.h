#pragma once

#include "Core/BlackBoxBytes.h"

#include <deque>
#include <unordered_map>
#include <unordered_set>
#include <utility>

/**
 * The file format, version 1. A file is the magic followed by chunks:
 *
 *   header   marker u32, kind u8, version u8, 0 u16, payload bytes u32, events u32, first time i64,
 *            last time i64, directory bytes u32, CRC-32 of the payload u32, CRC-32 of these 40 bytes u32
 *   payload
 *
 * All fixed numbers are little-endian; everything else is LEB128 varints, zigzag when signed.
 * Payloads by chunk kind:
 *
 *   Info         count, {key text, value text}: what this file is. First in every file.
 *   Definitions  first string number, count, {text}; count, {type, name, flags, fields, {name, kind}};
 *                count, {entity, kind textref, name textref}. Repeated now and then, so that one damaged
 *                chunk does not take the meaning of the others with it.
 *   Events       directory: count, {type, events, weighted events, flags, fields, kinds}; first id,
 *                last id - first id; count, {entity id delta}. Then the events in time order.
 *   Index        for each earlier chunk: offset delta, the header, its directory. Only in a file that
 *                was closed properly, followed by a trailer: index offset u64, CRC-32 of it u32, marker u32.
 *
 * An event:
 *   head u8: 1 has a cause, 2 has a weight, 4 has empty fields, 8 same entity as the event before;
 *   the high four bits are the position of its type in the directory, 15 meaning "a varint follows".
 *   time delta, signed id delta, [signed entity delta to the previous event of the type], [log2 of the
 *   weight u8], [id - cause, signed], [bit mask of empty fields], the fields, and for a decision:
 *   choice + 1, count, {name textref, score float, count, {weight float}}.
 * Int, Entity, and Position fields are deltas to the previous event of the same type and entity in the
 * chunk. A textref is 0 and the text, or a string number + 1.
 */
namespace reuse::blackbox
{
inline constexpr std::array<std::uint8_t, 8> FileMagic = {'B', 'B', 'O', 'X', 1, '\r', '\n', 0x1A};
inline constexpr std::uint32_t ChunkMarker = 0x4B434242;   // "BBCK"
inline constexpr std::uint32_t TrailerMarker = 0x444E4242; // "BBND"
inline constexpr std::size_t HeaderBytes = 44;
inline constexpr std::size_t TrailerBytes = 16;
inline constexpr std::uint8_t MaxWeightShift = 40;
inline constexpr TimeUs MaxTime = std::int64_t(1) << 52; // 142 years; safe to add and to convert to seconds

enum class ChunkKind : std::uint8_t { Info = 1, Definitions, Events, Index };
enum : std::uint8_t { HasCause = 1, HasWeight = 2, HasEmpty = 4, SameEntity = 8 };
enum : std::uint8_t { TypeIsDecision = 1, TypeIsMain = 2 };

struct ChunkHeader
{
	ChunkKind Type = ChunkKind::Info;
	std::uint32_t PayloadBytes = 0;
	std::uint32_t Events = 0;
	TimeUs First = 0;
	TimeUs Last = 0;
	std::uint32_t DirectoryBytes = 0;
	std::uint32_t PayloadCrc = 0;
};

void WriteHeader(Bytes& Target, const ChunkHeader& Header);
/** False when these bytes are not an intact header. */
bool ReadHeader(std::span<const std::uint8_t> Data, ChunkHeader& Header);
/** Adds a whole chunk. The header's sizes and checksum are filled in. */
void WriteChunk(Bytes& Target, ChunkHeader Header, std::span<const std::uint8_t> Payload);

/** What the chunks of one file refer to by number. Bounded: old entities fall out, extra strings are written in place. */
class Definitions
{
public:
	Definitions(std::size_t InMaxStringBytes, std::size_t InMaxEntities)
		: MaxStringBytes(InMaxStringBytes), MaxEntities(InMaxEntities) {}

	/**
	 * The number of this text after scrubbing, or -1 when the table is full. Names from code, such as those of
	 * classes, are kept even if a player is called the same.
	 */
	std::int64_t Intern(std::string_view Raw, bool bFromCode = false);
	std::string Clean(std::string_view Raw) const;
	const std::string& String(std::size_t Number) const { return Strings[Number].Text; }
	/** Also cleans what is already here, for the files that are still to come. */
	void HidePlayers(std::span<const std::string> Names);
	void AddType(TypeId Id, Schema Type) { Types.emplace_back(Id, std::move(Type)); }
	void AddEntity(EntityId Id, std::string_view TypeName, std::string_view Name);
	void EndEntity(EntityId Id) { Living.erase(Id); }

	/** How much of the definitions a file already holds. */
	struct Mark
	{
		std::size_t Strings = 0;
		std::size_t Types = 0;
		std::size_t Entities = 0;
	};
	/** Adds a chunk with everything defined since the mark, if there is anything, and moves the mark. */
	void WriteSince(Mark& Since, Bytes& Target) const;

private:
	struct Interned
	{
		std::string Text;
		bool bFromCode;
	};
	struct EntityName
	{
		EntityId Id;
		std::int64_t TypeName;
		std::string Name;
	};

	std::size_t MaxStringBytes, MaxEntities;
	std::size_t StringBytes = 0;
	std::deque<Interned> Strings;
	std::deque<std::string> RawKeys; // originals of the strings that scrubbing changed
	std::unordered_map<std::string_view, std::int64_t> Numbers[2]; // [1] for names from code
	std::vector<std::string> Players;
	std::vector<std::pair<TypeId, Schema>> Types;
	std::deque<EntityName> Entities;
	std::size_t FirstEntity = 0; // position of Entities.front() among all entities ever defined
	std::unordered_set<EntityId> Living;
};

/** One entry of an event chunk's directory. */
struct TypeEntry
{
	TypeId Id = 0;
	std::uint64_t Events = 0;
	std::uint64_t Weighted = 0;
	std::uint8_t Flags = 0;
	std::vector<Kind> Fields;
};

struct Directory
{
	std::vector<TypeEntry> Types;
	EventId FirstId = 0;
	EventId LastId = 0;
	std::vector<EntityId> Entities; // everyone the events mention, sorted
};

void WriteDirectory(Bytes& Target, const Directory& Contents);
bool ReadDirectory(std::span<const std::uint8_t> Data, Directory& Contents);

using Notes = std::vector<std::pair<std::string, std::string>>;
void WriteInfo(Bytes& Target, const Notes& Info);

struct IndexEntry
{
	std::uint64_t Offset = 0;
	ChunkHeader Header;
	Bytes DirectoryData;
};
/** The index chunk and the trailer that ends a file. IndexOffset is where they will be written. */
void WriteIndex(Bytes& Target, std::span<const IndexEntry> Chunks, std::uint64_t IndexOffset);
}
