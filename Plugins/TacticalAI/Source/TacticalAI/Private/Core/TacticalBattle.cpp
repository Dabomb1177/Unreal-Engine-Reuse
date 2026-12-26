#include "Core/TacticalBattle.h"

namespace reuse::tacticalai
{
namespace
{
constexpr std::size_t LogSize = 4096;
constexpr int TracesPerLook = 3;
constexpr std::size_t MaxDeparted = 32;
constexpr double WallsDampen = 1.8;      // sound through a wall seems this much farther away
constexpr double NewsWorthRepeating = 1.5; // seconds by which news must be newer to be told again
constexpr double LongestDetour = 12.0;   // seconds flankers get to reach their positions before the others attack without them
constexpr double LongestWait = 2.0;      // seconds the first flanker in position waits for the last
constexpr double LongestStagger = 4.0;   // seconds one flanker sets off after another so that they arrive together

double Share(double Value, double Fallback) { return Value == Value ? Bound01(Value) : Fallback; }

AgentInput Clean(AgentInput Input)
{
	Input.Facing = IsUsable(Input.Facing) ? FlatDirection(Input.Facing) : Vec3{};
	Input.Facing = Input.Facing == Vec3{} ? Vec3{1.0, 0.0, 0.0} : Input.Facing;
	Input.EyeHeight = Input.EyeHeight == Input.EyeHeight ? Bound(Input.EyeHeight, 10.0, 1000.0) : AgentInput().EyeHeight;
	Input.Health = Share(Input.Health, 1.0);
	Input.Ammo = Share(Input.Ammo, 1.0);
	return Input;
}
}

const char* NameOf(CalloutKind Value)
{
	constexpr const char* Names[] = {"Contact", "LostTarget", "TargetDown", "FlankingLeft", "FlankingRight", "InPosition", "Go", "Suppressing",
		"HoldingPosition", "FallingBack", "ManDown", "Reloading", "Throwing", "Rescuing", "NewLeader"};
	static_assert(std::size(Names) == std::size_t(CalloutKind::Count));
	return Value < CalloutKind::Count ? Names[std::size_t(Value)] : "?";
}

Battle::Battle(const BattleSettings& InSettings)
	: Settings(InSettings), Terrain(InSettings.Map), Rights(InSettings.Tokens), Dice(InSettings.Seed)
{
	Settings.ThinkEvery = Bound(Settings.ThinkEvery, 0.02, 5.0);
	Settings.MaxThinksPerStep = std::max(1, Settings.MaxThinksPerStep);
	Settings.SightTraces = std::max(TracesPerLook, Settings.SightTraces);
	Settings.MapTraces = std::max(8, Settings.MapTraces);
	Settings.NodesPerStep = std::max(100, Settings.NodesPerStep);
	Settings.Knowledge.MaxCells = std::clamp(Settings.Knowledge.MaxCells, 1, 5000);
	Log.reserve(LogSize);
}

int Battle::AddArchetype(const Archetype& NewKind)
{
	Kinds.push_back(NewKind);
	KindWorks.push_back(NewKind.Rules.Problems().empty());
	return int(Kinds.size()) - 1;
}

AgentId Battle::AddAgent(int KindIndex, int SquadId, const AgentInput& Input)
{
	if (KindIndex < 0 || KindIndex >= int(Kinds.size()) || !IsUsable(Input.Position))
	{
		return NoId;
	}
	Agent Added;
	Added.Kind = KindIndex;
	Added.Squad = Settings.bCoordinate && SquadId >= 0 ? SquadId : NoId;
	Added.Input = Clean(Input);
	Added.Tallest = Added.Input.EyeHeight;
	Added.ActionBlocked.assign(Kinds[std::size_t(KindIndex)].Rules.Actions.size(), Never);
	Added.GoalRested.assign(Kinds[std::size_t(KindIndex)].Rules.Goals.size(), Never);
	// Spread first decisions over the interval so that agents spawned together do not think together forever.
	Added.NextThink = Time + Settings.ThinkEvery * Dice.Unit();
	Added.NextHint = Time + Dice.Unit();
	if (Added.Squad != NoId && !SquadOf(Added))
	{
		Squad Group;
		Group.Id = Added.Squad;
		Squads.push_back(Group);
	}
	return Agents.Add(std::move(Added));
}

bool Battle::RemoveAgent(AgentId Who, bool bDied)
{
	const Agent* Gone = Agents.Get(Who);
	if (!Gone)
	{
		return false;
	}
	if (Squad* Group = SquadOf(*Gone); Group && bDied)
	{
		++Group->Losses;
		Group->NextPlan = std::min(Group->NextPlan, Time + 0.5);
		const bool bLed = Group->Leader == Who;
		AgentId Caller = NoId;
		double Closest = Infinite;
		for (int Slot = 0; Slot < Agents.Slots(); ++Slot)
		{
			Agent* Other = Agents.At(Slot);
			const double Away = Other ? Distance(Other->Input.Position, Gone->Input.Position) : Infinite;
			if (Other && Other != Gone && Other->Squad == Gone->Squad && (Away < 3000.0 || CanHear(*Other, *Gone)))
			{
				Other->Morale = Bound01(Other->Morale - (bLed ? 0.4 : 0.25) * (1.0 - 0.7 * Bound01(TypeOf(*Other).Bravery)));
				Caller = Away < Closest ? Agents.IdAt(Slot) : Caller;
				Closest = std::min(Closest, Away);
			}
		}
		if (Caller != NoId)
		{
			SayAloud(CalloutKind::ManDown, Caller, NoId);
		}
	}
	Rights.Release(Who);
	return Agents.Remove(Who);
}

bool Battle::SetAgent(AgentId Who, const AgentInput& Input)
{
	Agent* Me = Agents.Get(Who);
	if (!Me || !IsUsable(Input.Position))
	{
		return false;
	}
	Me->Input = Clean(Input);
	Me->Tallest = std::max(Me->Tallest, Me->Input.EyeHeight);
	return true;
}

Battle::Enemy* Battle::FindEnemy(EnemyId Id)
{
	const auto Found = std::find_if(Enemies.begin(), Enemies.end(), [&](const Enemy& Each) { return Each.Id == Id; });
	return Id >= 0 && Found != Enemies.end() ? &*Found : nullptr;
}

const PlayerModel* Battle::ModelOf(EnemyId Foe) const
{
	const Enemy* Found = const_cast<Battle*>(this)->FindEnemy(Foe);
	return Found ? &Found->Habits : nullptr;
}

bool Battle::SetEnemy(EnemyId Foe, const EnemyInput& Input)
{
	if (Foe < 0 || !IsUsable(Input.Position))
	{
		return false;
	}
	Enemy* Known = FindEnemy(Foe);
	if (!Known)
	{
		const auto Free = std::find_if(Enemies.begin(), Enemies.end(), [](const Enemy& Each) { return Each.Id == NoId; });
		Known = Free != Enemies.end() ? &*Free : &Enemies.emplace_back();
		*Known = Enemy();
		Known->Id = Foe;
		const auto Before = std::find_if(Departed.begin(), Departed.end(), [&](const auto& Each) { return Each.first == Foe; });
		if (Before != Departed.end())
		{
			Known->Habits = Before->second;
			Departed.erase(Before);
		}
	}
	Known->Truth = Input;
	Known->Truth.Velocity = IsUsable(Input.Velocity) ? Input.Velocity : Vec3{};
	Known->Truth.Height = Bound(Input.Height, 20.0, 1000.0);
	return true;
}

bool Battle::RemoveEnemy(EnemyId Foe, bool bDied)
{
	Enemy* Gone = FindEnemy(Foe);
	if (!Gone)
	{
		return false;
	}
	for (int Slot = 0; Slot < Agents.Slots(); ++Slot)
	{
		Agent* Witness = Agents.At(Slot);
		const Belief* Known = Witness ? Witness->Mind.Find(Foe) : nullptr;
		if (Known && (!bDied || Known->bVisible))
		{
			Witness->Mind.Forget(Foe); // someone who left the game is forgotten by all; a death has to be seen or told
			Witness->Morale = bDied ? Bound01(Witness->Morale + 0.25) : Witness->Morale;
			if (bDied)
			{
				CountKill(*Witness, Agents.IdAt(Slot));
				Message News;
				News.Kind = MessageKind::EnemyDown;
				News.News.Enemy = Foe;
				News.News.Time = Time;
				Speak(Agents.IdAt(Slot), News, CalloutKind::TargetDown, true);
			}
		}
	}
	const std::size_t EnemySlot = std::size_t(Gone - Enemies.data());
	for (int Slot = 0; Slot < Agents.Slots(); ++Slot)
	{
		if (Agent* Me = Agents.At(Slot); Me && EnemySlot < Me->Meters.size())
		{
			Me->Meters[EnemySlot] = {};
		}
	}
	if (Departed.size() >= MaxDeparted)
	{
		Departed.erase(Departed.begin());
	}
	Departed.push_back({Foe, Gone->Habits});
	*Gone = Enemy();
	return true;
}

// ---------------------------------------------------------------- senses

/** A random place within walking distance Error, so that a mistake never points behind a wall or into a closed room. */
Vec3 Battle::Blur(const Vec3& Position, double Error)
{
	Vec3 Result = Position;
	int Count = 0;
	Terrain.Flood(Terrain.Nearest(Position, 4.0 * Terrain.GetSettings().Spacing), Error,
		[](int, const MapLink& Way) { return Way.Length; }, [&](int Slot, double)
	{
		Result = Dice.Below(++Count) == 0 ? Terrain.All().At(Slot)->Position : Result;
		return Count >= 500;
	});
	return Result;
}

void Battle::ReportNoise(EnemyId Foe, const Vec3& Position, double Radius)
{
	Enemy* Maker = FindEnemy(Foe);
	Radius = Bound(Radius, 0.0, 20000.0);
	if (!Maker || !IsUsable(Position) || Radius <= 0.0)
	{
		return;
	}
	const bool bSame = Time - Maker->NoiseAt < 0.25 && Distance(Position, Maker->NoisePosition) < 200.0;
	if (Radius <= Maker->NoiseRadius && (bSame || Maker->bNoisePending))
	{
		return; // automatic fire is one noise, and a footstep is not heard over a shot
	}
	Maker->NoiseAt = Time;
	Maker->NoiseRadius = Radius;
	Maker->NoisePosition = Position;
	Maker->bNoisePending = true;
}

void Battle::Listen(std::int64_t MaxWalked)
{
	const std::int64_t Before = Terrain.NodesWalked();
	for (int I = 0; I < int(Enemies.size()) && Terrain.NodesWalked() - Before < MaxWalked; ++I)
	{
		NoiseCursor = NoiseCursor + 1 < int(Enemies.size()) ? NoiseCursor + 1 : 0;
		Enemy& Maker = Enemies[std::size_t(NoiseCursor)];
		if (Maker.Id != NoId && std::exchange(Maker.bNoisePending, false))
		{
			Hear(Maker);
		}
	}
}

void Battle::Hear(const Enemy& Maker)
{
	const Vec3 Position = Maker.NoisePosition;
	const double Radius = Maker.NoiseRadius;
	Heard.Begin(Terrain.All().Slots());
	int Waiting = 0;
	double Sharpest = 1.0;
	for (int Slot = 0; Slot < Agents.Slots(); ++Slot)
	{
		const Agent* Me = Agents.At(Slot);
		const NodeId Node = Me ? Terrain.Nearest(Me->Input.Position, 2.0 * Terrain.GetSettings().Spacing) : NoId;
		Sharpest = Me ? std::max(Sharpest, Bound(TypeOf(*Me).Hearing, 0.0, 10.0)) : Sharpest;
		if (Node != NoId && !Heard.Has(Pool<MapNode>::SlotOf(Node)))
		{
			Heard.Set(Pool<MapNode>::SlotOf(Node), Infinite);
			++Waiting;
		}
	}
	const NodeId From = Terrain.Nearest(Position, 4.0 * Terrain.GetSettings().Spacing);
	Terrain.Flood(From, Radius * Sharpest, [](int, const MapLink& Way) { return Way.Length; }, [&](int Slot, double Cost)
	{
		if (Heard.Has(Slot))
		{
			Heard.Set(Slot, Cost);
			--Waiting;
		}
		return Waiting <= 0;
	});
	for (int Slot = 0; Slot < Agents.Slots(); ++Slot)
	{
		Agent* Me = Agents.At(Slot);
		if (!Me)
		{
			continue;
		}
		const double Straight = Distance(Me->Input.Position, Position);
		double Apparent = Straight * WallsDampen;
		const NodeId Node = Terrain.Nearest(Me->Input.Position, 2.0 * Terrain.GetSettings().Spacing);
		if (Node != NoId)
		{
			Apparent = std::min(Apparent, std::max(Straight, Heard[Pool<MapNode>::SlotOf(Node)]));
		}
		const double Reach = Radius * Bound(TypeOf(*Me).Hearing, 0.0, 10.0);
		if (Apparent > Reach)
		{
			continue;
		}
		Evidence News;
		News.Enemy = Maker.Id;
		News.Error = 0.15 * Apparent;
		News.Position = Blur(Position, News.Error);
		News.Time = Maker.NoiseAt;
		News.Confidence = 0.45 + 0.4 * (1.0 - Apparent / Reach);
		News.How = Source::Sound;
		Tell(Agents.IdAt(Slot), News);
	}
}

void Battle::ReportHit(AgentId Who, EnemyId By, double Damage)
{
	Agent* Me = Agents.Get(Who);
	Damage = Bound01(Damage);
	if (!Me)
	{
		return;
	}
	Me->Suppression = Bound01(Me->Suppression + 0.2 + Damage);
	Me->Morale = Bound01(Me->Morale - 0.5 * Damage * (1.0 - 0.7 * Bound01(TypeOf(*Me).Bravery)));
	Me->NextThink = Time;
	Enemy* Shooter = FindEnemy(By);
	if (!Shooter)
	{
		return;
	}
	// Being hit tells the direction well and the distance badly.
	const Vec3 Offset = Shooter->Truth.Position - Me->Input.Position;
	const Belief* Known = Me->Mind.Find(By);
	if (!Known || !Known->bVisible)
	{
		Evidence News;
		News.Enemy = By;
		News.Error = 100.0 + 0.2 * Length(Offset);
		News.Position = Blur(Shooter->Truth.Position, News.Error);
		News.Time = Time;
		News.Confidence = 0.6;
		News.How = Source::Hit;
		Tell(Who, News);
	}
	Shooter->Habits.TakeHit(Dot(FlatDirection(Offset), Me->Input.Facing) < 0.35);
}

void Battle::ReportNearMiss(AgentId Who, double Amount)
{
	if (Agent* Me = Agents.Get(Who))
	{
		Me->Suppression = Bound01(Me->Suppression + Bound01(Amount));
	}
}

void Battle::Tell(AgentId Who, const Evidence& News)
{
	Agent* Me = Agents.Get(Who);
	if (!Me || Me->Input.bDowned)
	{
		return;
	}
	const Belief* Known = Me->Mind.Find(News.Enemy);
	const bool bSurprise = !Known;
	if (bSurprise || News.How == Source::Hit || Time - Known->ObservedAt > 3.0)
	{
		Note(Who, News.How == Source::Hit ? LogKind::Hit : LogKind::Heard, News.Enemy, int(News.How), News.Confidence, News.Error);
	}
	Me->Mind.Observe(News, Terrain, Settings.Knowledge, MindScratch);
	if (bSurprise)
	{
		Me->NextThink = Time;
	}
}

void Battle::Look(WorldQuery& World)
{
	// Every pair of agent and enemy takes its turn whether or not a trace is needed, so that the moment one enemy
	// is noticed cannot give away anything about another who is hidden.
	const int Total = Agents.Slots() * int(Enemies.size());
	const int Looks = Settings.SightTraces / TracesPerLook;
	for (int Pair = 0, Done = 0; Pair < Total && Done < Looks; ++Pair)
	{
		PairCursor = PairCursor + 1 < Total ? PairCursor + 1 : 0;
		const int Slot = PairCursor / int(Enemies.size());
		const int EnemySlot = PairCursor % int(Enemies.size());
		Agent* Viewer = Agents.At(Slot);
		if (!Viewer || Viewer->Input.bDowned || Enemies[std::size_t(EnemySlot)].Id == NoId)
		{
			continue;
		}
		++Done;
		LookAt(*Viewer, Agents.IdAt(Slot), EnemySlot, World);
	}
}

void Battle::LookAt(Agent& Viewer, AgentId Id, int EnemySlot, WorldQuery& World)
{
	Enemy& Target = Enemies[std::size_t(EnemySlot)];
	if (Viewer.Meters.size() < Enemies.size())
	{
		Viewer.Meters.resize(Enemies.size());
	}
	SightMeter& Meter = Viewer.Meters[std::size_t(EnemySlot)];
	if (Meter.Enemy != Target.Id)
	{
		Meter = {};
		Meter.Enemy = Target.Id;
		Meter.CheckedAt = Time;
	}
	const double Elapsed = Bound(Time - Meter.CheckedAt, 0.0, 0.5);
	Meter.CheckedAt = Time;

	const Archetype& Type = TypeOf(Viewer);
	const Vec3 Eye = Raised(Viewer.Input.Position, Viewer.Input.EyeHeight);
	const Vec3 Offset = Target.Truth.Position - Viewer.Input.Position;
	const double Range = Length(Offset);
	const double Facing = Dot(FlatDirection(Offset), Viewer.Input.Facing);
	const double Edge = std::cos(Bound(Type.FieldOfView, 1.0, 360.0) * 0.5 * 0.0174532925);
	double Shown = 0.0;
	if (!Target.Truth.bHidden && Range <= Type.SightRange && (Facing >= Edge || Range < 200.0))
	{
		for (const double Part : {0.9, 0.6, 0.25})
		{
			++LastTraces;
			Shown += World.IsClear(Eye, Raised(Target.Truth.Position, Part * Target.Truth.Height)) ? 1.0 / 3.0 : 0.0;
		}
	}
	const Belief* Known = Viewer.Mind.Find(Target.Id);
	if (Shown > 0.0)
	{
		// The farther away, the more to the side, the better hidden and the less expected, the longer it takes.
		const double Near = 1.0 - 0.8 * Bound01((Range - 800.0) / std::max(1.0, Type.SightRange - 800.0));
		const double Center = Edge < 0.999 ? 0.4 + 0.6 * Bound01((Facing - Edge) / (1.0 - Edge) * 2.0) : 1.0;
		const double Motion = Length(Target.Truth.Velocity) > 100.0 ? 1.2 : 0.9;
		const double Alert = Known && Known->Confidence > 0.3 ? 1.8 : 1.0;
		Meter.Level = std::min(1.0, Meter.Level + Elapsed / Bound(Type.ReactionTime, 0.01, 10.0) * std::sqrt(Shown) * Near * Center * Motion * Alert);
		Meter.ShownAt = Time;
	}
	else
	{
		Meter.Level = std::max(0.0, Meter.Level - Elapsed * 0.5);
	}
	Evidence News;
	News.Enemy = Target.Id;
	News.Position = Target.Truth.Position;
	News.Velocity = Target.Truth.Velocity;
	News.Time = Time;
	if (Shown > 0.0 && (Meter.bSeeing || Meter.Level >= 1.0))
	{
		if (!Meter.bSeeing)
		{
			Meter.bSeeing = true;
			Viewer.NextThink = Time;
			Note(Id, LogKind::Saw, Target.Id, -1, Range);
		}
		Viewer.Mind.Observe(News, Terrain, Settings.Knowledge, MindScratch);
		if (Range < Target.SeenRange)
		{
			Target.SeenRange = Range;
			Target.SeenFrom = Viewer.Input.Position;
		}
	}
	else if (Shown > 0.0 && Meter.Level >= 0.4 && !Meter.bGlimpsed && !Known)
	{
		Meter.bGlimpsed = true; // "what was that?"
		News.Error = 300.0;
		News.Position = Blur(News.Position, News.Error);
		News.Confidence = 0.35;
		News.Velocity = {};
		News.How = Source::Glimpse;
		Tell(Id, News);
	}
	else if (Shown <= 0.0 && Meter.bSeeing && Time - Meter.ShownAt > 0.25)
	{
		Meter.bSeeing = false;
		Meter.bGlimpsed = false;
		Meter.Level = 0.6;
		Viewer.Mind.LoseSight(Target.Id);
		Viewer.NextThink = std::min(Viewer.NextThink, Time + 0.1);
		Note(Id, LogKind::Lost, Target.Id);
	}
}

void Battle::WatchHabits(double Elapsed)
{
	for (Enemy& Each : Enemies)
	{
		if (Each.Id == NoId)
		{
			continue;
		}
		if (Each.SeenRange < Infinite)
		{
			Each.Habits.Watch(Each.Truth.Position, Each.Truth.Velocity, Each.SeenRange, Each.SeenFrom, Elapsed);
			const MapNode* Node = Terrain.Find(Terrain.Nearest(Each.Truth.Position, Terrain.GetSettings().Spacing));
			if (Node && Node->Choke >= 0.4f && Time - Each.PassageAt > 1.0)
			{
				const std::vector<NodeId> Passages = Terrain.ChokePoints(Each.Truth.Position, 3.0 * Terrain.GetSettings().Spacing, 1);
				if (!Passages.empty() && (Passages[0] != Each.LastPassage || Time - Each.PassageAt > 10.0))
				{
					Each.Habits.UsePassage(Passages[0]);
					Each.LastPassage = Passages[0];
					Each.PassageAt = Time;
				}
			}
		}
		Each.SeenRange = Infinite;
		Each.Habits.Update(Elapsed, Settings.Adaptation);
	}
}

void Battle::GiveHints()
{
	for (int Slot = 0; Slot < Agents.Slots(); ++Slot)
	{
		Agent* Me = Agents.At(Slot);
		if (!Me || !(TypeOf(*Me).HintEvery > 0.0) || Time < Me->NextHint)
		{
			continue;
		}
		Me->NextHint = Time + TypeOf(*Me).HintEvery;
		const Enemy* Closest = nullptr;
		for (const Enemy& Each : Enemies)
		{
			const auto Away = [&](const Enemy& Other) { return Distance(Other.Truth.Position, Me->Input.Position); };
			Closest = Each.Id != NoId && !Each.Truth.bHidden && (!Closest || Away(Each) < Away(*Closest)) ? &Each : Closest;
		}
		if (Closest)
		{
			Evidence News;
			News.Enemy = Closest->Id;
			News.Error = Bound(TypeOf(*Me).HintError, 0.0, 3000.0);
			News.Position = Blur(Closest->Truth.Position, News.Error);
			News.Time = Time;
			News.Confidence = 0.5;
			News.How = Source::Hint;
			Tell(Agents.IdAt(Slot), News);
		}
	}
}

// ---------------------------------------------------------------- communication

bool Battle::CanHear(const Agent& Listener, const Agent& Speaker) const
{
	return (TypeOf(Speaker).bRadio && TypeOf(Listener).bRadio)
		|| Distance(Listener.Input.Position, Speaker.Input.Position) <= TypeOf(Speaker).VoiceRange;
}

void Battle::SayAloud(CalloutKind Phrase, AgentId Speaker, EnemyId About)
{
	if (Said.size() < 256) // nobody is collecting them if there are that many
	{
		Said.push_back({Phrase, Speaker, About, Agents.Get(Speaker)->Input.Position, Time});
	}
}

void Battle::Speak(AgentId From, Message Text, CalloutKind Phrase, bool bAloud)
{
	Agent* Speaker = Agents.Get(From);
	if (!Speaker || Speaker->Squad == NoId || Speaker->Input.bDowned || Messages.size() >= 1024)
	{
		return;
	}
	Text.From = From;
	Text.ArrivesAt = Time + Bound(TypeOf(*Speaker).VoiceDelay, 0.0, 10.0);
	Speaker->SpeaksUntil = Text.ArrivesAt;
	Messages.push_back(Text);
	if (bAloud)
	{
		SayAloud(Phrase, From, Text.News.Enemy);
	}
}

void Battle::DeliverMessages()
{
	for (std::size_t I = 0; I < Messages.size(); ++I)
	{
		if (Messages[I].ArrivesAt > Time)
		{
			continue;
		}
		const Message Text = Messages[I]; // relaying below may move the original
		const Agent* Speaker = Agents.Get(Text.From);
		if (!Speaker || Speaker->Input.bDowned)
		{
			continue; // silenced in the middle of the sentence
		}
		for (int Slot = 0; Slot < Agents.Slots(); ++Slot)
		{
			Agent* Listener = Agents.At(Slot);
			const AgentId Id = Listener ? Agents.IdAt(Slot) : NoId;
			if (!Listener || Listener == Speaker || Listener->Squad != Speaker->Squad || Listener->Input.bDowned
				|| (Text.To != NoId && Text.To != Id) || !CanHear(*Listener, *Speaker))
			{
				continue;
			}
			switch (Text.Kind)
			{
			case MessageKind::Contact:
			{
				const Belief* Known = Listener->Mind.Find(Text.News.Enemy);
				const bool bNews = !Known || Known->ObservedAt < Text.News.Time;
				if (bNews)
				{
					Listener->NextThink = Known ? Listener->NextThink : Time;
					Listener->Mind.Observe(Text.News, Terrain, Settings.Knowledge, MindScratch);
					Note(Id, LogKind::Told, Text.News.Enemy, Text.From, Time - Text.News.Time);
				}
				const auto Last = std::find_if(Listener->LastShared.begin(), Listener->LastShared.end(),
					[&](const Shared& Each) { return Each.Enemy == Text.News.Enemy; });
				if (Last == Listener->LastShared.end())
				{
					Listener->LastShared.push_back({Text.News.Enemy, Text.News.Time});
				}
				else
				{
					Last->Time = std::max(Last->Time, Text.News.Time);
				}
				// Pass it on once, when there are comrades who can only have heard it from me.
				if (bNews && Text.Hop == 0 && Listener->SpeaksUntil <= Time)
				{
					bool bNeeded = false;
					ForEachMember(Speaker->Squad, [&](Agent& Other, AgentId) { bNeeded |= !CanHear(Other, *Speaker) && CanHear(Other, *Listener); });
					if (bNeeded)
					{
						Message Again = Text;
						Again.Hop = 1;
						Speak(Id, Again, CalloutKind::Contact, false);
					}
				}
				break;
			}
			case MessageKind::EnemyDown:
			{
				const Belief* Known = Listener->Mind.Find(Text.News.Enemy);
				if (Known && Known->ObservedAt > Text.News.Time)
				{
					break; // it is back already, and has been noticed
				}
				if (Listener->Mind.Forget(Text.News.Enemy))
				{
					CountKill(*Listener, Id);
				}
				Listener->Morale = Bound01(Listener->Morale + 0.15);
				Listener->NextThink = Time;
				break;
			}
			case MessageKind::Duty:
				Listener->Task = Text.Task;
				Listener->Task.ConfirmedAt = Time;
				Listener->bReady = false;
				Listener->NextThink = Time;
				Note(Id, LogKind::Duty, int(Text.Task.Task), Text.Task.Side);
				break;
			case MessageKind::Ready:
				break; // arriving is all that matters; see SynchroniseAttack
			case MessageKind::Go:
				Launch(*Listener, Text.Task.GoAt);
				break;
			}
		}
		if (Text.Kind == MessageKind::Ready)
		{
			const Squad* Group = SquadOf(*Speaker);
			const Agent* Leader = Group ? Agents.Get(Group->Leader) : nullptr;
			Agents.Get(Text.From)->bReady |= Leader && CanHear(*Leader, *Speaker);
		}
	}
	std::erase_if(Messages, [&](const Message& Each) { return Each.ArrivesAt <= Time; });
}

void Battle::ShareNews(Agent& Speaker, AgentId Id)
{
	if (Speaker.Squad == NoId || Speaker.SpeaksUntil > Time)
	{
		return;
	}
	for (const Belief& Known : Speaker.Mind.All())
	{
		if (Known.How == Source::Told || Known.Confidence < 0.4)
		{
			continue;
		}
		const auto Last = std::find_if(Speaker.LastShared.begin(), Speaker.LastShared.end(),
			[&](const Shared& Each) { return Each.Enemy == Known.Enemy; });
		const bool bFirst = Last == Speaker.LastShared.end() || Known.ObservedAt - Last->Time > 10.0;
		if (Last != Speaker.LastShared.end() && Known.ObservedAt - Last->Time < NewsWorthRepeating)
		{
			continue;
		}
		Message Text;
		Text.Kind = MessageKind::Contact;
		Text.News.Enemy = Known.Enemy;
		Text.News.Position = Known.Position;
		Text.News.Velocity = Known.Velocity;
		Text.News.Time = Known.ObservedAt;
		Text.News.Confidence = 0.9 * Known.Confidence;
		Text.News.Error = std::max(Known.Uncertainty, Terrain.GetSettings().Spacing);
		Text.News.How = Source::Told;
		if (Last == Speaker.LastShared.end())
		{
			Speaker.LastShared.push_back({Known.Enemy, Known.ObservedAt});
		}
		else
		{
			Last->Time = Known.ObservedAt;
		}
		Speak(Id, Text, CalloutKind::Contact, bFirst);
		return; // one thing at a time
	}
}

// ---------------------------------------------------------------- squads

const Battle::Squad* Battle::SquadOf(const Agent& Member) const
{
	const auto Found = std::find_if(Squads.begin(), Squads.end(), [&](const Squad& Each) { return Each.Id == Member.Squad; });
	return Member.Squad != NoId && Found != Squads.end() ? &*Found : nullptr;
}

Battle::Squad* Battle::SquadOf(const Agent& Member) { return const_cast<Squad*>(std::as_const(*this).SquadOf(Member)); }

/** A squad knows of the kills its leader has seen or been told of. */
void Battle::CountKill(const Agent& Member, AgentId Id)
{
	if (Squad* Group = SquadOf(Member); Group && Group->Leader == Id)
	{
		++Group->Kills;
	}
}

void Battle::ChooseLeader(Squad& Group)
{
	const Agent* Leader = Agents.Get(Group.Leader);
	if (Leader && !Leader->Input.bDowned && Leader->Squad == Group.Id)
	{
		return;
	}
	Group.Leader = NoId;
	double Best = -Infinite;
	ForEachMember(Group.Id, [&](Agent& Member, AgentId Id)
	{
		const double Value = TypeOf(Member).Leadership;
		if (!Member.Input.bDowned && Value > Best)
		{
			Best = Value;
			Group.Leader = Id;
		}
	});
	// Losing a leader costs a squad time, which makes the leader worth killing.
	Group.LeadsFrom = Group.bHadLeader ? Time + 2.5 : Time;
	if (Group.Leader != NoId)
	{
		if (Group.bHadLeader)
		{
			SayAloud(CalloutKind::NewLeader, Group.Leader, NoId);
		}
		Group.bHadLeader = true;
	}
}

/** Picks the place the enemy must come through to reach the squad, and a covered post that overlooks it for everyone. */
void Battle::PlanAmbush(Squad& Group, const SquadView& Situation, Tracer& Trace)
{
	std::vector<const MemberView*> Able;
	Vec3 Middle;
	for (const MemberView& Member : Situation.Members)
	{
		if (!Member.bDowned)
		{
			Able.push_back(&Member);
			Middle = Middle + Member.Position;
		}
	}
	Middle = Middle * (1.0 / double(std::max<std::size_t>(1, Able.size())));
	const Agent& Leader = *Agents.Get(Group.Leader);
	const Belief* Target = Leader.Mind.Find(Leader.Focus);
	const Enemy* Foe = Target && !Target->bVisible ? FindEnemy(Target->Enemy) : nullptr;
	const NodeId Favourite = Foe ? Foe->Habits.FavouritePassage(0.4) : NoId;
	const bool bFavourite = Terrain.Find(Favourite) && Distance(Terrain.Find(Favourite)->Position, Middle) < 3000.0;
	const Threat Main{bFavourite ? Favourite : Terrain.Nearest(Situation.Target, 1500.0), Situation.Target, 1.0}; // it usually comes this way
	const MapNode* Zone = Terrain.Find(Group.Watch);
	const bool bBetween = Zone && Distance(Zone->Position, Middle) < 0.95 * Distance(Situation.Target, Middle) + 300.0;
	if (Zone && (bBetween || Situation.TargetAge < 6.0))
	{
		return; // nobody changes places in the middle of a fight
	}
	PlaceQuery Query;
	Query.From = Terrain.Nearest(Middle, 1500.0);
	Query.Threats = std::span<const Threat>(&Main, 1);
	Query.MinRange = std::max(400.0, TypeOf(Leader).MinRange);
	Query.BestRange = std::max(400.0, TypeOf(Leader).BestRange);
	Query.MaxTravel = 2000.0;
	for (const MemberView* Member : Able)
	{
		Query.Spread = std::max(Query.Spread, Distance(Member->Position, Middle));
	}
	const Ambush Found = Terrain.FindAmbush(Query, int(Able.size()), Trace);
	if (Found.Guesses > 20 && Group.Tries < 3)
	{
		++Group.Tries;
		Group.NextPlan = Time; // the answers so far are remembered, so asking again gets further
		return;
	}
	Group.Tries = 0;
	Group.Watch = Found.Zone;
	Group.Rally = Middle;
	Group.Posts.clear();
	const int Columns = int(std::max(Able.size(), Found.Posts.size()));
	std::vector<double> Costs(Able.size() * std::size_t(Columns), 1.0e5);
	for (std::size_t I = 0; I < Able.size(); ++I)
	{
		for (std::size_t J = 0; J < Found.Posts.size(); ++J)
		{
			Costs[I * std::size_t(Columns) + J] = Distance(Able[I]->Position, Terrain.Find(Found.Posts[J])->Position);
		}
	}
	const std::vector<int> Match = SolveAssignment(int(Able.size()), Columns, Costs);
	for (std::size_t I = 0; I < Match.size(); ++I)
	{
		if (Match[I] < int(Found.Posts.size()))
		{
			Group.Posts.push_back({Able[I]->Agent, Found.Posts[std::size_t(Match[I])]});
		}
	}
}

bool Battle::Command(Squad& Group, bool bMayPlan, Tracer& Trace)
{
	ChooseLeader(Group);
	Agent* Leader = Agents.Get(Group.Leader);
	if (!Leader || Time < Group.LeadsFrom)
	{
		return false;
	}
	SynchroniseAttack(Group);
	if (Time < Group.NextPlan || !bMayPlan)
	{
		return false;
	}
	Group.NextPlan = Time + 1.0;

	SquadView Situation;
	Situation.Losses = Group.Losses;
	ForEachMember(Group.Id, [&](Agent& Member, AgentId Id)
	{
		Situation.Members.push_back({Id, Member.Input.Position, Member.Input.Health, Member.Morale, TypeOf(Member).bHasGun,
			TypeOf(Member).bHasMelee, Member.Input.bDowned, Id == Group.Leader, Member.Task.Task, Member.Task.Side, &TypeOf(Member)});
	});
	// Everything about the enemy comes from the leader's own mind.
	const Belief* Target = nullptr;
	double Closing = -1.0;
	int Met = 0;
	const double LastContact = Group.ContactAt;
	const auto ValueOf = [&](const Belief& Known)
	{ return Known.Confidence * (Known.bVisible ? 1.5 : 1.0) * (Known.Enemy == Leader->Focus ? 1.3 : 1.0) / (1.0 + Distance(Known.Position, Leader->Input.Position) / 2000.0); };
	for (const Belief& Known : Leader->Mind.All())
	{
		Met += Known.Confidence > 0.2;
		Group.ContactAt = Known.How == Source::Sight || Known.How == Source::Told ? std::max(Group.ContactAt, Known.ObservedAt) : Group.ContactAt;
		Target = !Target || ValueOf(Known) > ValueOf(*Target) ? &Known : Target;
		if (Time - Known.ObservedAt < 1.0 && (Known.How == Source::Sight || Known.How == Source::Told))
		{
			Closing = std::max(Closing, Bound01(Dot(Known.Velocity, FlatDirection(Leader->Input.Position - Known.Position)) / 200.0));
		}
	}
	Group.Coming = Closing < 0.0 ? 0.97 * Group.Coming : 0.75 * Group.Coming + 0.25 * Closing;
	Situation.Coming = Group.Coming;
	// Reckon with enemies nobody has seen yet until some time after meeting the first one.
	if (Group.ContactAt - LastContact > 30.0)
	{
		Group.MetAt = Time;
		Group.Kills = 0;
	}
	const double Came = Settings.ExpectedEnemies > 0 ? Settings.ExpectedEnemies - Group.Kills : double(Situation.Members.size());
	const double Unseen = std::max(0.0, Came - Met);
	Situation.Enemies = Met + Unseen * (Time - Group.ContactAt > 30.0 ? 1.0 : std::exp(-(Time - Group.MetAt) / 15.0));
	// Waiting for nothing wears patience out in a quarter of a minute; it takes longer to come back.
	const bool bWaits = Group.Current == Tactic::Hold && Time - Group.ContactAt > 1.0;
	Group.Patience = Bound01(Group.Patience + (bWaits ? -1.0 / 15.0 : 1.0 / 40.0));
	Situation.Patience = Group.Patience;
	Situation.SinceGo = Group.GoneAt == Never ? 0.0 : std::max(0.01, Time - Group.GoneAt);
	if (Target)
	{
		Situation.bTargetKnown = true;
		Situation.Target = Target->Position;
		Situation.Confidence = Target->Confidence;
		Situation.TargetAge = Target->bVisible ? 0.0 : Time - Target->ObservedAt;
		if (Distance(Target->Position, Group.TargetAnchor) > 400.0 + Target->Uncertainty)
		{
			Group.TargetAnchor = Target->Position;
			Group.SettledSince = Time;
		}
		const bool bSighted = Target->How == Source::Sight || Target->How == Source::Told;
		Group.SettledSince = bSighted ? Group.SettledSince : Time;
		Situation.TargetStill = Time - Group.SettledSince;
		const MapNode* Behind = Terrain.Find(Terrain.Nearest(Target->Position, 300.0));
		Situation.Shelter = Behind ? Terrain.CoverFrom(*Behind, Leader->Input.Position) : 0.0;
		if (const Enemy* Foe = FindEnemy(Target->Enemy))
		{
			Situation.Camping = Foe->Habits.Get().Camping;
			Situation.Rushing = Foe->Habits.Get().Rushing;
			Situation.Flanking = Foe->Habits.Get().Flanking;
		}
	}
	const SquadPlan Decided = PlanSquad(Situation, Group.Current, Time - Group.Since);
	if (Decided.Choice != Group.Current)
	{
		Group.Current = Decided.Choice;
		Group.Since = Time;
		Group.AttackSince = Time;
		Group.GoneAt = Decided.Choice == Tactic::Push ? Group.GoneAt : Never;
		Note(Group.Leader, LogKind::Tactic, int(Decided.Choice), -1, Decided.Score);
	}
	if (Decided.Choice == Tactic::Hold)
	{
		PlanAmbush(Group, Situation, Trace);
	}
	else
	{
		Group.Watch = NoId;
	}
	for (const Assignment& Given : Decided.Assignments)
	{
		Agent* Member = Agents.Get(Given.Agent);
		const auto Post = std::find_if(Group.Posts.begin(), Group.Posts.end(), [&](const auto& Each) { return Each.first == Given.Agent; });
		const bool bSame = Member->Task.Task == Given.Task && (Given.Side == 0 || Member->Task.Side == Given.Side)
			&& Member->Task.Watch == Group.Watch;
		if (bSame)
		{
			Member->Task.ConfirmedAt = CanHear(*Member, *Leader) ? Time : Member->Task.ConfirmedAt;
			continue;
		}
		Message Text;
		Text.Kind = MessageKind::Duty;
		Text.To = Given.Agent;
		Text.Task.Task = Given.Task;
		Text.Task.Side = Given.Side;
		Text.Task.Watch = Group.Watch;
		Text.Task.Post = Group.Watch != NoId && Post != Group.Posts.end() ? Post->second : NoId;
		Text.Task.Rally = Group.Rally;
		if (Given.Task == Role::Flank && Group.GoneAt == Never && Group.Current == Tactic::Assault)
		{
			Text.Task.GoAt = Time + LongestDetour + LongestStagger; // at the signal, or then if none is heard: nobody waits forever
		}
		if (Given.Task == Role::Rush && Situation.bTargetKnown)
		{
			// Rushers start so that they arrive together.
			double Longest = 0.0;
			const auto Eta = [&](const Agent& Who) { return Distance(Who.Input.Position, Situation.Target) / Bound(TypeOf(Who).RunSpeed, 50.0, 5000.0); };
			for (const Assignment& Other : Decided.Assignments)
			{
				Longest = Other.Task == Role::Rush ? std::max(Longest, Eta(*Agents.Get(Other.Agent))) : Longest;
			}
			Text.Task.GoAt = Time + TypeOf(*Leader).VoiceDelay + std::min(4.0, Longest - Eta(*Member));
		}
		if (Given.Agent == Group.Leader)
		{
			Text.Task.ConfirmedAt = Time;
			Leader->Task = Text.Task;
			Leader->bReady = false;
			Leader->NextThink = Time;
			Note(Given.Agent, LogKind::Duty, int(Given.Task), Given.Side);
		}
		else
		{
			Speak(Group.Leader, Text, CalloutKind::Contact, false);
		}
	}
	return true;
}

void Battle::Launch(Agent& Flanker, double GoAt)
{
	Flanker.Task.GoAt = std::min(Flanker.Task.GoAt, GoAt);
	Flanker.ActionBlocked.assign(Flanker.ActionBlocked.size(), Never); // what had to wait can be done now
	Flanker.NextThink = Time;
}

void Battle::SynchroniseAttack(Squad& Group)
{
	const bool bPush = Group.Current == Tactic::Push; // no more waiting
	if (Group.GoneAt != Never || (Group.Current != Tactic::Assault && !bPush))
	{
		return;
	}
	int Flankers = 0;
	int Ready = 0;
	double Longest = 0.0;
	const auto TimeToClose = [&](const Agent& Member)
	{
		return Member.StagePoint >= 0 && !Member.Path.empty()
			? Distance(Member.Input.Position, Member.Path.back()) / Bound(TypeOf(Member).RunSpeed, 50.0, 5000.0) : 0.0;
	};
	ForEachMember(Group.Id, [&](Agent& Member, AgentId)
	{
		if (Member.Task.Task == Role::Flank && !Member.Input.bDowned)
		{
			++Flankers;
			Ready += Member.bReady;
			Longest = std::max(Longest, TimeToClose(Member));
		}
	});
	Group.ReadyAt = !Ready ? Never : Group.ReadyAt == Never ? Time : Group.ReadyAt;
	const bool bTooLong = Time - Group.AttackSince > LongestDetour || (Ready > 0 && Time - Group.ReadyAt > LongestWait);
	if (bPush ? !Flankers : !bTooLong && (!Flankers || Ready < Flankers))
	{
		return;
	}
	Group.GoneAt = Time;
	Group.NextPlan = Time;
	const Agent& Leader = *Agents.Get(Group.Leader);
	const double Start = Time + Bound(TypeOf(Leader).VoiceDelay, 0.0, 10.0);
	Note(Group.Leader, LogKind::Go, Ready, Flankers);
	SayAloud(CalloutKind::Go, Group.Leader, Leader.Focus);
	ForEachMember(Group.Id, [&](Agent& Member, AgentId Id)
	{
		if (Member.Task.Task != Role::Flank)
		{
			return;
		}
		Message Text;
		Text.Kind = MessageKind::Go;
		Text.To = Id;
		Text.Task.GoAt = Start + Bound(Longest - TimeToClose(Member), 0.0, LongestStagger); // arrive together, not leave together
		if (Id == Group.Leader)
		{
			Launch(Member, Text.Task.GoAt);
		}
		else
		{
			Speak(Group.Leader, Text, CalloutKind::Go, false);
		}
	});
}

// ---------------------------------------------------------------- the step

void Battle::Step(double Now, WorldQuery& World)
{
	if (!std::isfinite(Now) || Now < Time)
	{
		return;
	}
	const double Elapsed = Time == Never ? 0.0 : std::min(Now - Time, 1.0);
	Time = Now;
	LastTraces = 0;
	Tracer Trace(World, Settings.MapTraces);

	const std::int64_t Before = Terrain.NodesWalked();
	Look(World);
	Listen(Settings.NodesPerStep / 2);
	GiveHints();
	DeliverMessages();
	WatchHabits(Elapsed);
	for (int Slot = 0; Slot < Agents.Slots(); ++Slot)
	{
		if (Agent* Me = Agents.At(Slot))
		{
			Me->Node = Terrain.Nearest(Me->Input.Position, 3.0 * Terrain.GetSettings().Spacing);
			Me->Suppression = std::max(0.0, Me->Suppression - 0.35 * Elapsed);
			const double Calm = 0.5 + 0.5 * Bound01(TypeOf(*Me).Bravery);
			Me->Morale = Me->Morale < Calm ? std::min(Calm, Me->Morale + 0.03 * Elapsed) : Me->Morale;
		}
	}
	// Squads take turns at planning, because those that were created together would otherwise always plan together.
	int MayPlan = 1 + int(Squads.size()) / 16;
	for (std::size_t I = 0, First = SquadCursor; I < Squads.size(); ++I)
	{
		const std::size_t Next = (First + I) % Squads.size();
		if (Command(Squads[Next], MayPlan > 0, Trace))
		{
			--MayPlan;
			SquadCursor = Next + 1;
		}
	}
	std::erase_if(Squads, [&](const Squad& Group)
	{
		bool bEmpty = true;
		ForEachMember(Group.Id, [&](Agent&, AgentId) { bEmpty = false; });
		return bEmpty;
	});

	int Thinks = 0;
	for (int I = 0; I < Agents.Slots() && Thinks < Settings.MaxThinksPerStep; ++I)
	{
		if (Thinks && Terrain.NodesWalked() - Before >= Settings.NodesPerStep)
		{
			break;
		}
		ThinkCursor = ThinkCursor + 1 < Agents.Slots() ? ThinkCursor + 1 : 0;
		Agent* Me = Agents.At(ThinkCursor);
		if (Me && Me->NextThink <= Time)
		{
			++Thinks;
			Think(*Me, Agents.IdAt(ThinkCursor), World, Trace);
		}
	}
	Rights.Resolve(Time);
	for (int Slot = 0; Slot < Agents.Slots(); ++Slot)
	{
		if (Agent* Me = Agents.At(Slot))
		{
			Drive(*Me, Agents.IdAt(Slot));
		}
	}
	// Decisions first, then whatever is left reads the map.
	Terrain.Update(Trace, Terrain.NodesWalked() - Before < Settings.NodesPerStep / 2 ? 24 : 6);
	LastTraces += Trace.Used();
	LastNodes = int(Terrain.NodesWalked() - Before);
}

const Order* Battle::GetOrder(AgentId Who) const
{
	const Agent* Me = Agents.Get(Who);
	return Me ? &Me->Out : nullptr;
}

const Archetype* Battle::KindOf(AgentId Who) const
{
	const Agent* Me = Agents.Get(Who);
	return Me ? &TypeOf(*Me) : nullptr;
}

AgentView Battle::View(AgentId Who) const
{
	AgentView Result;
	if (const Agent* Me = Agents.Get(Who))
	{
		const Squad* Group = SquadOf(*Me);
		Result = {&Me->Mind, &Me->Out, &Me->Task, &Me->Path, Me->Morale, Me->Suppression, Me->Focus, Me->Facts,
			Group && Group->Leader == Who, Group ? Group->Current : Tactic::None, Me->Unanswered};
	}
	return Result;
}

bool Battle::SetFact(AgentId Who, int CustomFact, bool bValue)
{
	Agent* Me = Agents.Get(Who);
	if (!Me || CustomFact < FirstCustomFact || CustomFact >= 64)
	{
		return false;
	}
	Me->CustomFacts = Condition().With(CustomFact, bValue).ApplyTo(Me->CustomFacts);
	return true;
}

// ---------------------------------------------------------------- the log

void Battle::Note(AgentId Who, LogKind What, int A, int B, double Value, double Other)
{
	const LogEntry Entry{Time, Who, What, A, B, Value, Other};
	if (Log.size() < LogSize)
	{
		Log.push_back(Entry);
	}
	else
	{
		Log[LogNext] = Entry;
	}
	LogNext = (LogNext + 1) % LogSize;
}

std::vector<LogEntry> Battle::RecentLog(AgentId Who, int MaxCount) const
{
	std::vector<LogEntry> Found;
	for (std::size_t I = 1; I <= Log.size() && int(Found.size()) < MaxCount; ++I)
	{
		const LogEntry& Entry = Log[(LogNext + LogSize - I) % LogSize];
		if (Entry.Agent == Who)
		{
			Found.push_back(Entry);
		}
	}
	std::reverse(Found.begin(), Found.end());
	return Found;
}
}
