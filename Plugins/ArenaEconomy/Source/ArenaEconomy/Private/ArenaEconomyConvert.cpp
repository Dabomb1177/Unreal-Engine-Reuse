#include "ArenaEconomyConvert.h"

#include "ArenaEconomyData.h"
#include "Core/Balance.h"
#include "Core/Planner.h"
#include "Engine/World.h"
#include "Misc/PackageName.h"

DEFINE_LOG_CATEGORY(LogArenaEconomy);

namespace ArenaEconomy
{
using namespace reuse::arenaeconomy;

static_assert(int(EArenaStacking::Set) == int(Stacking::Set));
static_assert(int(EArenaEffect::RollBox) == int(EffectKind::RollBox));
static_assert(int(EArenaTrigger::Assist) == int(Trigger::Assist));

std::string ToCore(const FString& Text)
{
	const FTCHARToUTF8 Utf8(*Text);
	return std::string(Utf8.Get(), std::size_t(Utf8.Length()));
}

std::string ToCore(FName Name)
{
	return Name.IsNone() ? std::string() : ToCore(Name.ToString());
}

FString FromCore(const std::string& Text)
{
	return FString(UTF8_TO_TCHAR(Text.c_str()));
}

FName NameFromCore(const std::string& Text)
{
	return Text.empty() ? FName() : FName(UTF8_TO_TCHAR(Text.c_str()));
}

FName NameOfActor(const FString& Path, bool bMainLevel)
{
	int32 LastDot = INDEX_NONE;
	Path.FindLastChar(TEXT('.'), LastDot);
	const FString Actor = Path.RightChop(LastDot + 1);
	const FString Package = UWorld::RemovePIEPrefix(FPackageName::ObjectPathToPackageName(Path));
	if (bMainLevel || Package.Contains(TEXT("/_Generated_/"))) // the cells of World Partition, whose actors have unique names
	{
		return FName(*Actor);
	}
	return FName(*(FPackageName::GetShortName(Package) + TEXT(".") + Actor));
}

OfferDef ToCore(const FArenaOffer& Offer)
{
	OfferDef Result;
	Result.Id = ToCore(Offer.Id);
	Result.Price = ToCore(Offer.Price);
	Result.Condition = ToCore(Offer.Condition);
	for (const FName& Zone : Offer.Zones)
	{
		Result.Zones.push_back(ToCore(Zone));
	}
	Result.Stock = Offer.Stock;
	Result.bRestockEachRound = Offer.bRestockEachRound;
	Result.LimitPerPlayer = Offer.LimitPerPlayer;
	Result.LimitPerTeam = Offer.LimitPerTeam;
	Result.PlayerCooldown = Offer.PlayerCooldown;
	Result.TeamCooldown = Offer.TeamCooldown;
	Result.bShared = Offer.bShared;
	for (const FArenaEffect& Effect : Offer.Effects)
	{
		const bool bOwnDoor = Effect.Kind == EArenaEffect::OpenDoor && Effect.Target.IsNone();
		Result.Effects.push_back({EffectKind(Effect.Kind), ToCore(bOwnDoor ? Offer.Id : Effect.Target), Effect.Amount, Effect.Seconds});
	}
	return Result;
}

Definition ToCore(const UArenaEconomyData& Data)
{
	Definition Result;
	Result.Settings = {Data.StartingPoints, Data.MostPoints, Data.RequestsPerSecond, Data.RequestBurst, Data.RememberedPlayers, Data.RememberedTargets};
	for (const FArenaVariable& Variable : Data.Variables)
	{
		Result.Variables.push_back({ToCore(Variable.Id), Variable.Start, Variable.Lowest, Variable.Highest});
	}
	for (const FArenaZone& Zone : Data.Zones)
	{
		Result.Zones.push_back({ToCore(Zone.Id), Zone.bStart});
	}
	for (const FArenaDoor& Door : Data.Doors)
	{
		Result.Doors.push_back({ToCore(Door.Id), ToCore(Door.From), ToCore(Door.To), Door.bOneWay, Door.bOpen});
	}
	for (const FArenaStat& Stat : Data.Stats)
	{
		Result.Stats.push_back({ToCore(Stat.Id), Stat.Base, Stat.Lowest, Stat.Highest});
	}
	for (const FArenaSlot& Slot : Data.Slots)
	{
		Result.Slots.push_back({ToCore(Slot.Id), Slot.Places, ToCore(Slot.PlacesStat), Slot.bReplace});
	}
	for (const FArenaItem& Item : Data.Items)
	{
		ItemDef& New = Result.Items.emplace_back();
		New.Id = ToCore(Item.Id);
		New.Slot = ToCore(Item.Slot);
		New.MostPerPlayer = Item.MostPerPlayer;
		New.MostPerTeam = Item.MostPerTeam;
		New.HighestLevel = Item.HighestLevel;
		New.StartCount = Item.StartCount;
		New.bRefill = Item.bRefill;
		New.Power = Item.Power;
		for (const FArenaModifier& Modifier : Item.Modifiers)
		{
			New.Modifiers.push_back({ToCore(Modifier.Stat), Stacking(Modifier.How), Modifier.Value, Modifier.PerLevel, ToCore(Modifier.Exclusive)});
		}
	}
	for (const FArenaOffer& Offer : Data.Offers)
	{
		Result.Offers.push_back(ToCore(Offer));
	}
	for (const FArenaBox& Box : Data.Boxes)
	{
		BoxDef& New = Result.Boxes.emplace_back();
		New.Id = ToCore(Box.Id);
		for (const FArenaBoxEntry& Entry : Box.Entries)
		{
			New.Entries.push_back({ToCore(Entry.Item), Entry.Weight, ToCore(Entry.Condition), Entry.bRare});
		}
		for (const FArenaBoxPlace& Place : Box.Places)
		{
			New.Places.push_back({ToCore(Place.Id), ToCore(Place.Zone)});
		}
		New.SpinSeconds = Box.SpinSeconds;
		New.OwnerSeconds = Box.OwnerSeconds;
		New.TeamSeconds = Box.TeamSeconds;
		New.MoveAfter = Box.MoveAfter;
		New.MoveChance = Box.MoveChance;
		New.MoveSeconds = Box.MoveSeconds;
		New.LuckAfter = Box.LuckAfter;
		New.SureAfter = Box.SureAfter;
	}
	for (const FArenaEarning& Earning : Data.Earnings)
	{
		Result.Earnings.push_back({ToCore(Earning.Id), ToCore(Earning.Amount), Trigger(Earning.When), ToCore(Earning.Tag), Earning.MostPerTarget,
			Earning.MostPointsPerRound, Earning.MinSeconds, Earning.AssistShare, Earning.AssistSeconds});
	}
	return Result;
}

FString MakeReport(const Definition& Definition, int32 Players, int32 Rounds)
{
	const auto AllOf = [](const std::vector<std::string>& Lines)
	{
		FString Text;
		for (const std::string& Line : Lines)
		{
			Text += FromCore(Line) + TEXT("\n");
		}
		return Text;
	};
	Rules Compiled;
	std::vector<std::string> Problems;
	if (!Compiled.Compile(Definition, Problems))
	{
		return TEXT("The data has problems:\n") + AllOf(Problems);
	}

	FString Text = TEXT("MAP\n");
	PlannerSettings Plan;
	Plan.Players = FMath::Clamp(Players, 1, 32);
	Plan.LastRound = FMath::Clamp(Rounds, 1, 200);
	Text += FromCore(ToText(Compiled, Plan, CheckMap(Compiled, Plan, {}, Problems)));

	Text += TEXT("\nBALANCE\n");
	BalanceSettings Settings;
	Settings.Rounds = Plan.LastRound;
	Settings.Players.assign(std::size_t(Plan.Players), PlayerModel());
	BalanceReport Balance;
	const bool bPlayed = Simulate(Definition, Settings, Balance, Problems);
	return Text + (bPlayed ? FromCore(ToText(Balance)) : FString()) + AllOf(Problems);
}
}
