#include "PlaytestSettings.h"

#include "PlaytestGameAdapter.h"

UPlaytestSettings::UPlaytestSettings()
	: HealthNames{TEXT("Health"), TEXT("CurrentHealth"), TEXT("HP")}
	, MaxHealthNames{TEXT("MaxHealth"), TEXT("MaximumHealth"), TEXT("MaxHP")}
	, AmmoNames{TEXT("Ammo"), TEXT("CurrentAmmo"), TEXT("AmmoCount"), TEXT("ReserveAmmo")}
	, MaxAmmoNames{TEXT("MaxAmmo"), TEXT("MaximumAmmo"), TEXT("MaxReserveAmmo")}
	, DeadNames{TEXT("bIsDead"), TEXT("bDead"), TEXT("IsDead"), TEXT("Dead")}
	, DownNames{TEXT("bIsDowned"), TEXT("bDowned"), TEXT("bIsDown"), TEXT("IsDowned"), TEXT("Downed")}
	, StageNames{TEXT("Round"), TEXT("CurrentRound"), TEXT("RoundNumber"), TEXT("Wave"), TEXT("CurrentWave"), TEXT("WaveNumber"), TEXT("Info.Round")}
{
	const auto AddButton = [this](EPlaytestButton Button, TArray<FName> ActionNames, TArray<FName> Press, TArray<FName> Release)
	{
		FPlaytestButtonRule& Rule = Buttons.AddDefaulted_GetRef();
		Rule.Button = Button;
		Rule.ActionNames = MoveTemp(ActionNames);
		Rule.Press = MoveTemp(Press);
		Rule.Release = MoveTemp(Release);
	};
	AddButton(EPlaytestButton::Sprint, {TEXT("Sprint"), TEXT("Run")}, {TEXT("StartSprint"), TEXT("BeginSprint"), TEXT("SprintStart")}, {TEXT("StopSprint"), TEXT("EndSprint"), TEXT("SprintStop")});
	AddButton(EPlaytestButton::Fire, {TEXT("Fire"), TEXT("Shoot"), TEXT("Attack"), TEXT("PrimaryFire"), TEXT("PrimaryAttack")}, {TEXT("StartFire"), TEXT("BeginFire"), TEXT("StartFiring"), TEXT("Fire"), TEXT("Attack")}, {TEXT("StopFire"), TEXT("EndFire"), TEXT("StopFiring")});
	AddButton(EPlaytestButton::Interact, {TEXT("Interact"), TEXT("Use")}, {TEXT("StartInteract"), TEXT("BeginInteract"), TEXT("Interact"), TEXT("Use")}, {TEXT("StopInteract"), TEXT("EndInteract")});
	AddButton(EPlaytestButton::Reload, {TEXT("Reload")}, {TEXT("StartReload"), TEXT("Reload")}, {});

	const auto AddInterest = [this](const TCHAR* Tag, EPlaytestInterest Kind, float Worth)
	{
		FPlaytestInterestRule& Rule = Interests.AddDefaulted_GetRef();
		Rule.Tag = Tag;
		Rule.Kind = Kind;
		Rule.Worth = Worth;
	};
	AddInterest(TEXT("PlaytestHeal"), EPlaytestInterest::Heal, 1.f);
	AddInterest(TEXT("PlaytestAmmo"), EPlaytestInterest::Ammo, 1.f);
	AddInterest(TEXT("PlaytestUpgrade"), EPlaytestInterest::Upgrade, 0.6f);
	AddInterest(TEXT("PlaytestObjective"), EPlaytestInterest::Objective, 0.6f);
}
