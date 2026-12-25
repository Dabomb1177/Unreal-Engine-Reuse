#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "GameFramework/Pawn.h"
#include "PlaytestGameTypes.h"
#include "PlaytestSettings.generated.h"

class UInputAction;
class UPlaytestGameAdapter;

/** Which actors players want to go to. */
USTRUCT()
struct PLAYTESTBOTS_API FPlaytestInterestRule
{
	GENERATED_BODY()

	/** Actors with this tag... */
	UPROPERTY(EditAnywhere, Category = "Interest")
	FName Tag;

	/** ...or of this class. */
	UPROPERTY(EditAnywhere, Category = "Interest")
	TSoftClassPtr<AActor> Class;

	UPROPERTY(EditAnywhere, Category = "Interest")
	EPlaytestInterest Kind = EPlaytestInterest::Objective;

	/** How much a player wants it. */
	UPROPERTY(EditAnywhere, Category = "Interest", meta = (ClampMin = 0, ClampMax = 1))
	float Worth = 0.6f;
};

/**
 * What a button does in this game. Bots that are local players press the input action, as the device of a person would. Without
 * one, and for bots on a dedicated server or beyond the fourth, a function is called. Functions need UFUNCTION in C++, or are
 * custom events, and take and return nothing.
 */
USTRUCT()
struct PLAYTESTBOTS_API FPlaytestButtonRule
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = "Button")
	EPlaytestButton Button = EPlaytestButton::Interact;

	/** The Enhanced Input action. */
	UPROPERTY(EditAnywhere, Category = "Button")
	TSoftObjectPtr<UInputAction> Action;

	/** Without Action: the first of these the pawn or its controller listens to. Fire stands for assets called Fire, IA_Fire or InputAction_Fire. */
	UPROPERTY(EditAnywhere, Category = "Button")
	TArray<FName> ActionNames;

	/** The first one found on the pawn, its components, its controller or what it carries is called when the button goes down. */
	UPROPERTY(EditAnywhere, Category = "Button")
	TArray<FName> Press;

	/** Likewise when it comes up. Without any, the press is repeated ten times a second while the button is held. */
	UPROPERTY(EditAnywhere, Category = "Button")
	TArray<FName> Release;
};

/**
 * Project Settings > Plugins > Playtest Bots; saved to DefaultGame.ini. The lists of names say where this game keeps its
 * values. Setting a list replaces its defaults.
 */
UCLASS(config = Game, defaultconfig, meta = (DisplayName = "Playtest Bots"))
class PLAYTESTBOTS_API UPlaytestSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	UPlaytestSettings();
	virtual FName GetCategoryName() const override { return TEXT("Plugins"); }

	/** Override its events for whatever the names below cannot express. */
	UPROPERTY(config, EditAnywhere, Category = "Game")
	TSoftClassPtr<UPlaytestGameAdapter> Adapter;

	UPROPERTY(config, EditAnywhere, Category = "Game|Players")
	TArray<FName> HealthNames;

	/** Without one, the highest health seen counts as full. */
	UPROPERTY(config, EditAnywhere, Category = "Game|Players")
	TArray<FName> MaxHealthNames;

	UPROPERTY(config, EditAnywhere, Category = "Game|Players")
	TArray<FName> AmmoNames;

	UPROPERTY(config, EditAnywhere, Category = "Game|Players")
	TArray<FName> MaxAmmoNames;

	UPROPERTY(config, EditAnywhere, Category = "Game|Players")
	TArray<FName> DeadNames;

	/** True while the player is out of action and can be helped up. */
	UPROPERTY(config, EditAnywhere, Category = "Game|Players")
	TArray<FName> DownNames;

	/** Of the round, wave or level number on the game state or the game mode. */
	UPROPERTY(config, EditAnywhere, Category = "Game")
	TArray<FName> StageNames;

	UPROPERTY(config, EditAnywhere, Category = "Game|Players")
	TArray<FPlaytestButtonRule> Buttons;

	/** Seconds after which a dead bot is brought back, if the game has not done so. */
	UPROPERTY(config, EditAnywhere, Category = "Game|Players", meta = (ClampMin = 0, Units = "s"))
	float RespawnSeconds = 10.f;

	/** Pawns that hurt players. Empty: every pawn without a player state that something controls. */
	UPROPERTY(config, EditAnywhere, Category = "Game|Enemies")
	TArray<TSoftClassPtr<APawn>> EnemyClasses;

	/** How far away an enemy can hurt a player, from feet to feet. */
	UPROPERTY(config, EditAnywhere, Category = "Game|Enemies", meta = (ClampMin = 0, Units = "cm"))
	float EnemyReach = 150.f;

	/** On for games where enemies always come for the players, so one that stands still has a problem. Off: only enemies that follow a path count as hunting. */
	UPROPERTY(config, EditAnywhere, Category = "Game|Enemies")
	bool bEnemiesAlwaysHunt = true;

	/** Things players want. Each is also a place that must be reachable. */
	UPROPERTY(config, EditAnywhere, Category = "Game|Places")
	TArray<FPlaytestInterestRule> Interests;

	/** Actors with this tag mark places that must be reachable. So do player starts. */
	UPROPERTY(config, EditAnywhere, Category = "Game|Places")
	FName GoalTag = TEXT("PlaytestGoal");

	/** The typical frame must not take longer. */
	UPROPERTY(config, EditAnywhere, Category = "Findings", meta = (ClampMin = 1, Units = "ms"))
	float FrameBudget = 33.4f;

	/** How long enemies must fail to reach a player before the place counts as a safe spot. */
	UPROPERTY(config, EditAnywhere, Category = "Findings", meta = (ClampMin = 5, Units = "s"))
	float SafeSpotSeconds = 10.f;

	/** How many enemies must fail at the same time. */
	UPROPERTY(config, EditAnywhere, Category = "Findings", meta = (ClampMin = 1))
	int32 SafeSpotEnemies = 2;

	/** How long a hunting enemy must stand still, far from all players, to count as stuck. */
	UPROPERTY(config, EditAnywhere, Category = "Findings", meta = (ClampMin = 5, Units = "s"))
	float EnemyStuckSeconds = 20.f;

	/** How long nothing may be achieved. Raise it if quiet phases of the game take longer. */
	UPROPERTY(config, EditAnywhere, Category = "Findings", meta = (ClampMin = 30, Units = "s"))
	float SoftLockSeconds = 180.f;

	/** Problems of at least this severity (0 to 100) make a run fail. */
	UPROPERTY(config, EditAnywhere, Category = "Findings", meta = (ClampMin = 0, ClampMax = 100))
	float SeriousSeverity = 50.f;

	/** Ids of problems that are meant to be that way, and of what need not be judged, like no-enemies. They stay in the report and no longer keep a run from passing. */
	UPROPERTY(config, EditAnywhere, Category = "Findings")
	TArray<FString> AcceptedProblems;

	/** How long bots may spend after the run on shortening the steps to reproduce. */
	UPROPERTY(config, EditAnywhere, Category = "Findings", meta = (ClampMin = 0, Units = "min"))
	float ReplayMinutes = 10.f;

	/** A game started for a playtest is ended when it does not finish a frame for this long. 0: never. */
	UPROPERTY(config, EditAnywhere, Category = "Findings", meta = (ClampMin = 0, Units = "s"))
	float HangSeconds = 600.f;
};
