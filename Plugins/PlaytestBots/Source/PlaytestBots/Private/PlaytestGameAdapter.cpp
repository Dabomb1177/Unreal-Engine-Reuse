#include "PlaytestGameAdapter.h"

#include "AIController.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Character.h"
#include "GameFramework/Controller.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerState.h"
#include "InputAction.h"
#include "Navigation/PathFollowingComponent.h"
#include "PlaytestInput.h"
#include "PlaytestSettings.h"
#include "UObject/Class.h"

namespace
{
const FPlaytestButtonRule* RuleFor(EPlaytestButton Button)
{
	for (const FPlaytestButtonRule& Rule : GetDefault<UPlaytestSettings>()->Buttons)
	{
		if (Rule.Button == Button)
		{
			return &Rule;
		}
	}
	return nullptr;
}

bool CallFirst(APawn* Pawn, const TArray<FName>& Names)
{
	UObject* Owner = nullptr;
	UFunction* Function = PlaytestBots::FindFunctionOnParts(Pawn, Names, Owner);
	if (Function)
	{
		Owner->ProcessEvent(Function, nullptr);
	}
	return Function != nullptr;
}
}

void UPlaytestGameAdapter::PostInitProperties()
{
	Super::PostInitProperties();
	if (HasAnyFlags(RF_ClassDefaultObject))
	{
		return;
	}
	const UPlaytestSettings& Settings = *GetDefault<UPlaytestSettings>();
	Health.SetNames(Settings.HealthNames);
	MaxHealth.SetNames(Settings.MaxHealthNames);
	Ammo.SetNames(Settings.AmmoNames);
	MaxAmmo.SetNames(Settings.MaxAmmoNames);
	Dead.SetNames(Settings.DeadNames);
	Down.SetNames(Settings.DownNames);
	EnemyHealth.SetNames(Settings.HealthNames);
	EnemyDead.SetNames(Settings.DeadNames);
	Stage.SetNames(Settings.StageNames);
}

UWorld* UPlaytestGameAdapter::GetWorld() const
{
	// Overridden so that Blueprint subclasses offer nodes that need a world.
	return HasAnyFlags(RF_ClassDefaultObject) || !GetOuter() ? nullptr : GetOuter()->GetWorld();
}

float UPlaytestGameAdapter::ShareOf(FPlaytestValue& Value, FPlaytestValue& Maximum, double& Highest, const AActor* Actor, float IfUnknown)
{
	const TOptional<double> Now = Value.Read(Actor);
	if (!Now.IsSet())
	{
		return IfUnknown;
	}
	double Full = Maximum.Read(Actor).Get(0.);
	if (Full <= 0.)
	{
		Highest = FMath::Max(Highest, Now.GetValue());
		Full = Highest;
	}
	return Full > 0. ? float(FMath::Clamp(Now.GetValue() / Full, 0., 1.)) : 0.f;
}

FPlaytestPlayer UPlaytestGameAdapter::DescribePlayer_Implementation(APawn* Pawn)
{
	FPlaytestPlayer Result;
	bAskedHealth = true;
	Result.Health = ShareOf(Health, MaxHealth, HighestHealth, Pawn, 1.f);
	Result.Ammo = ShareOf(Ammo, MaxAmmo, HighestAmmo, Pawn, 1.f);
	Result.bDown = Down.Read(Pawn).Get(0.) > 0.;
	Result.bAlive = !Result.bDown && Result.Health > 0.f && Dead.Read(Pawn).Get(0.) <= 0.;
	return Result;
}

bool UPlaytestGameAdapter::IsEnemy_Implementation(APawn* Pawn)
{
	const UPlaytestSettings& Settings = *GetDefault<UPlaytestSettings>();
	if (Settings.EnemyClasses.IsEmpty())
	{
		// Clients do not know the controllers of others.
		return !Pawn->GetPlayerState() && (Pawn->GetController() || !Pawn->HasAuthority());
	}
	for (const TSoftClassPtr<APawn>& Class : Settings.EnemyClasses)
	{
		if (Class.Get() && Pawn->IsA(Class.Get()))
		{
			return true;
		}
	}
	return false;
}

