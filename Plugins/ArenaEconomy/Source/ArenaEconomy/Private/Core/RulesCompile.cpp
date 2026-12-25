#include "Core/Rules.h"

#include <algorithm>
#include <cmath>

namespace reuse::arenaeconomy
{
namespace
{
constexpr std::size_t LongestName = 200; // actors in level instances have long names
}

/** Turns a Definition into Rules and collects everything that is wrong with it. */
class Rules::Compiler
{
public:
	Compiler(Rules& InTarget, std::vector<std::string>& InProblems) : R(InTarget), D(InTarget.Def), Problems(InProblems) {}

	void Run()
	{
		NormalizeNames();
		List(Table::Variables, D.Variables, "variable");
		List(Table::Zones, D.Zones, "zone");
		List(Table::Doors, D.Doors, "door");
		List(Table::Stats, D.Stats, "stat");
		List(Table::Slots, D.Slots, "slot");
		List(Table::Items, D.Items, "item");
		List(Table::Offers, D.Offers, "offer");
		List(Table::Boxes, D.Boxes, "box");
		List(Table::Earnings, D.Earnings, "earning");
		Settings();
		// Everything that may be declared by use comes before the first formula.
		Doors();
		Boxes();
		Effects();
		if (!D.Zones.empty() && std::none_of(D.Zones.begin(), D.Zones.end(), [](const ZoneDef& Z) { return Z.bStart; }))
		{
			D.Zones.front().bStart = true;
		}
		Numbers();
		Items();
		Formulas();
	}

private:
	void Fail(const char* Kind, const std::string& Id, const std::string& Message)
	{
		Problems.push_back(std::string(Kind) + " '" + Id + "': " + Message);
	}

	void NormalizeNames()
	{
		const auto Fix = [](std::string& Name) { Name = Lower(Name); };
		for (VariableDef& V : D.Variables) { Fix(V.Id); }
		for (ZoneDef& Z : D.Zones) { Fix(Z.Id); }
		for (DoorDef& Door : D.Doors) { Fix(Door.Id); Fix(Door.From); Fix(Door.To); }
		for (StatDef& S : D.Stats) { Fix(S.Id); }
		for (SlotDef& S : D.Slots) { Fix(S.Id); Fix(S.PlacesStat); }
		for (ItemDef& I : D.Items)
		{
			Fix(I.Id);
			Fix(I.Slot);
			for (ModifierDef& M : I.Modifiers) { Fix(M.Stat); Fix(M.Exclusive); }
		}
		for (OfferDef& O : D.Offers)
		{
			Fix(O.Id);
			std::for_each(O.Zones.begin(), O.Zones.end(), Fix);
			for (EffectDef& E : O.Effects) { Fix(E.Target); }
		}
		for (BoxDef& B : D.Boxes)
		{
			Fix(B.Id);
			for (BoxEntryDef& E : B.Entries) { Fix(E.Item); }
			for (BoxPlaceDef& P : B.Places) { Fix(P.Id); Fix(P.Zone); }
		}
		for (EarnDef& E : D.Earnings) { Fix(E.Id); Fix(E.Tag); }
	}

	bool IsName(const std::string& Name) const
	{
		return !Name.empty() && Name.size() <= LongestName && std::none_of(Name.begin(), Name.end(), [](char C)
		{
			return static_cast<unsigned char>(C) < ' ' || C == '\'';
		});
	}

	template <class T> void List(Table In, const std::vector<T>& Things, const char* Kind)
	{
		Names& Known = R.Index[std::size_t(In)];
		Known.clear();
		if (Things.size() > 4096)
		{
			Problems.push_back(std::string("more than 4096 of kind ") + Kind);
			return;
		}
		for (std::size_t N = 0; N < Things.size(); ++N)
		{
			if (!IsName(Things[N].Id))
			{
				Fail(Kind, Things[N].Id, "a name needs 1 to 200 characters and no quotes");
			}
			else if (!Known.emplace(Things[N].Id, std::int32_t(N)).second)
			{
				Fail(Kind, Things[N].Id, "is defined twice");
			}
		}
	}

