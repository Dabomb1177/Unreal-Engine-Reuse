#pragma once

#include "Core/CrowdDefaults.h"
#include "Core/CrowdManager.h"
#include "Random.h"

#include <algorithm>
#include <vector>

/** A game with a crowd, with real costs that the manager does not know, played frame by frame. */
struct Sim
{
	struct Body
	{
		reuse::crowdbudget::CharacterId Id;
		reuse::crowdbudget::CharacterInput Input;
		double Speed = 0;
		double StopAt = 0; // only a few fit around a player
	};

	Random R;
	reuse::crowdbudget::CrowdConfig Config;
	reuse::crowdbudget::CrowdManager Manager;
	std::vector<Body> Crowd;
	std::vector<reuse::crowdbudget::Viewer> Players;
	double Arena = 6000; // cm from the middle to a wall
	double RealCost[reuse::crowdbudget::MaxChannels]; // real over configured cost
	double Noise = 0.3;
	double BaseMs = 0;  // everything else in the frame
	double Frame = 1 / 60.0;
	double Time = 0;
	double TotalMs = 0; // of the last frame
	double SharedMs = 0;
	double MustMs[reuse::crowdbudget::MaxChannels] = {};

	Sim(std::uint64_t Seed, const reuse::crowdbudget::CrowdConfig& InConfig, int PlayerCount)
		: R(Seed), Config(InConfig), Manager(InConfig)
	{
		std::fill_n(RealCost, reuse::crowdbudget::MaxChannels, 1.0);
		for (int P = 0; P < PlayerCount; ++P)
		{
			reuse::crowdbudget::Viewer Each;
			Each.Id = static_cast<std::uint32_t>(P + 100);
			Each.Body = Each.Eye = {R.Range(-Arena, Arena) / 2, R.Range(-Arena, Arena) / 2, 90};
			Players.push_back(Each);
		}
	}

	static reuse::crowdbudget::CrowdConfig ServerConfig()
	{
		using namespace reuse::crowdbudget;
		CrowdConfig Out;
		Out.ChannelCount = 3;
		Out.Channels[0] = DefaultChannel(Standard::Ai);
		Out.Channels[1] = DefaultChannel(Standard::Movement);
		Out.Channels[2] = DefaultChannel(Standard::Network);
		return Out;
	}

	static reuse::crowdbudget::CrowdConfig ClientConfig()
	{
		using namespace reuse::crowdbudget;
		CrowdConfig Out;
		Out.ChannelCount = 2;
		Out.Channels[0] = DefaultChannel(Standard::Animation);
		Out.Channels[1] = DefaultChannel(Standard::Cosmetic);
		return Out;
	}

	void SetCount(int Count)
	{
		while (static_cast<int>(Crowd.size()) > Count)
		{
			Manager.Remove(Crowd.back().Id);
			Crowd.pop_back();
		}
		while (static_cast<int>(Crowd.size()) < Count)
		{
			Body Each;
			Each.Input.Position = {R.Range(-Arena, Arena), R.Range(-Arena, Arena), 90};
			Each.Speed = R.Range(80, 450);
			Each.StopAt = R.Range(120, 1500);
			Each.Id = Manager.Add(Each.Input);
			Crowd.push_back(Each);
		}
	}

	double Cost(int Channel, int Level)
	{
		const reuse::crowdbudget::ChannelConfig& C = Config.Channels[Channel];
		return C.UpdateMs * C.Levels[Level].Cost * RealCost[Channel] * std::exp(Noise * R.Normal() - Noise * Noise / 2);
	}

	/** Zombies run to the nearest player, stop in reach and hit; players wander and look around. */
	void Move()
	{
		for (std::size_t P = 0; P < Players.size(); ++P)
		{
			reuse::crowdbudget::Viewer& Each = Players[P];
			const double Walk = Time * 0.3 + double(P) * 2;
			// Mostly looks one way, and turns by a quarter within half a second now and then.
			const double Turns = Time / 4 + double(P) * 0.3;
			const double Look = 1.6 * (std::floor(Turns) + std::min(1.0, 8 * (Turns - std::floor(Turns)))) + 0.2 * std::sin(Time);
			Each.Velocity = {300 * std::cos(Walk), 300 * std::sin(Walk), 0};
			Each.Body.X += Each.Velocity.X * Frame;
			Each.Body.Y += Each.Velocity.Y * Frame;
			Each.Eye = {Each.Body.X, Each.Body.Y, 150};
			Each.Forward = {std::cos(Look), std::sin(Look), 0};
		}
		for (Body& Each : Crowd)
		{
			double Nearest = 1e18, DX = 0, DY = 0;
			for (const reuse::crowdbudget::Viewer& P : Players)
			{
				const double X = P.Body.X - Each.Input.Position.X, Y = P.Body.Y - Each.Input.Position.Y;
				if (X * X + Y * Y < Nearest)
				{
					Nearest = X * X + Y * Y;
					DX = X;
					DY = Y;
				}
			}
			const double Distance = std::sqrt(Nearest);
			Each.Input.InCombat = Distance < 180;
			const double Speed = Distance < Each.StopAt || Distance > 1e8 ? 0 : Each.Speed / Distance;
			Each.Input.Velocity = {DX * Speed, DY * Speed, 0};
			Each.Input.Position.X += DX * Speed * Frame;
			Each.Input.Position.Y += DY * Speed * Frame;
			if (Distance < 180 && R.Chance(0.3 * Frame)) // killed, and another one spawns
			{
				Manager.Remove(Each.Id);
				Each.Input.Position = {R.Range(-Arena, Arena), R.Range(-Arena, Arena), 90};
				Each.Id = Manager.Add(Each.Input);
			}
		}
	}

	void Step()
	{
		using namespace reuse::crowdbudget;
		Time += Frame;
		Move();
		for (Body& Each : Crowd)
		{
			Manager.Update(Each.Id, Each.Input);
		}
		Manager.SetViewers(Players);
		Manager.Tick(Frame);
		TotalMs = BaseMs;
		SharedMs = 0;
		for (int C = 0; C < Config.ChannelCount; ++C)
		{
			MustMs[C] = 0;
			for (const Run& Each : Manager.Runs(C))
			{
				if (Manager.MayRun(C, Each))
				{
					const double Ms = Cost(C, Each.Level);
					Manager.Ran(C, Each, Ms);
					TotalMs += Ms;
					MustMs[C] += Each.Must ? Ms : 0;
				}
			}
			if (Config.Channels[C].Kind == Work::Shared)
			{
				for (const Body& Each : Crowd)
				{
					const Decision D = Manager.Decide(Each.Id, C);
					SharedMs += D.Update ? Cost(C, D.Level)
						: Config.Channels[C].Levels[D.Level].IdleCost * Config.Channels[C].UpdateMs * RealCost[C];
				}
			}
		}
		const double Rest = BaseMs * (1 + 0.03 * R.Normal()) + SharedMs;
		TotalMs += SharedMs;
		Manager.EndFrame(Rest);
	}

	void Play(double Seconds)
	{
		for (int F = static_cast<int>(Seconds / Frame + 0.5); F > 0; --F)
		{
			Step();
		}
	}
};
