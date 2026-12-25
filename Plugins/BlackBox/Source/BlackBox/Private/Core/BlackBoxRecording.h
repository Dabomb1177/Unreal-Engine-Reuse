#pragma once

#include "Core/BlackBoxFormat.h"
#include "Core/BlackBoxQuery.h"

#include <map>

/** Reads recordings. Tools/blackbox.py does the same in the same order; change both together. */
namespace reuse::blackbox
{
/** Ids of different recordings are kept apart by the number of the recording in the high bits. */
inline constexpr int PartShift = 48;
inline constexpr std::size_t MaxParts = 1024;
inline std::uint64_t GlobalId(std::size_t Part, std::uint64_t Id) { return Id ? std::uint64_t(Part) << PartShift | Id : 0; }

struct OptionRead
{
	std::string_view Name;
	Value Score; // empty when the option was not available
	std::uint32_t FirstWeight = 0;
	std::uint32_t Weights = 0;
};

struct EventRead
{
	TimeUs Time = 0;
	EventId Id = 0;
	EventId Cause = 0;
	EntityId Entity = 0;
	std::uint32_t Type = 0; // position in Recording::Types
	std::uint8_t Shift = 0;
	std::int32_t Chosen = -1;
	std::uint32_t FirstValue = 0;
	std::uint32_t FirstOption = 0;
	std::uint32_t Options = 0;

	double Weight() const { return double(std::uint64_t(1) << Shift); }
};

/** The events of one chunk. */
struct DecodedChunk
{
	std::vector<EventRead> Events;
	std::vector<Value> Values;
	std::vector<OptionRead> Options;
	std::vector<Value> Weights;
};

/** One recorded process. */
struct Part
{
	std::string Recording;
	std::string Role;
	std::string App;
	std::int64_t StartedUtcMs = 0;
	bool bEndedCleanly = true;
	std::uint32_t Files = 0;
	std::unordered_map<std::uint64_t, std::string_view> Strings;
	std::unordered_map<TypeId, std::uint32_t> Types;
	/** Server time = time - (Offset + Drift * time). */
	double Offset = 0;
	double Drift = 0;
	std::string AlignedBy;

	TimeUs Align(TimeUs Time) const;
};

struct ChunkRead
{
	std::uint32_t File = 0;
	std::uint32_t Part = 0;
	std::uint64_t Offset = 0;
	ChunkHeader Header;
	Directory Contents;
	std::vector<std::uint32_t> Types; // for each directory entry, position in Recording::Types
	TimeUs First = 0;
	TimeUs Last = 0;
	bool bVerified = false;
	bool bDamaged = false;
};

struct EntityRead
{
	std::string_view TypeName;
	std::string_view Name;
};

class Recording
{
public:
	bool Open(std::vector<std::unique_ptr<ByteSource>> InFiles);

	std::vector<Part> Parts;
	std::vector<Schema> Types;
	std::map<EntityId, EntityRead> Entities;
	/** What the server and the clients call the same thing, and what a client called it before it lost sight of it. */
	std::vector<std::vector<EntityId>> Copies;
	std::unordered_map<EntityId, std::uint32_t> CopiesOf; // which of these an entity is in
	std::vector<ChunkRead> Chunks; // of events, by time
	TimeUs First = 0;
	TimeUs Last = 0;
	/** Where each lane begins. Details are deleted first, so theirs is often later. */
	std::array<TimeUs, 2> LaneFirst = {};
	std::uint32_t DamagedChunks = 0;
	std::vector<std::string> Problems; // with the files as a whole

	/** False, and counted as damaged, when the contents are not intact. */
	bool Decode(ChunkRead& Chunk, DecodedChunk& Into);

private:
	struct RawChunk
	{
		std::uint64_t Offset = 0;
		ChunkHeader Header;
		bool bVerified = false;
		Bytes DirectoryData;
	};

	bool ReadBytes(std::size_t File, std::uint64_t At, std::uint64_t Size, Bytes& Into);
	bool ReadPayload(std::size_t File, std::uint64_t At, const ChunkHeader& Header, Bytes& Into);
	bool ListFromIndex(std::size_t File, std::vector<RawChunk>& Into);
	void ListByScanning(std::size_t File, std::vector<RawChunk>& Into);
	void ReadDefinitions(std::uint32_t PartNumber, std::span<const std::uint8_t> Payload);
	bool AddChunk(std::uint32_t File, std::uint32_t PartNumber, const RawChunk& Raw);
	void AlignParts();
	void FindCopies();
	bool DecodeEvents(const ChunkRead& Chunk, ByteReader& In, DecodedChunk& Into);
	std::string_view ReadTextRef(const Part& Owner, ByteReader& In);
	std::string_view Keep(std::string_view Text);

	std::vector<std::unique_ptr<ByteSource>> Files;
	std::unordered_set<std::string> Texts;
	std::map<std::string_view, std::uint32_t> Servers; // of the network sessions
};
}
