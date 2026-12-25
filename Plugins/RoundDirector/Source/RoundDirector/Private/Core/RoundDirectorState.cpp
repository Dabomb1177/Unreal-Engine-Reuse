#include "Core/RoundDirectorCore.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <type_traits>

namespace reuse::rounddirector
{
namespace
{
constexpr std::uint32_t StateMagic = 0x52444932; // "RDI2"

std::uint64_t HashBytes(std::span<const std::uint8_t> Bytes, std::uint64_t Hash = 14695981039346656037ull)
{
	for (const std::uint8_t Byte : Bytes)
	{
		Hash = (Hash ^ Byte) * 1099511628211ull;
	}
	return Hash;
}

bool IsShare(double Value)
{
	return Value >= 0 && Value <= 1;
}

/** Writes fixed-width little-endian values, whatever the machine. */
struct StateWriter
{
	static constexpr bool bLoading = false;
	std::vector<std::uint8_t>& Bytes;

	template <class T> void Bits(T Value)
	{
		for (std::size_t i = 0; i < sizeof(T); ++i)
		{
			Bytes.push_back(std::uint8_t(Value >> (8 * i)));
		}
	}
	template <class T> void operator()(T& Value)
	{
		if constexpr (std::is_same_v<T, double>)
		{
			Bits(std::bit_cast<std::uint64_t>(Value));
		}
		else if constexpr (std::is_enum_v<T> || std::is_same_v<T, bool>)
		{
			Bits(std::uint8_t(Value));
		}
		else
		{
			Bits(std::make_unsigned_t<T>(Value));
		}
	}
	void Enum(auto& Value, int) { (*this)(Value); }
	template <class T, class F> void List(std::vector<T>& Values, std::size_t, F&& Item)
	{
		Bits(std::uint32_t(Values.size()));
		for (T& Value : Values)
		{
			Item(Value);
		}
	}
};

/** Reads the same, and refuses anything that cannot have been written. */
struct StateReader
{
	static constexpr bool bLoading = true;
	std::span<const std::uint8_t> Bytes;
	bool bOk = true;