void UPlaytestGameAdapter::GatherThreats_Implementation(TArray<FPlaytestThreat>& Threats)
{
	const UPlaytestSettings& Settings = *GetDefault<UPlaytestSettings>();
	for (TActorIterator<APawn> It(GetWorld()); It; ++It)
	{
		APawn* Pawn = *It;
		// Pooled enemies wait hidden or without collision.
		if (Pawn->IsHidden() || !Pawn->GetActorEnableCollision() || !IsEnemy(Pawn) || EnemyHealth.Read(Pawn).Get(1.) <= 0. || EnemyDead.Read(Pawn).Get(0.) > 0.)
		{
			continue;
		}
		const AAIController* Mind = Cast<AAIController>(Pawn->GetController());
		FPlaytestThreat& Threat = Threats.AddDefaulted_GetRef();
		Threat.Actor = Pawn;
		Threat.Reach = Settings.EnemyReach;
		Threat.bHunting = Settings.bEnemiesAlwaysHunt || (Mind && Mind->GetMoveStatus() == EPathFollowingStatus::Moving);
	}
	Enemies = Threats.Num();
}

void UPlaytestGameAdapter::GatherInterests_Implementation(TArray<FPlaytestInterest>& Interests)
{
	const UPlaytestSettings& Settings = *GetDefault<UPlaytestSettings>();
	for (TActorIterator<AActor> It(GetWorld()); It; ++It)
	{
		for (const FPlaytestInterestRule& Rule : Settings.Interests)
		{
			if ((!Rule.Tag.IsNone() && It->ActorHasTag(Rule.Tag)) || (Rule.Class.Get() && It->IsA(Rule.Class.Get())))
			{
				FPlaytestInterest& Interest = Interests.AddDefaulted_GetRef();
				Interest.Actor = *It;
				Interest.Kind = Rule.Kind;
				Interest.Worth = Rule.Worth;
				break;
			}
		}
	}
}

FPlaytestProgress UPlaytestGameAdapter::GetProgress_Implementation()
{
	FPlaytestProgress Result;
	const UWorld* World = GetWorld();
	const AGameStateBase* Game = World ? World->GetGameState() : nullptr;
	TOptional<double> Now = Stage.Read(Game);
	if (!Now.IsSet() && World)
	{
		Now = Stage.Read(World->GetAuthGameMode());
	}
	if (!Now.IsSet() || !Game)
	{
		return Result;
	}
	double Score = 0.;
	for (const APlayerState* Player : Game->PlayerArray)
	{
		Score += Player ? Player->GetScore() : 0.f;
	}
	// Points are spent as well as earned, so what counts is that something changed.
	Achievements += Now.GetValue() != LastStage || Score != LastScore || Enemies != LastEnemies;
	LastStage = Now.GetValue();
	LastScore = Score;
	LastEnemies = Enemies;
	Result.Progress = Achievements;
	Result.Stage = FMath::RoundToInt(LastStage);
	return Result;
}

void UPlaytestGameAdapter::Move_Implementation(APawn* Pawn, FVector Direction)
{
	Pawn->AddMovementInput(Direction);
}

void UPlaytestGameAdapter::Look_Implementation(APawn* Pawn, FRotator Rotation)
{
	if (AController* Controller = Pawn->GetController())
	{
		Controller->SetControlRotation(Rotation);
	}
}

void UPlaytestGameAdapter::PressButton_Implementation(APawn* Pawn, EPlaytestButton Button, bool bFirst)
{
	Pressed.Add(Button);
	if (const FPlaytestButtonRule* Rule = RuleFor(Button))
	{
		if (!bFirst && Held.ContainsByPredicate([&](const FHeld& Each) { return Each.Pawn == Pawn && Each.Button == Button; }))
		{
			return;
		}
		if (const UInputAction* Action = bFirst ? PlaytestBots::FindAction(*Pawn, *Rule) : nullptr)
		{
			Held.Add({Pawn, Button, Action});
			Working.Add(Button);
			return;
		}
		UObject* Owner = nullptr;
		if (!bFirst && PlaytestBots::FindFunctionOnParts(Pawn, Rule->Release, Owner))
		{
			return;
		}
		if (CallFirst(Pawn, Rule->Press))
		{
			Working.Add(Button);
			return;
		}
	}
	ACharacter* Character = Cast<ACharacter>(Pawn);
	if (!Character)
	{
		return;
	}
	if (Button == EPlaytestButton::Jump && (bFirst || Character->CanJump()))
	{
		Character->Jump();
	}
	else if (Button == EPlaytestButton::Crouch && bFirst)
	{
		Character->Crouch();
	}
}