	/** The index of a named thing, which is created with default settings when it does not exist yet. */
	template <class T> std::int32_t Declare(Table In, std::vector<T>& Things, const std::string& Name, const char* Kind)
	{
		const std::int32_t Found = R.FindIn(In, Name);
		if (Found >= 0)
		{
			return Found;
		}
		if (!IsName(Name))
		{
			Fail(Kind, Name, "a name needs 1 to 200 characters and no quotes");
			return -1;
		}
		T Added{};
		Added.Id = Name;
		Things.push_back(std::move(Added));
		R.Index[std::size_t(In)].emplace(Name, std::int32_t(Things.size()) - 1);
		return std::int32_t(Things.size()) - 1;
	}

	std::int32_t Zone(const std::string& Name) { return Name.empty() ? -1 : Declare(Table::Zones, D.Zones, Name, "zone"); }

	/** Clamps quietly where any value has an obvious meaning, and refuses what cannot be a number. */
	void Number(const char* Kind, const std::string& Id, const char* Field, double& Value, double Lowest, double Highest)
	{
		if (!std::isfinite(Value))
		{
			Fail(Kind, Id, std::string(Field) + " is not a finite number");
			Value = Lowest;
		}
		else if (Value < Lowest || Value > Highest)
		{
			Fail(Kind, Id, std::string(Field) + " is out of range");
		}
	}

	template <class T> void Whole(const char* Kind, const std::string& Id, const char* Field, T Value, std::int64_t Lowest, std::int64_t Highest)
	{
		if (std::int64_t(Value) < Lowest || std::int64_t(Value) > Highest)
		{
			Fail(Kind, Id, std::string(Field) + " is out of range");
		}
	}

	void Settings()
	{
		SettingsDef& S = D.Settings;
		Whole("settings", "", "MostPoints", S.MostPoints, 1, HighestPoints);
		Whole("settings", "", "StartingPoints", S.StartingPoints, 0, S.MostPoints);
		Number("settings", "", "RequestsPerSecond", S.RequestsPerSecond, 0.01, 1000);
		Whole("settings", "", "RequestBurst", S.RequestBurst, 1, 1000);
		Whole("settings", "", "RememberedPlayers", S.RememberedPlayers, 1, 256);
		Whole("settings", "", "RememberedTargets", S.RememberedTargets, 1, 65536);
	}

	void Doors()
	{
		R.Doors.clear();
		for (std::size_t N = 0; N < D.Doors.size(); ++N)
		{
			const DoorDef Door = D.Doors[N];
			if (Door.From.empty() != Door.To.empty())
			{
				Fail("door", Door.Id, "needs both From and To, or neither");
			}
			R.Doors.push_back({Zone(Door.From), Zone(Door.To)});
		}
	}

	void Boxes()
	{
		R.Boxes.clear();
		for (BoxDef& B : D.Boxes)
		{
			Rules::Box Box;
			if (B.Entries.empty() || B.Entries.size() > 1000)
			{
				Fail("box", B.Id, "needs 1 to 1000 entries");
			}
			for (const BoxEntryDef& E : B.Entries)
			{
				const std::int32_t Item = Declare(Table::Items, D.Items, E.Item, "item");
				if (std::find(Box.Items.begin(), Box.Items.end(), Item) != Box.Items.end())
				{
					Fail("box", B.Id, "'" + E.Item + "' is listed twice");
				}
				Whole("box", B.Id, "Weight", E.Weight, 0, 1'000'000);
				Box.Items.push_back(Item);
			}
			if (B.Places.empty())
			{
				B.Places.push_back({B.Id, ""});
			}
			for (std::size_t N = 0; N < B.Places.size(); ++N)
			{
				Box.PlaceZones.push_back(Zone(B.Places[N].Zone));
				if (!IsName(B.Places[N].Id) || std::any_of(B.Places.begin(), B.Places.begin() + std::ptrdiff_t(N), [&](const BoxPlaceDef& P) { return P.Id == B.Places[N].Id; }))
				{
					Fail("box", B.Id, "every place needs a name of its own");
				}
			}
			Number("box", B.Id, "SpinSeconds", B.SpinSeconds, 0, 3600);
			Number("box", B.Id, "OwnerSeconds", B.OwnerSeconds, 0, 3600);
			Number("box", B.Id, "TeamSeconds", B.TeamSeconds, 0, 3600);
			Number("box", B.Id, "MoveSeconds", B.MoveSeconds, 0, 3600);
			Number("box", B.Id, "MoveChance", B.MoveChance, 0, 1);
			Whole("box", B.Id, "MoveAfter", B.MoveAfter, 0, 1'000'000);
			Whole("box", B.Id, "LuckAfter", B.LuckAfter, 0, 1'000'000);
			Whole("box", B.Id, "SureAfter", B.SureAfter, 0, 1'000'000);
			if (B.OwnerSeconds + B.TeamSeconds <= 0)
			{
				Fail("box", B.Id, "OwnerSeconds and TeamSeconds leave no time to take the item");
			}
			R.Boxes.push_back(std::move(Box));
		}
	}

