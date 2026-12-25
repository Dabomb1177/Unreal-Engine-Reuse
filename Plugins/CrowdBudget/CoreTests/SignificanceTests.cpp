#include "Core/CrowdManager.h"
#include "Core/CrowdDefaults.h"
#include "Random.h"
#include "coretest.h"

#include <algorithm>

using namespace reuse::crowdbudget;

namespace
{
constexpr float Frame = 1 / 60.f;

CharacterInput At(double X, double Y, double VX = 0, double VY = 0)
{
	CharacterInput Out;
	Out.Position = {X, Y, 0};
	Out.Velocity = {VX, VY, 0};
	return Out;
}

/** From the origin along X, 90 degrees wide. */
Significance Once(const CharacterInput& Character, Sight Memory = {}, const Viewer& View = {}, const Vec3& Previous = {1, 0, 0})
{
	return PreparedViewer({}, View, Previous, Frame).Judge(Character, Memory);
}
}

TEST(WhatPlayersNoticeCountsMore)
{
	float Before = 2;
	for (double X = 500; X < 20000; X *= 1.5)
	{
		const Significance Now = Once(At(X, X / 4));
		EXPECT(Now.Visual < Before); // smaller on the screen
		EXPECT(Once(At(X, X / 4)).Gameplay >= Once(At(X * 1.5, X / 4)).Gameplay);
		EXPECT(Now.Visual > 2 * Once(At(-X, X / 4)).Visual); // behind the player
		Before = Now.Visual;
	}
	EXPECT(Once(At(4000, 0)).Visual > 1.3f * Once(At(4000, 900)).Visual); // in the crosshair
	EXPECT(Once(At(1000, 400, 0, 600)).Visual > 1.1f * Once(At(1000, 400, 600, 240)).Visual); // runs across, not away
	EXPECT(Once(At(2500, 500, -500)).Gameplay > 1.2f * Once(At(2500, 500, 500)).Gameplay); // runs at the player
	EXPECT(Once(At(200, 0)).InMelee && !Once(At(400, 0)).InMelee);
	CharacterInput Giant = At(400, 0);
	Giant.Radius = 250; // it reaches the player from there
	EXPECT(Once(Giant).InMelee);
	CharacterInput Zoomed = At(6000, 1000);
	Viewer Scope;
	Scope.TanHalfFov = 0.2;
	EXPECT(Once(Zoomed, {}, Scope).Visual > 1.5f * Once(Zoomed).Visual);
}

TEST(CharactersAreReadyBeforeTheyAppear)
{
	const float Behind = Once(At(1000, 1300)).Visual;
	EXPECT(Once(At(1000, 1300, 0, -1500)).Visual > 1.5f * Behind); // about to run into view
	EXPECT(Once(At(1000, 1300), {}, {}, {0.99, -0.14, 0}).Visual > 1.5f * Behind); // the view turns quickly
}

TEST(UnseenCharactersFadeAndBlockedOnesCountAsUnseen)
{
	const PreparedViewer View({}, {}, {1, 0, 0}, Frame);
	Sight Memory;
	const float Seen = View.Judge(At(1500, 300), Memory).Visual;
	EXPECT_EQ(Memory.SinceSeen, 0.f);
	Memory.Occluded = true;
	Memory.SinceTested = 0;
	float Before = Seen;
	for (int F = 0; F < 100; ++F)
	{
		const float Now = View.Judge(At(1500, 300), Memory).Visual;
		EXPECT(Now <= Before + 1e-6f);
		EXPECT(F > 0 || Now > 0.9f * Seen); // not at once
		Before = Now;
	}
	EXPECT(Before < 0.5f * Seen);
	Memory.SinceTested = 5; // an answer that old says nothing
	EXPECT_NEAR(View.Judge(At(1500, 300), Memory).Visual, Seen, 1e-6);

	CharacterInput Hidden = At(1500, 300);
	Hidden.OnLocalScreen = Rendered::No;
	EXPECT(Once(Hidden).Visual < 0.2f * Seen);
}

TEST(MorePlayersNeverMakeSomeoneLessImportant)
{
	Random R(1);
	for (int Round = 0; Round < 2000; ++Round)
	{
		const CharacterInput Who = At(R.Range(-5000, 5000), R.Range(-5000, 5000), R.Range(-600, 600), R.Range(-600, 600));
		Significance All;
		for (int P = 0; P < 4; ++P)
		{
			Viewer View;
			View.Eye = View.Body = {R.Range(-5000, 5000), R.Range(-5000, 5000), 0};
			View.Forward = {R.Range(-1, 1), R.Range(-1, 1), 0.01};
			View.Local = P == 0;
			const Significance One = Once(Who, {}, View);
			const Significance Before = All;
			All.Add(One);
			EXPECT(All.Visual >= std::max(Before.Visual, One.Visual) - 1e-6f && All.Visual <= 1);
			EXPECT(All.Gameplay >= std::max(Before.Gameplay, One.Gameplay) - 1e-6f && All.Gameplay <= 1);
			EXPECT(One.LocalVisual == (View.Local ? One.Visual : 0));
		}
	}
}

TEST(EveryPairGetsItsSightTested)
{
	CrowdConfig Config;
	Config.ChannelCount = 1;
	Config.Channels[0] = DefaultChannel(Standard::Movement);
	CrowdManager Manager(Config);
	std::vector<CharacterId> Crowd;
	for (int I = 0; I < 50; ++I)
	{
		Crowd.push_back(Manager.Add(At(3000 + 10 * I, 20 * I)));
	}
	std::vector<Viewer> Views(3);
	for (std::uint32_t V = 0; V < 3; ++V)
	{
		Views[V].Id = V + 7;
		Views[V].Local = V == 2;
	}
	Views[1].Forward = {-1, 0, 0}; // sees nobody, so there is nothing to test
	std::vector<int> Tested(50 * 3);
	const auto Play = [&](int Frames) {
		for (int F = 0; F < Frames; ++F)
		{
			Manager.SetViewers(Views);
			Manager.Tick(Frame);
			SightTest Tests[8];
			for (int T = Manager.PickSightTests(Tests) - 1; T >= 0; --T)
			{
				++Tested[Tests[T].Who.Slot * 3 + Tests[T].Viewer - 7];
				Manager.SetOccluded(Tests[T], Tests[T].Who.Slot < 25);
			}
		}
	};
	Play(120);
	for (std::size_t I = 0; I < 50; ++I)
	{
		EXPECT(Tested[I * 3] >= 5 && Tested[I * 3 + 1] == 0 && Tested[I * 3 + 2] >= 5);
	}
	EXPECT(Manager.SignificanceOf(Crowd[24]).Visual < 0.7f * Manager.SignificanceOf(Crowd[25]).Visual);

	// What a player has seen belongs to the player, not to a place in the list.
	std::rotate(Views.begin(), Views.begin() + 1, Views.end());
	const float Before = Manager.SignificanceOf(Crowd[0]).Visual;
	Manager.SetViewers(Views);
	Manager.Tick(Frame);
	EXPECT_NEAR(Manager.SignificanceOf(Crowd[0]).Visual, Before, 0.02);
	for (std::uint32_t V = 0; V < 9; ++V)
	{
		Viewer Away;
		Away.Id = 100 + V;
		Away.Eye = Away.Body = {-1e6, 0, 0};
		Away.Forward = {-1, 0, 0};
		Views.push_back(Away);
	}
	Manager.SetViewers(Views);
	Manager.Tick(Frame);
	EXPECT(Manager.SignificanceOf(Crowd[24]).Visual < 0.7f * Manager.SignificanceOf(Crowd[25]).Visual);
}
