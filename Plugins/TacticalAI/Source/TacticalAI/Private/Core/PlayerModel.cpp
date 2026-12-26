#include "Core/PlayerModel.h"

#include <algorithm>

namespace reuse::tacticalai
{
namespace
{
constexpr std::size_t MaxPassages = 16;

/** Maps Low..High to -1..1. */
double Centered(double Value, double Low, double High) { return Bound((Value - Low) / (High - Low), 0.0, 1.0) * 2.0 - 1.0; }
}

void PlayerModel::Watch(const Vec3& Position, const Vec3& Velocity, double Distance_, const Vec3& Closest, double Elapsed)
{
	Elapsed = Bound(Elapsed, 0.0, 1.0);
	if (!IsUsable(Position) || !IsUsable(Velocity) || !IsUsable(Closest) || Elapsed <= 0.0)
	{
		return;
	}
	if (Distance(Position, Anchor) > 350.0)
	{
		Anchor = Position;
		AtAnchor = 0.0;
	}
	AtAnchor += Elapsed;
	Watched += Elapsed;
	Still += AtAnchor > 4.0 ? Elapsed : 0.0;
	Closing += Dot(FlatDirection(Closest - Position), Velocity) > 150.0 ? Elapsed : 0.0;
	RangeSum += Bound(Distance_, 0.0, 10000.0) * Elapsed;
}

void PlayerModel::TakeHit(bool bFromSide)
{
	Hits += 1.0;
	SideHits += bFromSide ? 1.0 : 0.0;
}

void PlayerModel::UsePassage(NodeId Choke)
{
	auto Found = std::find_if(Passages.begin(), Passages.end(), [&](const Passage& Each) { return Each.Choke == Choke; });
	if (Found == Passages.end())
	{
		if (Passages.size() >= MaxPassages)
		{
			Passages.erase(std::min_element(Passages.begin(), Passages.end(),
				[](const Passage& A, const Passage& B) { return A.Count < B.Count; }));
		}
		Passages.push_back({Choke, 0.0});
		Found = Passages.end() - 1;
	}
	Found->Count += 1.0;
}

void PlayerModel::Update(double Elapsed, const AdaptationSettings& Settings)
{
	Elapsed = Bound(Elapsed, 0.0, 10.0);
	const double Fade = std::exp2(-Elapsed / std::max(1.0, Settings.HalfLife));
	for (double* Each : {&Watched, &Still, &Closing, &RangeSum, &Hits, &SideHits})
	{
		*Each *= Fade;
	}
	for (Passage& Each : Passages)
	{
		Each.Count *= Fade;
	}
	const double Most = Settings.bEnabled ? Bound01(Settings.Strength) : 0.0;
	const double Trust = Most * Watched / (Watched + std::max(1.0, Settings.SecondsToLearn));
	const double HitTrust = Most * Hits / (Hits + 12.0);
	const double Seconds = std::max(1.0e-6, Watched);
	const Leaning Wanted{
		Trust * Centered(Still / Seconds, 0.1, 0.7),
		Trust * Centered(Closing / Seconds, 0.05, 0.4),
		HitTrust * Centered(SideHits / std::max(1.0e-6, Hits), 0.1, 0.5),
		Trust * Centered(RangeSum / Seconds, 600.0, 2400.0)};
	const double Step = Bound(Settings.ChangePerSecond, 0.0, 1.0) * Elapsed;
	const auto Approach = [&](double& Value, double Goal)
	{ Value = Settings.bEnabled ? Value + Bound(Goal - Value, -Step, Step) : 0.0; };
	Approach(Current.Camping, Wanted.Camping);
	Approach(Current.Rushing, Wanted.Rushing);
	Approach(Current.Flanking, Wanted.Flanking);
	Approach(Current.Range, Wanted.Range);
}

NodeId PlayerModel::FavouritePassage(double Share) const
{
	double Total = 0.0;
	const Passage* Most = nullptr;
	for (const Passage& Each : Passages)
	{
		Total += Each.Count;
		Most = !Most || Each.Count > Most->Count ? &Each : Most;
	}
	return Total >= 3.0 && Most->Count >= Share * Total ? Most->Choke : NoId;
}
}