	void Effects()
	{
		R.Offers.clear();
		for (OfferDef& O : D.Offers)
		{
			Rules::Offer Offer;
			for (const EffectDef& E : O.Effects)
			{
				Rules::Effect Effect{E.Kind, -1, E.Amount, E.Seconds};
				if (!std::isfinite(E.Amount) || !std::isfinite(E.Seconds) || E.Seconds < 0 || E.Seconds > 86400)
				{
					Fail("offer", O.Id, "an effect has a number that is out of range");
				}
				switch (E.Kind)
				{
				case EffectKind::GiveItem:
				case EffectKind::GiveItemToTeam:
				case EffectKind::TakeItem:
					Effect.Target = Declare(Table::Items, D.Items, E.Target, "item");
					if (E.Amount < 1 || E.Amount > 1000 || E.Amount != std::floor(E.Amount))
					{
						Fail("offer", O.Id, "an item amount must be a whole number from 1 to 1000");
					}
					break;
				case EffectKind::UpgradeHeld:
					Effect.Target = E.Target.empty() ? -1 : R.FindIn(Table::Slots, E.Target);
					if (!E.Target.empty() && Effect.Target < 0)
					{
						Fail("offer", O.Id, "there is no slot called '" + E.Target + "'");
					}
					break;
				case EffectKind::OpenDoor:
				{
					const std::size_t Known = D.Doors.size();
					Effect.Target = Declare(Table::Doors, D.Doors, E.Target, "door");
					R.Doors.resize(D.Doors.size());
					if (Effect.Target >= 0 && std::size_t(Effect.Target) < Known && O.Zones.empty())
					{
						const Rules::Door& Door = R.Doors[std::size_t(Effect.Target)];
						AddZone(Offer, Door.From);
						AddZone(Offer, D.Doors[std::size_t(Effect.Target)].bOneWay ? -1 : Door.To);
					}
					break;
				}
				case EffectKind::SetVariable:
				case EffectKind::AddVariable:
					Effect.Target = Declare(Table::Variables, D.Variables, E.Target, "variable");
					if (E.Kind == EffectKind::AddVariable && E.Seconds > 0)
					{
						Fail("offer", O.Id, "only SetVariable can end after some seconds");
					}
					break;
				case EffectKind::RollBox:
					Effect.Target = R.FindIn(Table::Boxes, E.Target);
					if (Effect.Target < 0 || Offer.Box >= 0)
					{
						Fail("offer", O.Id, Effect.Target < 0 ? "there is no box called '" + E.Target + "'" : "can only roll one box");
						break;
					}
					Offer.Box = Effect.Target;
					if (O.Zones.empty())
					{
						AddZone(Offer, R.Boxes[std::size_t(Offer.Box)].PlaceZones.front()); // it cannot move before it was used there
					}
					break;
				default: Fail("offer", O.Id, "an effect is of no known kind"); break;
				}
				if (O.bShared && (E.Kind == EffectKind::TakeItem || E.Kind == EffectKind::UpgradeHeld || E.Kind == EffectKind::RollBox))
				{
					Fail("offer", O.Id, "a shared offer cannot take an item, upgrade one or roll a box");
				}
				Offer.Effects.push_back(Effect);
			}
			if (O.Effects.empty())
			{
				Fail("offer", O.Id, "has no effects");
			}
			for (const std::string& Name : O.Zones)
			{
				AddZone(Offer, Zone(Name));
			}
			Number("offer", O.Id, "PlayerCooldown", O.PlayerCooldown, 0, 86400);
			Number("offer", O.Id, "TeamCooldown", O.TeamCooldown, 0, 86400);
			Whole("offer", O.Id, "Stock", O.Stock, 0, 1'000'000);
			Whole("offer", O.Id, "LimitPerPlayer", O.LimitPerPlayer, 0, 1'000'000);
			Whole("offer", O.Id, "LimitPerTeam", O.LimitPerTeam, 0, 1'000'000);
			R.Offers.push_back(std::move(Offer));
		}
	}