void UPlaytestGameAdapter::ReleaseButton_Implementation(APawn* Pawn, EPlaytestButton Button)
{
	if (Held.RemoveAll([&](const FHeld& Each) { return Each.Pawn == Pawn && Each.Button == Button; }) > 0)
	{
		return;
	}
	if (const FPlaytestButtonRule* Rule = RuleFor(Button); Rule && CallFirst(Pawn, Rule->Release))
	{
		return;
	}
	ACharacter* Character = Cast<ACharacter>(Pawn);
	if (Character && Button == EPlaytestButton::Jump)
	{
		Character->StopJumping();
	}
	else if (Character && Button == EPlaytestButton::Crouch)
	{
		Character->UnCrouch();
	}
}

void UPlaytestGameAdapter::HoldActions()
{
	Held.RemoveAll([](const FHeld& Each) { return !Each.Pawn.IsValid() || !Each.Action.IsValid(); });
	for (const FHeld& Each : Held)
	{
		PlaytestBots::HoldAction(*Each.Pawn.Get(), *Each.Action.Get());
	}
}

void UPlaytestGameAdapter::Respawn_Implementation(AController* Player)
{
	const UWorld* World = GetWorld();
	AGameModeBase* Mode = World ? World->GetAuthGameMode() : nullptr;
	if (!Mode)
	{
		return;
	}
	if (APawn* Old = Player->GetPawn())
	{
		Player->UnPossess();
		Old->Destroy();
	}
	Mode->RestartPlayer(Player);
}

void UPlaytestGameAdapter::PrepareReplays_Implementation()
{
}

FString UPlaytestGameAdapter::DescribeSources() const
{
	const auto Name = [](const FPlaytestValue& Value) { return Value.GetSource().IsEmpty() ? FString(TEXT("NOT FOUND")) : Value.GetSource(); };
	FString Useless;
	for (const EPlaytestButton Each : Pressed)
	{
		if (Each != EPlaytestButton::Jump && Each != EPlaytestButton::Crouch && !Working.Contains(Each)) // Every character can jump and crouch.
		{
			Useless += TEXT("; does nothing: ") + StaticEnum<EPlaytestButton>()->GetNameStringByValue(int64(Each));
		}
	}
	return FString::Printf(TEXT("health: %s; maximum: %s; ammunition: %s; dead: %s; down: %s; health of enemies: %s; stage: %s"), *Name(Health), *Name(MaxHealth), *Name(Ammo), *Name(Dead), *Name(Down), *Name(EnemyHealth), *Name(Stage)) + Useless;
}

void UPlaytestGameAdapter::DescribeGaps(TMap<FString, FString>& Gaps) const
{
	if (bAskedHealth && Health.GetSource().IsEmpty())
	{
		Gaps.Add(TEXT("no-health"), TEXT("No health was found on the bots, so they look unharmed until they are gone. Unfair damage was not judged, and whether enemies hurt them is unknown. Add the name of the property, attribute or function to HealthNames."));
	}
	const auto Useless = [this](EPlaytestButton Button) { return Pressed.Contains(Button) && !Working.Contains(Button); };
	if (Useless(EPlaytestButton::Fire))
	{
		Gaps.Add(TEXT("no-fire"), TEXT("Pressing fire did nothing: the bots could not fight back, so deaths, difficulty and rounds that never end say nothing about the game. Set the input action or the function for Fire in Buttons."));
	}
	if (Useless(EPlaytestButton::Interact))
	{
		Gaps.Add(TEXT("no-interact"), TEXT("Pressing interact did nothing: the bots opened, bought and picked up nothing, and helped nobody up. Set the input action or the function for Interact in Buttons."));
	}
}
