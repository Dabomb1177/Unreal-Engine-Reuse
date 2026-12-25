#include "Core/BlackBoxFormat.h"

#include <algorithm>

namespace reuse::blackbox
{
void WriteHeader(Bytes& Target, const ChunkHeader& Header)
{
	const std::size_t Start = Target.size();
	ByteWriter Out(Target);
	Out.U32(ChunkMarker);
	Out.U8(std::uint8_t(Header.Type));
	Out.U8(1);
	Out.U8(0);
	Out.U8(0);
	Out.U32(Header.PayloadBytes);
	Out.U32(Header.Events);
	Out.U64(std::uint64_t(Header.First));
	Out.U64(std::uint64_t(Header.Last));
	Out.U32(Header.DirectoryBytes);
	Out.U32(Header.PayloadCrc);
	Out.U32(Crc32(std::span(Target).subspan(Start)));
}

bool ReadHeader(std::span<const std::uint8_t> Data, ChunkHeader& Header)
{
	if (Data.size() < HeaderBytes)
	{
		return false;
	}
	ByteReader In(Data.first(HeaderBytes));
	if (In.U32() != ChunkMarker)
	{
		return false;
	}
	const std::uint8_t Type = In.U8();
	const bool bKnown = In.U8() == 1 && Type >= std::uint8_t(ChunkKind::Info) && Type <= std::uint8_t(ChunkKind::Index);
	In.U8();
	In.U8();
	Header.Type = ChunkKind(Type);
	Header.PayloadBytes = In.U32();
	Header.Events = In.U32();
	Header.First = std::int64_t(In.U64());
	Header.Last = std::int64_t(In.U64());
	Header.DirectoryBytes = In.U32();
	Header.PayloadCrc = In.U32();
	return In.U32() == Crc32(Data.first(HeaderBytes - 4)) && bKnown && Header.DirectoryBytes <= Header.PayloadBytes
		&& Header.First <= Header.Last;
}

void WriteChunk(Bytes& Target, ChunkHeader Header, std::span<const std::uint8_t> Payload)
{
	Header.PayloadBytes = std::uint32_t(Payload.size());
	Header.PayloadCrc = Crc32(Payload);
	WriteHeader(Target, Header);
	Target.insert(Target.end(), Payload.begin(), Payload.end());
}

std::string Definitions::Clean(std::string_view Raw) const
{
	return Scrub(ValidText(Raw), Players);
}

std::int64_t Definitions::Intern(std::string_view Raw, bool bFromCode)
{
	auto& Known = Numbers[bFromCode];
	if (const auto Found = Known.find(Raw); Found != Known.end())
	{
		return Found->second;
	}
	if (StringBytes + Raw.size() > MaxStringBytes)
	{
		return -1;
	}
	StringBytes += Raw.size() + 64; // about what the tables cost for each string
	const std::string& Text = Strings.emplace_back(Interned{bFromCode ? Scrub(ValidText(Raw)) : Clean(Raw), bFromCode}).Text;
	const std::string_view Key = Text != Raw ? RawKeys.emplace_back(Raw) : Text;
	return Known.emplace(Key, std::int64_t(Strings.size()) - 1).first->second;
}

void Definitions::HidePlayers(std::span<const std::string> Names)
{
	constexpr std::size_t MaxPlayers = 256;
	std::vector<std::string> New;
	for (const std::string& Name : Names)
	{
		if (Name.size() > 1 && std::find(Players.begin(), Players.end(), Name) == Players.end())
		{
			New.push_back(Name);
			Players.push_back(Name);
		}
	}
	if (New.empty())
	{
		return;
	}
	Players.erase(Players.begin(), Players.end() - std::ptrdiff_t(std::min(Players.size(), MaxPlayers)));
	for (std::size_t I = 0; I < Strings.size(); ++I)
	{
		std::string& Text = Strings[I].Text;
		std::string Cleaned = Strings[I].bFromCode ? Text : Scrub(Text, New);
		if (Cleaned == Text)
		{
			continue;
		}
		if (const auto Found = Numbers[0].find(Text); Found != Numbers[0].end() && Found->second == std::int64_t(I))
		{
			Numbers[0].erase(Found); // its key is the text that is about to change
			Numbers[0].emplace(RawKeys.emplace_back(Text), std::int64_t(I));
		}
		Text = std::move(Cleaned);
	}
	for (EntityName& E : Entities)
	{
		E.Name = Scrub(E.Name, New);
	}
}

void Definitions::AddEntity(EntityId Id, std::string_view TypeName, std::string_view Name)
{
	Living.insert(Id);
	Entities.push_back({Id, Intern(TypeName, true), Clean(Name)});
	// The living move to the back of the queue, so that later files name them too. If nearly everyone
	// is alive, give up after a while and forget the oldest.
	for (int Moves = 0; Entities.size() > MaxEntities; ++Moves)
	{
		EntityName Oldest = std::move(Entities.front());
		Entities.pop_front();
		++FirstEntity;
		if (Moves < 64 && Living.contains(Oldest.Id))
		{
			Entities.push_back(std::move(Oldest));
		}
		else
		{
			Living.erase(Oldest.Id);
		}
	}
}

void Definitions::WriteSince(Mark& Since, Bytes& Target) const
{
	const std::size_t EntityEnd = FirstEntity + Entities.size();
	if (Since.Strings == Strings.size() && Since.Types == Types.size() && Since.Entities == EntityEnd)
	{
		return;
	}
	Bytes Payload;
	ByteWriter Out(Payload);
	Out.Varint(Since.Strings);
	Out.Varint(Strings.size() - Since.Strings);
	for (std::size_t I = Since.Strings; I < Strings.size(); ++I)
	{
		Out.Text(Strings[I].Text);
	}
	Out.Varint(Types.size() - Since.Types);
	for (std::size_t I = Since.Types; I < Types.size(); ++I)
	{
		const auto& [Id, Type] = Types[I];
		Out.Varint(Id);
		Out.Text(Type.Name);
		Out.U8(std::uint8_t((Type.bDecision ? TypeIsDecision : 0) | (Type.Keep == Lane::Main ? TypeIsMain : 0)));
		Out.Varint(Type.Fields.size());
		for (const Field& F : Type.Fields)
		{
			Out.Text(F.Name);
			Out.U8(std::uint8_t(F.Type));
		}
	}
	const std::size_t FirstNew = Since.Entities > FirstEntity ? Since.Entities - FirstEntity : 0;
	Out.Varint(Entities.size() - FirstNew);
	for (std::size_t I = FirstNew; I < Entities.size(); ++I)
	{
		const EntityName& E = Entities[I];
		Out.Varint(E.Id);
		Out.Varint(std::uint64_t(E.TypeName + 1));
		if (E.TypeName < 0)
		{
			Out.Text("?");
		}
		Out.U8(0);
		Out.Text(E.Name);
	}
	WriteChunk(Target, {.Type = ChunkKind::Definitions}, Payload);
	Since = {Strings.size(), Types.size(), EntityEnd};
}

void WriteDirectory(Bytes& Target, const Directory& Contents)
{
	ByteWriter Out(Target);
	Out.Varint(Contents.Types.size());
	for (const TypeEntry& Type : Contents.Types)
	{
		Out.Varint(Type.Id);
		Out.Varint(Type.Events);
		Out.Varint(Type.Weighted);
		Out.U8(Type.Flags);
		Out.Varint(Type.Fields.size());
		for (const Kind F : Type.Fields)
		{
			Out.U8(std::uint8_t(F));
		}
	}
	Out.Varint(Contents.FirstId);
	Out.Varint(Contents.LastId - Contents.FirstId);
	Out.Varint(Contents.Entities.size());
	EntityId Before = 0;
	for (const EntityId Entity : Contents.Entities)
	{
		Out.Varint(Entity - Before);
		Before = Entity;
	}
}

bool ReadDirectory(std::span<const std::uint8_t> Data, Directory& Contents)
{
	ByteReader In(Data);
	for (std::uint64_t Left = In.Varint(); Left > 0 && In.Ok(); --Left)
	{
		TypeEntry Type;
		const std::uint64_t Id = In.Varint();
		Type.Id = TypeId(Id);
		Type.Events = In.Varint();
		Type.Weighted = In.Varint();
		Type.Flags = In.U8();
		const std::uint64_t Fields = In.Varint();
		if (Id == 0 || Id > 0xFFFF || Fields > MaxFields || Contents.Types.size() == MaxTypes)
		{
			return false;
		}
		for (std::uint64_t F = 0; F < Fields; ++F)
		{
			const std::uint8_t FieldKind = In.U8();
			if (FieldKind == 0 || FieldKind > std::uint8_t(Kind::Position))
			{
				return false;
			}
			Type.Fields.push_back(Kind(FieldKind));
		}
		Contents.Types.push_back(std::move(Type));
	}
	Contents.FirstId = In.Varint();
	Contents.LastId = Contents.FirstId + In.Varint();
	EntityId Entity = 0;
	for (std::uint64_t Left = In.Varint(); Left > 0 && In.Ok(); --Left)
	{
		Entity += In.Varint();
		if (Entity > MaxEntityId)
		{
			return false;
		}
		Contents.Entities.push_back(Entity);
	}
	return In.Ok() && Contents.LastId >= Contents.FirstId;
}

void WriteInfo(Bytes& Target, const Notes& Info)
{
	Bytes Payload;
	ByteWriter Out(Payload);
	Out.Varint(Info.size());
	for (const auto& [Key, Text] : Info)
	{
		Out.Text(Key);
		Out.Text(Text);
	}
	WriteChunk(Target, {.Type = ChunkKind::Info}, Payload);
}

void WriteIndex(Bytes& Target, std::span<const IndexEntry> Chunks, std::uint64_t IndexOffset)
{
	Bytes Payload;
	ByteWriter Out(Payload);
	std::uint64_t Before = 0;
	for (const IndexEntry& Chunk : Chunks)
	{
		Out.Varint(Chunk.Offset - Before);
		Before = Chunk.Offset;
		WriteHeader(Payload, Chunk.Header);
		Payload.insert(Payload.end(), Chunk.DirectoryData.begin(), Chunk.DirectoryData.end());
	}
	WriteChunk(Target, {.Type = ChunkKind::Index}, Payload);
	const std::size_t Start = Target.size();
	ByteWriter End(Target);
	End.U64(IndexOffset);
	End.U32(Crc32(std::span(Target).subspan(Start)));
	End.U32(TrailerMarker);
}
}