	static void AddZone(Rules::Offer& Offer, std::int32_t Index)
	{
		if (Index >= 0 && std::find(Offer.Zones.begin(), Offer.Zones.end(), Index) == Offer.Zones.end())
		{
			Offer.Zones.push_back(Index);
		}
	}

	void Numbers()
	{
		for (VariableDef& V : D.Variables)
		{
			Number("variable", V.Id, "Lowest", V.Lowest, -1e9, 1e9);
			Number("variable", V.Id, "Highest", V.Highest, V.Lowest, 1e9);
			Number("variable", V.Id, "Start", V.Start, V.Lowest, V.Highest);
		}
		for (StatDef& S : D.Stats)
		{
			Number("stat", S.Id, "Lowest", S.Lowest, -1e9, 1e9);
			Number("stat", S.Id, "Highest", S.Highest, S.Lowest, 1e9);
			Number("stat", S.Id, "Base", S.Base, S.Lowest, S.Highest);
		}
		for (EarnDef& E : D.Earnings)
		{
			Number("earning", E.Id, "MinSeconds", E.MinSeconds, 0, 86400);
			Number("earning", E.Id, "AssistShare", E.AssistShare, 0, 1);
			Number("earning", E.Id, "AssistSeconds", E.AssistSeconds, 0, 86400);
			Whole("earning", E.Id, "MostPerTarget", E.MostPerTarget, 0, 65535);
			Whole("earning", E.Id, "MostPointsPerRound", E.MostPointsPerRound, 0, HighestPoints);
		}
	}

	void Items()
	{
		R.Slots.clear();
		for (const SlotDef& S : D.Slots)
		{
			Rules::Slot Slot;
			Slot.PlacesStat = S.PlacesStat.empty() ? -1 : R.FindIn(Table::Stats, S.PlacesStat);
			if (!S.PlacesStat.empty() && Slot.PlacesStat < 0)
			{
				Fail("slot", S.Id, "there is no stat called '" + S.PlacesStat + "'");
			}
			Whole("slot", S.Id, "Places", S.Places, 0, 1000);
			R.Slots.push_back(std::move(Slot));
		}
		const auto IsForPlaces = [this](const ModifierDef& M)
		{
			return std::any_of(D.Slots.begin(), D.Slots.end(), [&M](const SlotDef& S) { return S.PlacesStat == M.Stat; });
		};
		R.Items.clear();
		R.Modifiers.assign(D.Stats.size(), {});
		for (std::size_t N = 0; N < D.Items.size(); ++N)
		{
			ItemDef& I = D.Items[N];
			Whole("item", I.Id, "MostPerPlayer", I.MostPerPlayer, 1, 1000);
			Whole("item", I.Id, "MostPerTeam", I.MostPerTeam, 0, 1000);
			Whole("item", I.Id, "HighestLevel", I.HighestLevel, 1, 1000);
			Whole("item", I.Id, "StartCount", I.StartCount, 0, I.MostPerPlayer);
			if (I.StartCount > 0 && I.MostPerTeam > 0)
			{
				Fail("item", I.Id, "everyone starts with it, so it cannot have a limit for the team");
			}
			Number("item", I.Id, "Power", I.Power, 0, 1e9);
			Rules::Item Item;
			Item.Most = I.MostPerTeam > 0 ? std::min(I.MostPerPlayer, I.MostPerTeam) : I.MostPerPlayer;
			Item.Slot = I.Slot.empty() ? -1 : R.FindIn(Table::Slots, I.Slot);
			if (Item.Slot >= 0)
			{
				R.Slots[std::size_t(Item.Slot)].Items.push_back(std::int32_t(N));
			}
			else if (!I.Slot.empty())
			{
				Fail("item", I.Id, "there is no slot called '" + I.Slot + "'");
			}
			for (ModifierDef& M : I.Modifiers)
			{
				if (IsForPlaces(M))
				{
					Item.bGivesPlaces = true;
					Item.bCanTakePlaces |= M.Value < 0 || M.How == Stacking::Multiply || M.How == Stacking::Set;
				}
				Number("item", I.Id, "Value of a modifier", M.Value, -1e6, 1e6);
				Number("item", I.Id, "PerLevel of a modifier", M.PerLevel, -1e6, 1e6);
				const std::int32_t Stat = R.FindIn(Table::Stats, M.Stat);
				if (Stat < 0)
				{
					Fail("item", I.Id, "there is no stat called '" + M.Stat + "'");
				}
				else
				{
					R.Modifiers[std::size_t(Stat)].push_back({std::int32_t(N), M});
				}
			}
			R.Items.push_back(Item);
		}
		const Buyer New = R.NewBuyer();
		for (std::size_t S = 0; S < R.Slots.size(); ++S)
		{
			const auto Has = [&New](std::int32_t I) { return New.Items[std::size_t(I)].Count > 0; };
			if (std::count_if(R.Slots[S].Items.begin(), R.Slots[S].Items.end(), Has) > R.Places(New, std::int32_t(S)))
			{
				Fail("slot", D.Slots[S].Id, "it has no place for everything that players start with");
			}
		}
	}

