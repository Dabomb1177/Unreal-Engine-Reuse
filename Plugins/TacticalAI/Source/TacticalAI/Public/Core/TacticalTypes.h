#pragma once

#include <cmath>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

/** Decisions for squads of enemies. Free of Unreal; the caller supplies time, seeds and line traces. */
namespace reuse::tacticalai
{
using AgentId = std::int32_t;
using EnemyId = std::int32_t;
using NodeId = std::int32_t;
inline constexpr std::int32_t NoId = -1;
inline constexpr double Never = -1.0e9;
inline constexpr double Infinite = std::numeric_limits<double>::infinity();

struct Vec3
{
	double X = 0.0;
	double Y = 0.0;
	double Z = 0.0;

	friend Vec3 operator+(const Vec3& A, const Vec3& B) { return {A.X + B.X, A.Y + B.Y, A.Z + B.Z}; }
	friend Vec3 operator-(const Vec3& A, const Vec3& B) { return {A.X - B.X, A.Y - B.Y, A.Z - B.Z}; }
	friend Vec3 operator*(const Vec3& A, double S) { return {A.X * S, A.Y * S, A.Z * S}; }
	friend bool operator==(const Vec3&, const Vec3&) = default;
};

inline double Dot(const Vec3& A, const Vec3& B) { return A.X * B.X + A.Y * B.Y + A.Z * B.Z; }
inline double Length(const Vec3& A) { return std::sqrt(Dot(A, A)); }
inline double Distance(const Vec3& A, const Vec3& B) { return Length(A - B); }
inline Vec3 Flat(const Vec3& A) { return {A.X, A.Y, 0.0}; }
inline Vec3 Raised(const Vec3& A, double Height) { return {A.X, A.Y, A.Z + Height}; }

/** Positions beyond 10,000 km are treated as broken input too: they would overflow grid coordinates. */
inline bool IsUsable(const Vec3& A)
{
	return std::fabs(A.X) < 1.0e9 && std::fabs(A.Y) < 1.0e9 && std::fabs(A.Z) < 1.0e9; // false for NaN
}

/** The horizontal direction of A, or zero when A has none. */
inline Vec3 FlatDirection(const Vec3& A)
{
	const double Size = std::sqrt(A.X * A.X + A.Y * A.Y);
	return Size > 1.0e-6 ? Vec3{A.X / Size, A.Y / Size, 0.0} : Vec3{};
}

inline double CrossZ(const Vec3& A, const Vec3& B) { return A.X * B.Y - A.Y * B.X; }

/** Clamp that turns NaN into Low. */
inline double Bound(double Value, double Low, double High) { return Value > Low ? (Value < High ? Value : High) : Low; }
inline double Bound01(double Value) { return Bound(Value, 0.0, 1.0); }

/** SplitMix64: small, seeded, and the same on every platform. */
class Random
{
public:
	explicit Random(std::uint64_t Seed = 1) : State(Seed) {}

	std::uint64_t Next()
	{
		std::uint64_t Z = (State += 0x9E3779B97F4A7C15ull);
		Z = (Z ^ (Z >> 30)) * 0xBF58476D1CE4E5B9ull;
		Z = (Z ^ (Z >> 27)) * 0x94D049BB133111EBull;
		return Z ^ (Z >> 31);
	}
	double Unit() { return double(Next() >> 11) * 0x1.0p-53; }
	double Range(double Low, double High) { return Low + (High - Low) * Unit(); }
	int Below(int Count) { return Count > 0 ? int(Next() % std::uint64_t(Count)) : 0; }

private:
	std::uint64_t State;
};

/** What the caller must answer about the world. */
class WorldQuery
{
public:
	/** True when nothing that blocks sight lies between the two points. */
	virtual bool IsClear(const Vec3& From, const Vec3& To) = 0;

protected:
	~WorldQuery() = default;
};

/** Counts line traces so that no step can cost more than its budget. */
class Tracer
{
public:
	Tracer(WorldQuery& InWorld, int InBudget) : World(&InWorld), Left(InBudget) {}

	bool HasBudget() const { return Left > 0; }
	int Used() const { return Count; }
	bool IsClear(const Vec3& From, const Vec3& To)
	{
		--Left;
		++Count;
		return World->IsClear(From, To);
	}
	void Limit(int Budget) { Left = Budget < Left ? Budget : Left; }

private:
	WorldQuery* World;
	int Left;
	int Count = 0;
};

/** Stable storage whose ids go stale instead of pointing at whatever reused the slot. */
template <class T>
class Pool
{
public:
	static constexpr int SlotBits = 20;
	static int SlotOf(std::int32_t Id) { return Id & ((1 << SlotBits) - 1); }

	std::int32_t Add(T Value)
	{
		int Slot;
		if (Free.empty())
		{
			if (Items.size() >= (1u << SlotBits))
			{
				return NoId;
			}
			Slot = int(Items.size());
			Items.emplace_back();
		}
		else
		{
			Slot = Free.back();
			Free.pop_back();
		}
		Items[Slot].Value = std::move(Value);
		Items[Slot].bUsed = true;
		++Count;
		return IdAt(Slot);
	}

	bool Remove(std::int32_t Id)
	{
		if (!Get(Id))
		{
			return false;
		}
		const int Slot = SlotOf(Id);
		Items[Slot].bUsed = false;
		Items[Slot].Generation = (Items[Slot].Generation + 1) & 0x7FF;
		Items[Slot].Value = T();
		Free.push_back(Slot);
		--Count;
		return true;
	}

	const T* Get(std::int32_t Id) const
	{
		const std::size_t Slot = std::size_t(SlotOf(Id));
		return Id >= 0 && Slot < Items.size() && Items[Slot].bUsed && Items[Slot].Generation == (Id >> SlotBits)
			? &Items[Slot].Value : nullptr;
	}
	T* Get(std::int32_t Id) { return const_cast<T*>(std::as_const(*this).Get(Id)); }

	/** Slots run from 0 to Slots() - 1; unused ones give null. */
	int Slots() const { return int(Items.size()); }
	int Num() const { return Count; }
	const T* At(int Slot) const { return Items[Slot].bUsed ? &Items[Slot].Value : nullptr; }
	T* At(int Slot) { return Items[Slot].bUsed ? &Items[Slot].Value : nullptr; }
	std::int32_t IdAt(int Slot) const { return Slot | (Items[Slot].Generation << SlotBits); }

private:
	struct Item
	{
		T Value{};
		int Generation = 0;
		bool bUsed = false;
	};
	std::vector<Item> Items;
	std::vector<int> Free;
	int Count = 0;
};

/** A value per slot that clears in constant time. */
template <class T>
class MarkSet
{
public:
	void Begin(int Slots)
	{
		if (Stamp.size() < std::size_t(Slots))
		{
			Stamp.resize(std::size_t(Slots), 0);
			Values.resize(std::size_t(Slots));
		}
		if (++Now == 0)
		{
			Stamp.assign(Stamp.size(), 0);
			Now = 1;
		}
	}
	bool Has(int Slot) const { return Stamp[Slot] == Now; }
	void Set(int Slot, const T& Value)
	{
		Stamp[Slot] = Now;
		Values[Slot] = Value;
	}
	T& operator[](int Slot) { return Values[Slot]; }

private:
	std::vector<std::uint32_t> Stamp;
	std::vector<T> Values;
	std::uint32_t Now = 0;
};
}
