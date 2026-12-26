#pragma once

#include "Core/TacticalDomain.h"
#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "TacticalAITypes.h"
#include "TacticalArchetype.generated.h"

/** Multiplies a cost or a weight by 1 plus Weight times the input. */
USTRUCT(BlueprintType)
struct TACTICALAI_API FTacticalTerm
{
	GENERATED_BODY()

	/** See the list of inputs in the README, for example Danger or TargetDistance. All run from 0 to 1. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tactical AI")
	FName Input;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tactical AI")
	float Weight = 0.f;
};

/** Maps an input to a factor: at From it is Floor, at To it is 1. */
USTRUCT(BlueprintType)
struct TACTICALAI_API FTacticalConsideration
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tactical AI")
	FName Input;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tactical AI")
	float From = 0.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tactical AI")
	float To = 1.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tactical AI")
	float Floor = 0.f;
};

/** Something an agent can do. The planner chains actions by what they need and give. */
USTRUCT(BlueprintType)
struct TACTICALAI_API FTacticalAction
{
	GENERATED_BODY()

	/** The name of a standard action replaces that action. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tactical AI")
	FName Name;

	/** Facts that must hold, for example TargetVisible. "!Loaded" must not hold. New names become facts of the game. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tactical AI")
	TArray<FName> Needs;

	/** Facts that hold afterwards. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tactical AI")
	TArray<FName> Gives;

	/** Standard actions cost between 0.3 and 4. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tactical AI", meta = (ClampMin = "0.01"))
	float Cost = 1.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tactical AI")
	TArray<FTacticalTerm> CostTerms;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tactical AI")
	ETacticalSpot Where = ETacticalSpot::Here;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tactical AI")
	ETacticalVerb Verb = ETacticalVerb::Custom;

	/** Above 0: done after this many seconds, without FinishAction. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tactical AI", meta = (ClampMin = "0"))
	float Duration = 0.f;

	/** Seconds after which the action counts as failed. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tactical AI", meta = (ClampMin = "0.1"))
	float Timeout = 10.f;

	/** Seconds until a failed action is tried again. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tactical AI", meta = (ClampMin = "0"))
	float RetryAfter = 3.f;
};

/** Something an agent wants. The goal with the highest score wins. */
USTRUCT(BlueprintType)
struct TACTICALAI_API FTacticalGoal
{
	GENERATED_BODY()

	/** The name of a standard goal replaces that goal. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tactical AI")
	FName Name;

	/** Facts to bring about, written as in FTacticalAction. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tactical AI")
	TArray<FName> Wants;

	/** Standard goals weigh between 0.35 and 1. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tactical AI", meta = (ClampMin = "0"))
	float Weight = 0.5f;

	/** Multiplied together. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tactical AI")
	TArray<FTacticalConsideration> Considerations;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tactical AI")
	TArray<FTacticalTerm> Terms;

	/** Seconds during which the goal matters less after it was reached. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Tactical AI", meta = (ClampMin = "0"))
	float Rest = 0.f;
};

/** A kind of enemy: its senses, its character and what it can do. Starts out as a soldier. */
UCLASS(BlueprintType)
class TACTICALAI_API UTacticalArchetype : public UDataAsset
{
	GENERATED_BODY()

public:
	UTacticalArchetype();

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Weapons")
	bool bHasGun;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Weapons")
	bool bHasMelee;
	/** Shoots from no closer than this unless there is no choice. In cm, like all distances. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Weapons", meta = (ClampMin = "0"))
	float MinRange;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Weapons", meta = (ClampMin = "0"))
	float BestRange;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Weapons", meta = (ClampMin = "0"))
	float MaxRange;
	/** From the feet of the agent to the feet of the target. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Weapons", meta = (ClampMin = "0"))
	float MeleeRange;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Senses", meta = (ClampMin = "0"))
	float SightRange;
	/** Degrees from side to side. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Senses", meta = (ClampMin = "1", ClampMax = "360"))
	float FieldOfView;
	/** Seconds to notice somebody in plain view close by. Takes longer far away, at the edge of view and behind cover. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Senses", meta = (ClampMin = "0"))
	float ReactionTime;
	/** Multiplies how far sounds carry. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Senses", meta = (ClampMin = "0", ClampMax = "10"))
	float Hearing;
	/** Above 0: every so many seconds it is told roughly where the closest target is, so that it always comes. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Senses", meta = (ClampMin = "0"))
	float HintEvery;
	/** How rough that is, in cm. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Senses", meta = (ClampMin = "0", ClampMax = "3000"))
	float HintError;

	/** Used to time attacks. Set the real speed on the movement component. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Character", meta = (ClampMin = "50"))
	float RunSpeed;
	/** 0 breaks at the first loss, 1 never does. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Character", meta = (ClampMin = "0", ClampMax = "1"))
	float Bravery;
	/** The living member of a squad with the most leads it. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Character", meta = (ClampMin = "0"))
	float Leadership;
	/** 0 never takes the role, 1 likes to. Roles that are not listed count as 1. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Character")
	TMap<ETacticalRole, float> RoleFit;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Voice", meta = (ClampMin = "0"))
	float VoiceRange;
	/** Seconds it takes to pass something on. Kill the messenger before that and nobody hears of it. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Voice", meta = (ClampMin = "0", ClampMax = "10"))
	float VoiceDelay;
	/** Two agents with radios hear each other at any distance. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Voice")
	bool bRadio;

	/** Standard actions and goals this kind does without, by name. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Behaviour")
	TArray<FName> Without;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Behaviour")
	TArray<FTacticalAction> Actions;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Behaviour")
	TArray<FTacticalGoal> Goals;

	/**
	 * For the subsystem. CustomFacts receives the numbers of the facts that belong to the game. Problems says what is
	 * wrong with the asset in words; agents of a kind with problems stay idle.
	 */
	reuse::tacticalai::Archetype ToCore(TMap<FName, int32>& CustomFacts, TArray<FString>& Problems) const;

protected:
	/** For constructors: takes over the numbers of Kind. */
	void ReadFrom(const reuse::tacticalai::Archetype& Kind);

	/** The actions and goals that Without, Actions and Goals change. */
	virtual reuse::tacticalai::Archetype MakeStandard() const;
};

/** Starts out as ETacticalPreset::Brute. */
UCLASS()
class TACTICALAI_API UTacticalBrute : public UTacticalArchetype
{
	GENERATED_BODY()

public:
	UTacticalBrute();

protected:
	virtual reuse::tacticalai::Archetype MakeStandard() const override;
};

/** Starts out as ETacticalPreset::Stalker. */
UCLASS()
class TACTICALAI_API UTacticalStalker : public UTacticalArchetype
{
	GENERATED_BODY()

public:
	UTacticalStalker();

protected:
	virtual reuse::tacticalai::Archetype MakeStandard() const override;
};