	void Formula(const char* Kind, const std::string& Id, const char* Field, const std::string& Text, Expression& Result)
	{
		std::string Problem;
		if (!R.CompileFormula(Text, Result, Problem))
		{
			Fail(Kind, Id, std::string(Field) + ": " + Problem);
		}
	}

	void Formulas()
	{
		for (std::size_t N = 0; N < D.Offers.size(); ++N)
		{
			Formula("offer", D.Offers[N].Id, "Price", D.Offers[N].Price, R.Offers[N].Price);
			if (!D.Offers[N].Condition.empty())
			{
				Formula("offer", D.Offers[N].Id, "Condition", D.Offers[N].Condition, R.Offers[N].Condition);
			}
		}
		for (std::size_t N = 0; N < D.Boxes.size(); ++N)
		{
			for (const BoxEntryDef& E : D.Boxes[N].Entries)
			{
				Expression Condition;
				if (!E.Condition.empty())
				{
					Formula("box", D.Boxes[N].Id, "Condition", E.Condition, Condition);
				}
				R.Boxes[N].Conditions.push_back(std::move(Condition));
			}
		}
		R.EarnAmounts.assign(D.Earnings.size(), {});
		for (std::size_t N = 0; N < D.Earnings.size(); ++N)
		{
			Formula("earning", D.Earnings[N].Id, "Amount", D.Earnings[N].Amount, R.EarnAmounts[N]);
		}
	}

	Rules& R;
	Definition& D;
	std::vector<std::string>& Problems;
};

bool Rules::Compile(const Definition& From, std::vector<std::string>& Problems)
{
	const std::size_t Before = Problems.size();
	Def = From;
	Compiler(*this, Problems).Run();
	return Problems.size() == Before;
}

bool Rules::CompileFormula(std::string_view Text, Expression& Result, std::string& Problem) const
{
	return Result.Compile(Text, [this](Reading Kind, std::string_view Name) { return Find(Kind, Name); }, Problem);
}

Rules::Table Rules::TableOf(Reading Kind)
{
	switch (Kind)
	{
	case Reading::Owned:
	case Reading::Level:
	case Reading::TeamOwned: return Table::Items;
	case Reading::Bought:
	case Reading::TeamBought: return Table::Offers;
	case Reading::Open: return Table::Doors;
	case Reading::Reachable: return Table::Zones;
	case Reading::Stat: return Table::Stats;
	default: return Table::Variables;
	}
}

std::int32_t Rules::FindIn(Table In, std::string_view Name) const
{
	const Names& Known = Index[std::size_t(In)];
	const auto Found = Known.find(Lower(Name));
	return Found == Known.end() ? -1 : Found->second;
}

std::int32_t Rules::Find(Reading Kind, std::string_view Name) const { return FindIn(TableOf(Kind), Name); }
std::int32_t Rules::FindBox(std::string_view Name) const { return FindIn(Table::Boxes, Name); }
std::int32_t Rules::FindEarning(std::string_view Name) const { return FindIn(Table::Earnings, Name); }
}
