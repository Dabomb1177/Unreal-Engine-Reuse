#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

/** Crowd navigation, free of Unreal. Centimetres and seconds, Z up. */
namespace reuse::hordenav
{
inline constexpr std::int32_t NoIndex = -1;

struct Vec2
{
	float X = 0, Y = 0;

	Vec2 operator+(Vec2 B) const { return {X + B.X, Y + B.Y}; }
	Vec2 operator-(Vec2 B) const { return {X - B.X, Y - B.Y}; }
	Vec2 operator*(float S) const { return {X * S, Y * S}; }
	float Dot(Vec2 B) const { return X * B.X + Y * B.Y; }
	float Cross(Vec2 B) const { return X * B.Y - Y * B.X; }
	float LengthSq() const { return X * X + Y * Y; }
	float Length() const { return std::sqrt(LengthSq()); }
	Vec2 Left() const { return {-Y, X}; }
	/** Zero when this is too short to have a direction. */
	Vec2 Unit() const
	{
		const float L = Length();
		return L > 1e-4f ? Vec2{X / L, Y / L} : Vec2{};
	}
};

struct Vec3
{
	float X = 0, Y = 0, Z = 0;

	Vec2 Flat() const { return {X, Y}; }
	bool IsFinite() const { return std::isfinite(X) && std::isfinite(Y) && std::isfinite(Z); }
};

inline Vec3 Mix(Vec3 A, Vec3 B, float T)
{
	return {A.X + (B.X - A.X) * T, A.Y + (B.Y - A.Y) * T, A.Z + (B.Z - A.Z) * T};
}

/** Where along A-B, from 0 to 1, the point nearest to P lies. */
inline float NearestOnSegment(Vec2 P, Vec2 A, Vec2 B)
{
	const Vec2 D = B - A;
	const float L = D.LengthSq();
	return L > 1e-6f ? std::clamp((P - A).Dot(D) / L, 0.f, 1.f) : 0.f;
}

/** How an agent gets from one cell to the next. Everything after Stairs is a deliberate move, not a walk. */
enum class LinkKind : std::uint8_t
{
	Walk,
	Stairs,
	/** Walks straight across a gap in the walkable surface, such as one cut by a door. */
	Bridge,
	Drop,
	Vault,
	Window
};

using LinkKinds = std::uint8_t;
constexpr LinkKinds KindBit(LinkKind Kind) { return LinkKinds(1u << unsigned(Kind)); }
inline constexpr LinkKinds AllKinds = 0xFF;

/** A handle that stops working once its item is removed. Zero is never valid. */
using Id = std::uint32_t;

/** Items with handles that go stale safely. Iterate by slot. */
template <class T>
class Pool
{
public:
	Id Add(T Item)
	{
		std::int32_t Slot;
		if (Free.empty())
		{
			if (Items.size() >= 0xFFFF)
			{
				return 0;
			}
			Slot = std::int32_t(Items.size());
			Items.push_back(std::move(Item));
			Generation.push_back(1);
		}
		else
		{
			Slot = Free.back();
			Free.pop_back();
			Items[Slot] = std::move(Item);
			++Generation[Slot]; // Odd means in use.
		}
		++Used;
		return IdOf(Slot);
	}

	bool Remove(Id Handle)
	{
		const std::int32_t Slot = SlotOf(Handle);
		if (Slot == NoIndex)
		{
			return false;
		}
		Items[Slot] = T{};
		++Generation[Slot];
		Free.push_back(Slot);
		--Used;
		return true;
	}

	std::int32_t SlotOf(Id Handle) const
	{
		const std::uint32_t Slot = Handle & 0xFFFF;
		return Slot < Items.size() && InUse(std::int32_t(Slot)) && Generation[Slot] == Handle >> 16
			? std::int32_t(Slot) : NoIndex;
	}

	T* Find(Id Handle)
	{
		const std::int32_t Slot = SlotOf(Handle);
		return Slot == NoIndex ? nullptr : &Items[Slot];
	}
	const T* Find(Id Handle) const { return const_cast<Pool*>(this)->Find(Handle); }

	bool InUse(std::int32_t Slot) const { return Generation[Slot] & 1; }
	Id IdOf(std::int32_t Slot) const { return Id(Generation[Slot]) << 16 | Id(Slot); }
	std::int32_t SlotCount() const { return std::int32_t(Items.size()); }
	std::int32_t Num() const { return Used; }
	T& operator[](std::int32_t Slot) { return Items[Slot]; }
	const T& operator[](std::int32_t Slot) const { return Items[Slot]; }

private:
	std::vector<T> Items;
	std::vector<std::uint16_t> Generation;
	std::vector<std::int32_t> Free;
	std::int32_t Used = 0;
};

/** Buckets over a rectangle. Positions outside it count as being in the nearest bucket. */
class BucketGrid
{
public:
	void Init(Vec2 Min, Vec2 Max, float WantedSize);

	std::int32_t Column(float X) const { return Clip((X - Low.X) * Inverse, Columns); }
	std::int32_t Row(float Y) const { return Clip((Y - Low.Y) * Inverse, Rows); }
	std::int32_t Index(std::int32_t C, std::int32_t R) const { return R * Columns + C; }
	std::int32_t Num() const { return Columns * Rows; }
	float BucketSize() const { return Size; }
	std::int32_t ColumnCount() const { return Columns; }
	std::int32_t RowCount() const { return Rows; }

private:
	static std::int32_t Clip(float V, std::int32_t Count)
	{
		return V > 0 ? std::int32_t(std::min(V, float(Count - 1))) : 0; // Also turns NaN into 0.
	}

	Vec2 Low;
	float Size = 1, Inverse = 1;
	std::int32_t Columns = 1, Rows = 1;
};
}
