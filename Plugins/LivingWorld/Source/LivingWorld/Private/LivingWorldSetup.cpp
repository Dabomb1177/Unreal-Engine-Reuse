#include "LivingWorldSetup.h"

#include "LivingWorldConvert.h"
#include "Misc/Guid.h"

namespace
{
int32 IndexByName(const auto& List, const FString& Name)
{
	return Name.IsEmpty() ? INDEX_NONE : List.IndexOfByPredicate([&Name](const auto& Item) { return Item.Name == Name; });
}
}

reuse::livingworld::Setup LivingWorld::ToCore(const ULivingWorldSetup& Asset)
{
	namespace core = reuse::livingworld;
	core::Setup Out;
	Out.Seed = uint32(Asset.Seed);
	Out.FactionCount = Asset.FactionCount;
	Out.RegionCount = Out.MoreRegions = Asset.MoreRegions;
	Out.PeoplePerRegion = Asset.PeoplePerRegion;
	Out.HistoryDays = Asset.HistoryDays;
	const FLivingWorldTuning& Tuning = Asset.Tuning;
	Out.Tuning.Aggression = Tuning.Aggression;
	Out.Tuning.Trade = Tuning.Trade;
	Out.Tuning.Calamities = Tuning.Calamities;
	Out.Tuning.Resistance = Tuning.Resistance;
	Out.Tuning.RumourSpeed = Tuning.RumourSpeed;
	Out.Tuning.RumourError = Tuning.RumourError;
	Out.Tuning.DaysPerYear = Tuning.DaysPerYear;
	for (const FLivingWorldRegionSetup& Region : Asset.Regions)
	{
		core::RegionSetup& New = Out.Regions.emplace_back();
		New.Name = FromText(Region.Name);
		New.X = int32(FMath::Clamp(Region.Position.X, -1.e8, 1.e8));
		New.Y = int32(FMath::Clamp(Region.Position.Y, -1.e8, 1.e8));
		New.People = Region.People;
		New.Owner = IndexByName(Asset.Factions, Region.Owner);
		for (const auto& [Good, Amount] : Region.Output)
		{
			if (size_t(Good) < New.Yield.size())
			{
				New.Yield[size_t(Good)] = Amount;
			}
		}
	}
	for (const FLivingWorldRoadSetup& Road : Asset.Roads)
	{
		Out.Roads.push_back({IndexByName(Asset.Regions, Road.From), IndexByName(Asset.Regions, Road.To), Road.Hours});
	}
	for (const FLivingWorldFactionSetup& Faction : Asset.Factions)
	{
		core::FactionSetup& New = Out.Factions.emplace_back();
		New.Name = FromText(Faction.Name);
		New.LeaderName = FromText(Faction.Leader);
		New.Capital = IndexByName(Asset.Regions, Faction.Capital);
		New.RandomNature = Faction.bRandomCharacter;
		New.Nature = {Faction.Aggression, Faction.Greed, Faction.Honour, Faction.Caution, Faction.Kindness};
	}
	return Out;
}

void ULivingWorldSetup::Generate()
{
	Modify();
	namespace core = reuse::livingworld;
	core::Setup Wanted = LivingWorld::ToCore(*this);
	Wanted.Seed = Seed ? uint32(Seed) : FGuid::NewGuid().A;
	Wanted.HistoryDays = 0;
	const core::World Made(Wanted);
	const core::State& State = Made.Get();
	Factions.Reset();
	for (const core::Faction& Faction : State.Factions)
	{
		FLivingWorldFactionSetup& New = Factions.AddDefaulted_GetRef();
		New.Name = LivingWorld::ToText(Faction.Name);
		New.Capital = LivingWorld::ToText(State.Regions[size_t(Faction.Capital)].Name);
		New.bRandomCharacter = false;
		if (const core::Person* Leader = Made.FindPerson(Faction.Leader))
		{
			New.Leader = LivingWorld::ToText(Leader->Name);
			New.Aggression = Leader->Nature.Aggression;
			New.Greed = Leader->Nature.Greed;
			New.Honour = Leader->Nature.Honour;
			New.Caution = Leader->Nature.Caution;
			New.Kindness = Leader->Nature.Kindness;
		}
	}
	Regions.Reset();
	for (const core::Region& Region : State.Regions)
	{
		FLivingWorldRegionSetup& New = Regions.AddDefaulted_GetRef();
		New.Name = LivingWorld::ToText(Region.Name);
		New.Position = FVector2D(Region.X, Region.Y);
		New.People = int32(Region.People + Region.Soldiers);
		New.Owner = Region.Owner == core::kNone ? FString() : LivingWorld::ToText(State.Factions[size_t(Region.Owner)].Name);
		for (size_t Good = 0; Good < Region.Yield.size(); ++Good)
		{
			New.Output.Add(ELivingWorldGood(Good), Region.Yield[Good]);
		}
	}
	Roads.Reset();
	for (const core::Road& Road : State.Roads)
	{
		FLivingWorldRoadSetup& New = Roads.AddDefaulted_GetRef();
		New.From = LivingWorld::ToText(State.Regions[size_t(Road.A)].Name);
		New.To = LivingWorld::ToText(State.Regions[size_t(Road.B)].Name);
		New.Hours = Road.Hours;
	}
	MoreRegions = 0;
	MarkPackageDirty();
}