	template <class T> T Bits()
	{
		T Value = 0;
		if (Bytes.size() < sizeof(T))
		{
			bOk = false;
			return Value;
		}
		for (std::size_t i = 0; i < sizeof(T); ++i)
		{
			Value = T(Value | T(T(Bytes[i]) << (8 * i)));
		}
		Bytes = Bytes.subspan(sizeof(T));
		return Value;
	}
	template <class T> void operator()(T& Value)
	{
		if constexpr (std::is_same_v<T, double>)
		{
			const double Read = std::bit_cast<double>(Bits<std::uint64_t>());
			bOk &= std::isfinite(Read) && std::fabs(Read) < 1e15;
			Value = bOk ? Read : 0;
		}
		else if constexpr (std::is_same_v<T, bool>)
		{
			const std::uint8_t Read = Bits<std::uint8_t>();
			bOk &= Read <= 1;
			Value = Read == 1;
		}
		else
		{
			Value = T(Bits<std::make_unsigned_t<T>>());
		}
	}
	template <class E> void Enum(E& Value, int Last)
	{
		const std::uint8_t Read = Bits<std::uint8_t>();
		bOk &= Read <= Last;
		Value = bOk ? E(Read) : E(0);
	}
	template <class T, class F> void List(std::vector<T>& Values, std::size_t Most, F&& Item)
	{
		const std::uint32_t Count = Bits<std::uint32_t>();
		Values.clear();
		if (Count > Most || Count > Bytes.size())
		{
			bOk = false;
			return;
		}
		Values.resize(Count);
		for (T& Value : Values)
		{
			Item(Value);
		}
	}
};
}

std::uint64_t Director::NamesHash() const
{
	std::string Names;
	const auto Add = [&Names](const std::string& Name) { Names += Name + '\n'; };
	for (const Archetype& Kind : Rules.Archetypes) Add(Kind.Name);
	Names += '\f';
	for (const SpecialRound& Kind : Rules.Specials) Add(Kind.Name);
	Names += '\f';
	for (const DropKind& Kind : Rules.Drops.Kinds) Add(Kind.Name);
	return HashBytes({reinterpret_cast<const std::uint8_t*>(Names.data()), Names.size()});
}

/** The one list of saved fields, used in both directions. */
template <class ArchiveType> void Director::Transfer(ArchiveType& Archive)
{
	const auto Many = [&Archive](auto&... Values) { (Archive(Values), ...); };
	const auto Vector = [&Many](Vec3& V) { Many(V.X, V.Y, V.Z); };

	Archive.Enum(Phase, int(RoundPhase::GameOver));
	Archive.Enum(Ending, int(MatchEnd::Completed));
	Many(Now, TimeLeft, NobodySeconds, EmptySeconds, StarvedSeconds, Round, Special, NextSpecial, LastSpecialRound, MatchSeed);
	Many(Ledger.Total, Ledger.Owed, Ledger.Pending, Ledger.Alive, Ledger.Killed, Ledger.Refunded, Ledger.Spawned, Ledger.Recycled);
	Many(Share, RoundShare, BudgetPoints, LetGo, bRepeat, SpeedSpread, NextEnemy, ScheduleRandom.State, SpawnRandom.State, DropRandom.State);
	Many(DropMisses, DropsDue, DropsThisRound, NextDropAt);
	Archive.List(SpecialDue, 100000, Archive);
	Archive.List(DropBag, 25600, Archive);
	Archive.List(DropKindCounts, 256, Archive);
	Archive.List(Kinds, MaxArchetypes, [&](KindState& Kind)
		{ Many(Kind.Owed, Kind.Reserved, Kind.Living, Kind.Bought, Kind.Failures, Kind.bBlocked, Kind.ReadyAt, Kind.Credit); });
	Archive.List(Players, 1000, [&](Player& P)
	{
		Many(P.Id);
		Archive.Enum(P.Condition, int(PlayerCondition::Spectating));
		Many(P.bExpected, P.bHasView, P.Slot);
		Vector(P.View.Position);
		Vector(P.View.Eye);
		Vector(P.View.Forward);
		Vector(P.View.Velocity);
		Archive.Enum(P.Pace.Phase, int(PacePhase::Relief));
		Many(P.Ammo, P.Pace.Seconds, P.Pace.Harm, P.Pace.Pressure, P.Charge, P.Served, P.RetryAt, P.BlockedSince, P.LeftAt,
			P.Spawned, P.Enemies, P.CloseEnemies);
	});
	Archive.List(Enemies, 100000, [&](Enemy& Foe)
	{
		Many(Foe.Id, Foe.Archetype, Foe.bPending, Foe.bReserved, Foe.Target, Foe.Point);
		Vector(Foe.Position);
		Vector(Foe.Anchor);
		Many(Foe.PendingUntil, Foe.AnchorAt, Foe.ActiveAt, Foe.EngagedAt, Foe.WindowAt, Foe.WindowDistance, Foe.CheckAt, Foe.bCutOff);
	});
	Archive.List(Events, 1000000, [&](Event& E)
	{
		Archive.Enum(E.Type, int(EventType::GameOver));
		Archive.Enum(E.Tier, int(SpawnTier::Exposed));
		Many(E.Round, E.bWon, E.Enemy, E.Archetype, E.Index, E.Point, E.Player, E.Health, E.Speed);
		Vector(E.Position);
	});
	std::vector<ZoneId> Zones = Selector.GetClosedZones();
	Archive.List(Zones, 100000, Archive);
	std::vector<SpawnSelector::Memory> Memory = Selector.SaveMemory();
	Archive.List(Memory, 1000000, [&](SpawnSelector::Memory& M) { Many(M.Id, M.ReadyAt, M.LastUsed, M.SeenUntil, M.FailedUntil); });
	if constexpr (ArchiveType::bLoading)
	{
		Selector.SetClosedZones(std::move(Zones));
		Selector.LoadMemory(Memory);
	}
}

void Director::Save(std::vector<std::uint8_t>& Bytes)
{
	const std::size_t Start = Bytes.size();
	StateWriter Writer{Bytes};
	Writer.Bits(StateMagic);
	Writer.Bits(NamesHash());
	Transfer(Writer);
	Writer.Bits(HashBytes(std::span(Bytes).subspan(Start)));
	Selector.ForgetPaths();
	for (Player& P : Players)
	{
		P.PathEpoch = 0;
		P.Travelled = 0;
	}
}

bool Director::Load(std::span<const std::uint8_t> Bytes)
{
	if (Bytes.size() < 20)
	{
		return false;
	}
	StateReader Tail{Bytes.last(8)};
	const std::span<const std::uint8_t> Body = Bytes.first(Bytes.size() - 8);
	StateReader Reader{Body};
	if (Tail.Bits<std::uint64_t>() != HashBytes(Body) || Reader.Bits<std::uint32_t>() != StateMagic ||
		Reader.Bits<std::uint64_t>() != NamesHash())
	{
		return false;
	}
	Director Restored = *this;
	Restored.Transfer(Reader);
	if (!Reader.bOk || !Reader.Bytes.empty() || !Restored.IsConsistent())
	{
		return false;
	}
	Restored.CountPlayers();
	Restored.Selector.ForgetPaths();
	Restored.NextEnemy = std::max(Restored.NextEnemy, NextEnemy);
	*this = std::move(Restored);
	return true;
}

bool Director::IsConsistent() const
{
	const RoundLedger& L = Ledger;
	if (std::min({L.Total, L.Owed, L.Pending, L.Alive, L.Killed, L.Refunded, L.Spawned, L.Recycled}) < 0 ||
		std::int64_t(L.Owed) + L.Pending + L.Alive + L.Killed + L.Refunded != L.Total ||
		std::int64_t(L.Alive) + L.Killed + L.Recycled != L.Spawned || L.Pending + L.Alive != int(Enemies.size()) ||
		Kinds.size() != Rules.Archetypes.size() || SpecialDue.size() != Rules.Specials.size() ||
		DropKindCounts.size() != Rules.Drops.Kinds.size() || Round < 0 || Round > MaxRound ||
		Special < -1 || Special >= int(SpecialDue.size()) || NextSpecial < -1 || NextSpecial >= int(SpecialDue.size()) ||
		L.Total > 1000000000 || std::min({DropMisses, DropsDue, DropsThisRound, LastSpecialRound, BudgetPoints, LetGo}) < 0 ||
		std::max({DropMisses, DropsDue, DropsThisRound, LetGo}) > 1000000000 || LastSpecialRound > MaxRound + 1 ||
		NextEnemy >> 62 || !std::isfinite(Share) || !(RoundShare >= 0 && RoundShare <= 1) || SpeedSpread < 0 || SpeedSpread >= 1 ||
		(Phase != RoundPhase::Active && Phase != RoundPhase::GameOver && !Enemies.empty()))
	{
		return false;
	}
	std::vector<int> Living(Kinds.size(), 0);
	int Pending = 0;
	for (std::size_t i = 0; i < Enemies.size(); ++i)
	{
		const Enemy& Foe = Enemies[i];
		if (Foe.Archetype < 0 || Foe.Archetype >= int(Kinds.size()) || Foe.Id >= NextEnemy ||
			(i > 0 && Enemies[i - 1].Id >= Foe.Id))
		{
			return false;
		}
		++Living[Foe.Archetype];
		Pending += Foe.bPending;
	}
	std::int64_t Owed = 0;
	for (std::size_t i = 0; i < Kinds.size(); ++i)
	{
		const KindState& Kind = Kinds[i];
		if (Kind.Reserved < 0 || Kind.Owed < Kind.Reserved || Kind.Living != Living[i] || Kind.Failures < 0)
		{
			return false;
		}
		Owed += Kind.Owed;
	}
	std::uint32_t Slots = 0;
	for (const Player& P : Players)
	{
		const bool bTakesPart = P.Condition != PlayerCondition::Absent && P.Condition != PlayerCondition::Spectating;
		if (bTakesPart != (P.Slot >= 0) || P.Slot >= MaxPlayers || (bTakesPart && (Slots >> P.Slot & 1)) ||
			P.Pace.Seconds < 0 || !IsShare(P.Pace.Harm) || !IsShare(P.Pace.Pressure) || !IsShare(P.Ammo))
		{
			return false;
		}
		Slots |= bTakesPart ? 1u << P.Slot : 0;
	}
	const int Specials = int(SpecialDue.size()), Drops = int(DropKindCounts.size());
	return Owed == L.Owed && Pending == L.Pending &&
		std::all_of(SpecialDue.begin(), SpecialDue.end(), [](int Due) { return Due >= 0 && Due <= 4 * MaxRound; }) &&
		std::all_of(DropBag.begin(), DropBag.end(), [=](int i) { return i >= 0 && i < Drops; }) &&
		std::all_of(Events.begin(), Events.end(), [&](const Event& E)
		{
			return E.Archetype >= (E.Type == EventType::SpawnEnemy ? 0 : -1) && E.Archetype < int(Kinds.size()) &&
				E.Index >= (E.Type == EventType::Drop ? 0 : -1) && E.Index < (E.Type == EventType::Drop ? Drops : Specials);
		});
}
}
