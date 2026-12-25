#include "Core/BlackBoxRecording.h"

#include <algorithm>
#include <set>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace reuse::blackbox
{
namespace
{
/** Where the first intact header in this data starts, or the size of the data. */
std::size_t FindHeader(std::span<const std::uint8_t> Data)
{
	constexpr std::array<std::uint8_t, 4> Marker = {0x42, 0x42, 0x43, 0x4B};
	ChunkHeader Header;
	for (auto Found = Data.begin(); Found != Data.end(); ++Found)
	{
		Found = std::search(Found, Data.end(), Marker.begin(), Marker.end());
		if (Found == Data.end() || ReadHeader(std::span(Found, Data.end()), Header))
		{
			return std::size_t(Found - Data.begin());
		}
	}
	return Data.size();
}
}

bool MemorySource::Read(std::uint64_t At, std::span<std::uint8_t> Into)
{
	if (At > Data.size() || Into.size() > Data.size() - At)
	{
		return false;
	}
	if (!Into.empty())
	{
		std::memcpy(Into.data(), Data.data() + At, Into.size());
	}
	return true;
}

std::shared_ptr<Recording> OpenRecording(std::vector<std::unique_ptr<ByteSource>> Files)
{
	std::shared_ptr<Recording> Result = std::make_shared<Recording>();
	return Result->Open(std::move(Files)) ? Result : nullptr;
}

TimeUs Part::Align(TimeUs Time) const
{
	return TimeUs(std::floor(double(Time) - (Offset + Drift * double(Time)) + 0.5));
}

std::string_view Recording::Keep(std::string_view Text)
{
	return *Texts.insert(ValidText(Text)).first;
}

bool Recording::ReadBytes(std::size_t File, std::uint64_t At, std::uint64_t Size, Bytes& Into)
{
	const std::uint64_t Whole = Files[File]->Size();
	if (At > Whole || Size > Whole - At)
	{
		return false;
	}
	Into.resize(std::size_t(Size));
	return Files[File]->Read(At, Into);
}

bool Recording::ReadPayload(std::size_t File, std::uint64_t At, const ChunkHeader& Header, Bytes& Into)
{
	return ReadBytes(File, At + HeaderBytes, Header.PayloadBytes, Into) && Crc32(Into) == Header.PayloadCrc;
}

bool Recording::ListFromIndex(std::size_t File, std::vector<RawChunk>& Into)
{
	const std::uint64_t Size = Files[File]->Size();
	Bytes Data;
	if (Size < TrailerBytes || !ReadBytes(File, Size - TrailerBytes, TrailerBytes, Data))
	{
		return false;
	}
	ByteReader Trailer(Data);
	const std::uint64_t IndexAt = Trailer.U64();
	if (Trailer.U32() != Crc32(std::span(Data).first(8)) || Trailer.U32() != TrailerMarker)
	{
		return false;
	}
	ChunkHeader Header;
	Bytes Payload;
	if (!ReadBytes(File, IndexAt, HeaderBytes, Data) || !ReadHeader(Data, Header) || Header.Type != ChunkKind::Index
		|| !ReadPayload(File, IndexAt, Header, Payload) || IndexAt + HeaderBytes + Header.PayloadBytes + TrailerBytes != Size)
	{
		return false;
	}
	std::uint64_t At = 0, End = FileMagic.size();
	for (std::span<const std::uint8_t> Rest(Payload); !Rest.empty();)
	{
		ByteReader In(Rest);
		RawChunk& Raw = Into.emplace_back();
		At += In.Varint();
		Raw.Offset = At;
		if (!In.Ok() || !ReadHeader(Rest.subspan(In.Position()), Raw.Header) || Raw.Offset < End || Raw.Offset >= IndexAt)
		{
			return false;
		}
		End = Raw.Offset + HeaderBytes + Raw.Header.PayloadBytes;
		const std::size_t Used = In.Position() + HeaderBytes;
		if (End > IndexAt || Raw.Header.DirectoryBytes > Rest.size() - Used)
		{
			return false;
		}
		const auto Contents = Rest.subspan(Used, Raw.Header.DirectoryBytes);
		Raw.DirectoryData.assign(Contents.begin(), Contents.end());
		Rest = Rest.subspan(Used + Raw.Header.DirectoryBytes);
	}
	return true;
}

void Recording::ListByScanning(std::size_t File, std::vector<RawChunk>& Into)
{
	const std::uint64_t Size = Files[File]->Size();
	std::uint64_t At = FileMagic.size();
	std::uint64_t Patience = 4 * Size + (1 << 26); // bytes to read for chunks that are not what their header says
	bool bLooking = false; // for the next intact chunk after damage
	Bytes Data, Payload;
	while (At + HeaderBytes <= Size)
	{
		RawChunk Raw;
		const bool bHeader = ReadBytes(File, At, HeaderBytes, Data) && ReadHeader(Data, Raw.Header);
		if (bHeader && ReadPayload(File, At, Raw.Header, Payload))
		{
			Raw.Offset = At;
			Raw.bVerified = true;
			Raw.DirectoryData.assign(Payload.begin(), Payload.begin() + std::ptrdiff_t(Raw.Header.DirectoryBytes));
			At += HeaderBytes + Raw.Header.PayloadBytes;
			Into.push_back(std::move(Raw));
			bLooking = false;
			continue;
		}
		DamagedChunks += bLooking ? 0 : 1;
		bLooking = true;
		if (bHeader && Raw.Header.PayloadBytes <= Size - At - HeaderBytes)
		{
			if (Raw.Header.PayloadBytes > Patience)
			{
				break; // no accident looks like this
			}
			Patience -= Raw.Header.PayloadBytes;
		}
		// The size in a damaged chunk may itself be wrong, so look for the next header right after this one.
		for (++At; At + HeaderBytes <= Size;)
		{
			ReadBytes(File, At, std::min<std::uint64_t>(Size - At, 1 << 16), Data);
			const std::size_t Found = FindHeader(Data);
			At += std::min(Found, Data.size() - (HeaderBytes - 1));
			if (Found < Data.size())
			{
				break;
			}
		}
	}
	if (At < Size && !bLooking)
	{
		++DamagedChunks; // less than a header is left of the last one
	}
}

std::string_view Recording::ReadTextRef(const Part& Owner, ByteReader& In)
{
	const std::uint64_t Number = In.Varint();
	if (Number == 0)
	{
		return Keep(In.Text());
	}
	const auto Found = Owner.Strings.find(Number - 1);
	return Found != Owner.Strings.end() ? Found->second : Keep("?");
}

void Recording::ReadDefinitions(std::uint32_t PartNumber, std::span<const std::uint8_t> Payload)
{
	Part& Owner = Parts[PartNumber];
	ByteReader In(Payload);
	std::uint64_t Number = In.Varint();
	for (std::uint64_t Left = In.Varint(); Left > 0 && In.Ok(); --Left, ++Number)
	{
		const std::string_view Text = In.Text();
		if (In.Ok())
		{
			Owner.Strings.try_emplace(Number, Keep(Text));
		}
	}
	for (std::uint64_t Left = In.Varint(); Left > 0 && In.Ok(); --Left)
	{
		Schema Type;
		const std::uint64_t Id = In.Varint();
		Type.Name = CleanName(In.Text());
		const std::uint8_t Flags = In.U8();
		Type.bDecision = Flags & TypeIsDecision;
		Type.Keep = Flags & TypeIsMain ? Lane::Main : Lane::Detail;
		for (std::uint64_t Fields = In.Varint(); Fields > 0 && In.Ok(); --Fields)
		{
			const std::string_view Name = In.Text();
			const std::uint8_t FieldKind = In.U8();
			Type.Fields.push_back({CleanName(Name), Kind(std::clamp<std::uint8_t>(FieldKind, 1, std::uint8_t(Kind::Position)))});
		}
		if (In.Ok() && Id > 0 && Id <= 0xFFFF && Owner.Types.try_emplace(TypeId(Id), std::uint32_t(Types.size())).second)
		{
			Types.push_back(std::move(Type));
		}
	}
	for (std::uint64_t Left = In.Varint(); Left > 0 && In.Ok(); --Left)
	{
		const EntityId Id = In.Varint();
		const std::string_view TypeName = ReadTextRef(Owner, In);
		const std::string_view Name = ReadTextRef(Owner, In);
		if (In.Ok() && Id > 0 && Id <= MaxEntityId)
		{
			Entities[GlobalId(PartNumber, Id)] = {TypeName, Name};
		}
	}
}

bool Recording::AddChunk(std::uint32_t File, std::uint32_t PartNumber, const RawChunk& Raw)
{
	ChunkRead Chunk;
	Chunk.File = File;
	Chunk.Part = PartNumber;
	Chunk.Offset = Raw.Offset;
	Chunk.Header = Raw.Header;
	Chunk.bVerified = Raw.bVerified;
	if (!ReadDirectory(Raw.DirectoryData, Chunk.Contents) || Chunk.Contents.LastId > MaxEntityId || Raw.Header.First < 0
		|| Raw.Header.Last > MaxTime)
	{
		return false;
	}
	Part& Owner = Parts[PartNumber];
	for (const TypeEntry& Entry : Chunk.Contents.Types)
	{
		const auto [Found, bUnknown] = Owner.Types.try_emplace(Entry.Id, std::uint32_t(Types.size()));
		if (bUnknown)
		{
			// Its definition was damaged. The events are still readable, only the names are gone.
			Schema& Type = Types.emplace_back();
			Type.Name = "type_" + std::to_string(Entry.Id);
			Type.bDecision = Entry.Flags & TypeIsDecision;
			Type.Keep = Entry.Flags & TypeIsMain ? Lane::Main : Lane::Detail;
			for (const Kind FieldKind : Entry.Fields)
			{
				Type.Fields.push_back({"field_" + std::to_string(Type.Fields.size() + 1), FieldKind});
			}
		}
		const Schema& Type = Types[Found->second];
		const bool bSame = Type.bDecision == bool(Entry.Flags & TypeIsDecision)
			&& std::equal(Type.Fields.begin(), Type.Fields.end(), Entry.Fields.begin(), Entry.Fields.end(),
				[](const Field& F, Kind K) { return F.Type == K; });
		if (!bSame)
		{
			return false;
		}
		Chunk.Types.push_back(Found->second);
	}
	for (EntityId& Entity : Chunk.Contents.Entities)
	{
		Entity = GlobalId(PartNumber, Entity);
	}
	Chunk.Contents.FirstId = GlobalId(PartNumber, Chunk.Contents.FirstId);
	Chunk.Contents.LastId = GlobalId(PartNumber, Chunk.Contents.LastId);
	Chunks.push_back(std::move(Chunk));
	return true;
}

bool Recording::Open(std::vector<std::unique_ptr<ByteSource>> InFiles)
{
	Files = std::move(InFiles);
	struct Listed
	{
		std::uint32_t File;
		std::uint32_t Part;
		std::vector<RawChunk> Chunks;
	};
	std::vector<Listed> All;
	std::unordered_set<std::string> Seen;
	for (std::size_t File = 0; File < Files.size(); ++File)
	{
		const std::string Which = "file " + std::to_string(File + 1);
		Bytes Data, Payload;
		if (!ReadBytes(File, 0, FileMagic.size(), Data) || !std::equal(Data.begin(), Data.end(), FileMagic.begin()))
		{
			const bool bNewer = Data.size() == FileMagic.size() && std::equal(Data.begin(), Data.begin() + 4, FileMagic.begin());
			Problems.push_back(Which + (bNewer ? " was written by a newer version" : " is not a recording"));
			continue;
		}
		std::map<std::string, std::string, std::less<>> Info;
		ChunkHeader Header;
		if (ReadBytes(File, FileMagic.size(), HeaderBytes, Data) && ReadHeader(Data, Header) && Header.Type == ChunkKind::Info
			&& ReadPayload(File, FileMagic.size(), Header, Payload))
		{
			ByteReader In(Payload);
			for (std::uint64_t Left = In.Varint(); Left > 0 && In.Ok(); --Left)
			{
				const std::string_view Key = In.Text();
				const std::string_view Text = In.Text();
				if (In.Ok())
				{
					Info.try_emplace(ValidText(Key), ValidText(Text));
				}
			}
		}
		const auto Note = [&](const char* Key) { return Info.contains(Key) ? Info[Key] : std::string(); };
		// A file that lost its description most likely belongs to the first recording.
		const std::string Name = !Info.empty() || Parts.empty() ? Note("recording") : Parts[0].Recording;
		if (!Info.empty() && !Seen.insert(Name + "/" + Note("lane") + "/" + Note("segment")).second)
		{
			Problems.push_back(Which + " repeats another file and was ignored");
			continue;
		}
		std::size_t Number = 0;
		while (Number < Parts.size() && Parts[Number].Recording != Name)
		{
			++Number;
		}
		if (Number == MaxParts)
		{
			Problems.push_back(Which + " was ignored: too many recordings at once");
			continue;
		}
		if (Number == Parts.size())
		{
			Part& New = Parts.emplace_back();
			New.Recording = Name;
			New.Role = Note("role");
			New.App = Note("app");
			New.StartedUtcMs = std::clamp<std::int64_t>(std::strtoll(Note("started_utc_ms").c_str(), nullptr, 10), 0, std::int64_t(1) << 50);
		}
		++Parts[Number].Files;
		Listed& List = All.emplace_back(Listed{std::uint32_t(File), std::uint32_t(Number), {}});
		if (!ListFromIndex(File, List.Chunks))
		{
			List.Chunks.clear();
			ListByScanning(File, List.Chunks);
			Parts[Number].bEndedCleanly = false;
		}
	}
	for (const Listed& List : All)
	{
		for (const RawChunk& Raw : List.Chunks)
		{
			Bytes Payload;
			if (Raw.Header.Type == ChunkKind::Definitions)
			{
				if (ReadPayload(List.File, Raw.Offset, Raw.Header, Payload))
				{
					ReadDefinitions(List.Part, Payload);
				}
				else
				{
					++DamagedChunks;
				}
			}
		}
	}
	for (const Listed& List : All)
	{
		for (const RawChunk& Raw : List.Chunks)
		{
			if (Raw.Header.Type == ChunkKind::Events && !AddChunk(List.File, List.Part, Raw))
			{
				++DamagedChunks;
			}
		}
	}
	if (Parts.size() > 1)
	{
		AlignParts();
	}
	FindCopies();
	for (ChunkRead& Chunk : Chunks)
	{
		Chunk.First = Parts[Chunk.Part].Align(Chunk.Header.First);
		Chunk.Last = Parts[Chunk.Part].Align(Chunk.Header.Last);
	}
	std::stable_sort(Chunks.begin(), Chunks.end(), [](const ChunkRead& A, const ChunkRead& B) { return A.First < B.First; });
	std::array<bool, 2> bSeen = {};
	for (std::size_t I = 0; I < Chunks.size(); ++I)
	{
		First = I ? First : Chunks[I].First;
		Last = I ? std::max(Last, Chunks[I].Last) : Chunks[I].Last;
		for (const std::uint32_t T : Chunks[I].Types)
		{
			const std::size_t Which = Types[T].Keep == Lane::Main;
			LaneFirst[Which] = bSeen[Which] ? LaneFirst[Which] : Chunks[I].First;
			bSeen[Which] = true;
		}
	}
	return !Parts.empty();
}

/**
 * Network delay only ever makes the server's clock look late, so the truth lies on the line that touches the
 * lowest differences from below. Among the lines that do, the edge of the lower convex hull that spans the
 * middle of the recording leaves the least total difference. It removes drift as well as the offset.
 */
void Recording::AlignParts()
{
	struct Point
	{
		double X, Y;
	};
	struct Clock
	{
		std::vector<Point> Points;
		double RoundTripUs = 0;
	};
	std::map<std::string_view, std::map<std::uint32_t, Clock>> Sessions; // by session, then by part
	std::vector<std::string_view> Order;
	for (ChunkRead& Chunk : Chunks)
	{
		const bool bSync = std::any_of(Chunk.Types.begin(), Chunk.Types.end(), [&](std::uint32_t T) { return Types[T].Name == "bb_sync"; });
		DecodedChunk Data;
		if (!bSync || !Decode(Chunk, Data))
		{
			continue;
		}
		for (const EventRead& E : Data.Events)
		{
			const Value* V = Data.Values.data() + E.FirstValue;
			if (Types[E.Type].Name != "bb_sync" || Types[E.Type].Fields.size() != 3 || V[0].Type != Kind::Text
				|| V[1].Type != Kind::Int || V[1].Int < 0 || V[1].Int > MaxTime || V[2].Type != Kind::Float)
			{
				continue;
			}
			if (!Sessions.contains(V[0].Text))
			{
				Order.push_back(V[0].Text);
			}
			Clock& Mine = Sessions[V[0].Text][Chunk.Part];
			const double RoundTrip = std::clamp(V[2].Float, 0.0, 10000.0) * 1000;
			Mine.RoundTripUs = Mine.Points.empty() ? RoundTrip : std::min(Mine.RoundTripUs, RoundTrip);
			Mine.Points.push_back({double(E.Time), double(E.Time) - double(V[1].Int)});
		}
	}
	const std::map<std::uint32_t, Clock>* Best = nullptr;
	for (const std::string_view Session : Order)
	{
		for (const auto& [P, Mine] : Sessions[Session])
		{
			if (Parts[P].Role == "server")
			{
				Servers.try_emplace(Session, P);
			}
		}
		if (!Best || Sessions[Session].size() > Best->size())
		{
			Best = &Sessions[Session];
		}
	}
	const std::uint32_t Reference = Best ? Best->begin()->first : 0;
	for (std::uint32_t P = 0; Best && P < Parts.size(); ++P)
	{
		const auto Found = Best->find(P);
		if (Found == Best->end())
		{
			continue;
		}
		std::vector<Point> Points = Found->second.Points;
		std::stable_sort(Points.begin(), Points.end(), [](const Point& A, const Point& B) { return A.X != B.X ? A.X < B.X : A.Y < B.Y; });
		double Lowest = Points[0].Y, Middle = 0;
		std::vector<Point> Hull;
		for (const Point& New : Points)
		{
			Lowest = std::min(Lowest, New.Y);
			Middle += New.X;
			while (Hull.size() >= 2)
			{
				const Point &A = Hull[Hull.size() - 2], &B = Hull.back();
				if ((B.X - A.X) * (New.Y - A.Y) - (B.Y - A.Y) * (New.X - A.X) > 0)
				{
					break;
				}
				Hull.pop_back();
			}
			if (Hull.empty() || New.X > Hull.back().X)
			{
				Hull.push_back(New);
			}
		}
		Middle /= double(Points.size());
		Part& Mine = Parts[P];
		Mine.AlignedBy = "session";
		Mine.Offset = Lowest;
		std::size_t Edge = 1;
		while (Edge + 1 < Hull.size() && Hull[Edge].X < Middle)
		{
			++Edge;
		}
		if (Edge < Hull.size() && Points.back().X - Points.front().X >= 60e6)
		{
			const Point &A = Hull[Edge - 1], &B = Hull[Edge];
			const double Slope = (B.Y - A.Y) / (B.X - A.X);
			if (std::fabs(Slope) <= 5e-4) // more than any real clock drifts
			{
				Mine.Drift = Slope;
				Mine.Offset = A.Y - Slope * A.X;
			}
		}
		Mine.Offset -= Found->second.RoundTripUs / 2;
	}
	for (Part& Mine : Parts)
	{
		if (Mine.AlignedBy.empty())
		{
			Mine.AlignedBy = "wall clock";
			Mine.Offset = Parts[Reference].Offset - double(Mine.StartedUtcMs - Parts[Reference].StartedUtcMs) * 1000;
		}
	}
}

void Recording::FindCopies()
{
	std::map<std::pair<std::string_view, std::int64_t>, std::set<EntityId>> Groups; // by session and the server's number
	for (ChunkRead& Chunk : Chunks)
	{
		const bool bAny = std::any_of(Chunk.Types.begin(), Chunk.Types.end(), [&](std::uint32_t T) { return Types[T].Name == "bb_same"; });
		DecodedChunk Data;
		if (!bAny || !Decode(Chunk, Data))
		{
			continue;
		}
		for (const EventRead& E : Data.Events)
		{
			const Value* V = Data.Values.data() + E.FirstValue;
			if (Types[E.Type].Name == "bb_same" && Types[E.Type].Fields.size() == 2 && E.Entity && V[0].Type == Kind::Text
				&& V[1].Type == Kind::Int && V[1].Int > 0 && EntityId(V[1].Int) <= MaxEntityId)
			{
				Groups[{V[0].Text, V[1].Int}].insert(E.Entity);
			}
		}
	}
	for (auto& [Key, Group] : Groups)
	{
		if (const auto Server = Servers.find(Key.first); Server != Servers.end())
		{
			if (const EntityId Original = GlobalId(Server->second, EntityId(Key.second)); Entities.contains(Original))
			{
				Group.insert(Original);
			}
		}
		if (Group.size() > 1)
		{
			for (const EntityId Id : Group)
			{
				CopiesOf.try_emplace(Id, std::uint32_t(Copies.size()));
			}
			Copies.emplace_back(Group.begin(), Group.end());
		}
	}
}

bool Recording::Decode(ChunkRead& Chunk, DecodedChunk& Into)
{
	Into = {};
	Bytes Payload;
	if (!Chunk.bDamaged)
	{
		const bool bRead = Chunk.bVerified ? ReadBytes(Chunk.File, Chunk.Offset + HeaderBytes, Chunk.Header.PayloadBytes, Payload)
			: ReadPayload(Chunk.File, Chunk.Offset, Chunk.Header, Payload);
		ByteReader In(std::span<const std::uint8_t>(Payload).subspan(bRead ? Chunk.Header.DirectoryBytes : 0));
		if (bRead && DecodeEvents(Chunk, In, Into))
		{
			Chunk.bVerified = true;
			return true;
		}
		Chunk.bDamaged = true;
		++DamagedChunks;
	}
	Into = {};
	return false;
}

bool Recording::DecodeEvents(const ChunkRead& Chunk, ByteReader& In, DecodedChunk& Into)
{
	const Part& Owner = Parts[Chunk.Part];
	TimeUs Time = Chunk.Header.First;
	const std::int64_t FirstId = std::int64_t(Chunk.Contents.FirstId & MaxEntityId), LastId = std::int64_t(Chunk.Contents.LastId & MaxEntityId);
	std::int64_t Id = FirstId, Entity = 0;
	std::vector<std::int64_t> LastEntity(Chunk.Types.size());
	std::unordered_map<std::uint64_t, std::uint32_t> Latest; // first value of the last event of a type and entity
	const auto Inside = [](std::int64_t V) { return V >= 0 && std::uint64_t(V) <= MaxEntityId; };
	Into.Events.reserve(std::min<std::size_t>(Chunk.Header.Events, In.Left()));
	for (std::uint32_t Number = 0; Number < Chunk.Header.Events; ++Number)
	{
		const std::uint8_t Head = In.U8();
		const std::uint64_t Where = Head >> 4 < 15 ? Head >> 4 : In.Varint();
		if (Where >= Chunk.Types.size())
		{
			return false;
		}
		const Schema& Type = Types[Chunk.Types[Where]];
		Time = Plus(Time, std::int64_t(In.Varint()));
		Id = Plus(Id, In.Signed());
		if (!(Head & SameEntity))
		{
			Entity = Plus(LastEntity[Where], In.Signed());
		}
		LastEntity[Where] = Entity;
		EventRead E;
		E.Shift = Head & HasWeight ? In.U8() : 0;
		const std::int64_t Cause = Head & HasCause ? Minus(Id, In.Signed()) : 0;
		const std::uint64_t Empty = Head & HasEmpty ? In.Varint() : 0;
		if (!In.Ok() || Time > Chunk.Header.Last || Time < Chunk.Header.First || Id < FirstId || Id > LastId || !Inside(Entity)
			|| !Inside(Cause) || E.Shift > MaxWeightShift)
		{
			return false;
		}
		E.Time = Owner.Align(Time);
		E.Id = GlobalId(Chunk.Part, std::uint64_t(Id));
		E.Cause = GlobalId(Chunk.Part, std::uint64_t(Cause));
		E.Entity = GlobalId(Chunk.Part, std::uint64_t(Entity));
		E.Type = Chunk.Types[Where];
		E.FirstValue = std::uint32_t(Into.Values.size());
		E.FirstOption = std::uint32_t(Into.Options.size());

		const auto [Found, bFirst] = Latest.try_emplace(std::uint64_t(Entity) << 16 | Where, E.FirstValue);
		const std::uint32_t Before = Found->second;
		Found->second = E.FirstValue;
		for (std::size_t F = 0; F < Type.Fields.size(); ++F)
		{
			const Kind FieldKind = Type.Fields[F].Type;
			Value V;
			if (!(Empty >> F & 1))
			{
				const Value Old = bFirst ? Value() : Into.Values[Before + F];
				const bool bDelta = Old.Type != Kind::None;
				switch (FieldKind)
				{
				case Kind::Int:
					V = Value::OfInt(Plus(bDelta ? Old.Int : 0, In.Signed()));
					break;
				case Kind::Entity:
				{
					const std::int64_t Other = Plus(bDelta ? Old.Int & std::int64_t(MaxEntityId) : 0, In.Signed());
					if (!Inside(Other))
					{
						return false;
					}
					V = Value::OfEntity(GlobalId(Chunk.Part, std::uint64_t(Other)));
					break;
				}
				case Kind::Event:
				{
					const std::int64_t Other = Minus(Id, In.Signed());
					if (!Inside(Other))
					{
						return false;
					}
					V = Value::OfEvent(GlobalId(Chunk.Part, std::uint64_t(Other)));
					break;
				}
				case Kind::Bool: V = Value::OfBool(In.U8() != 0); break;
				case Kind::Float: V = In.Float(); break;
				case Kind::Text: V = Value::OfText(ReadTextRef(Owner, In)); break;
				default:
					V.Type = Kind::Position;
					for (std::size_t Axis = 0; Axis < 3; ++Axis)
					{
						const std::int64_t Tenths = Plus(bDelta ? Old.Tenths[Axis] : 0, In.Signed());
						if (Tenths != std::int32_t(Tenths))
						{
							return false;
						}
						V.Tenths[Axis] = std::int32_t(Tenths);
					}
				}
			}
			Into.Values.push_back(V);
		}
		if (Type.bDecision)
		{
			const std::uint64_t Chosen = In.Varint(), Count = In.Varint();
			if (Count > MaxOptions || Chosen > Count)
			{
				return false;
			}
			E.Chosen = std::int32_t(Chosen) - 1;
			E.Options = std::uint32_t(Count);
			for (std::uint64_t O = 0; O < Count; ++O)
			{
				OptionRead Choice;
				Choice.Name = ReadTextRef(Owner, In);
				Choice.Score = In.Float();
				const std::uint64_t Weights = In.Varint();
				if (Weights != 0 && Weights != Type.Fields.size())
				{
					return false;
				}
				Choice.FirstWeight = std::uint32_t(Into.Weights.size());
				Choice.Weights = std::uint32_t(Weights);
				for (std::uint64_t W = 0; W < Weights; ++W)
				{
					Into.Weights.push_back(In.Float());
				}
				Into.Options.push_back(Choice);
			}
		}
		if (!In.Ok())
		{
			return false;
		}
		Into.Events.push_back(E);
	}
	return In.Left() == 0;
}
}
