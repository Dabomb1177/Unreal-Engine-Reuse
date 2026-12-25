#pragma once

#include "Core/CrowdDefaults.h"
#include "CoreMinimal.h"
#include "CrowdBudgetTypes.generated.h"

/** What a character can get more or less of. */
UENUM(BlueprintType)
enum class ECrowdBudgetChannel : uint8
{
	Animation, // how often the pose is updated
	AI,        // how often the AI controller and its behavior tree or state tree run
	Movement,  // how often the movement component runs
	Network,   // how often the server considers sending the character
	Cosmetic,  // 0: all, 1: no shadow, 2: also the coarsest mesh
	Custom1,   // the first entry of Custom Channels in the settings
	Custom2,
	Custom3
};

inline constexpr int32 CrowdBudgetChannels = 8;
inline constexpr int32 CrowdBudgetCustomChannels = CrowdBudgetChannels - reuse::crowdbudget::StandardChannels;
static_assert(CrowdBudgetChannels == reuse::crowdbudget::MaxChannels);

/** One way to run a channel. The first level is the best, each later one is worse and cheaper. */
USTRUCT(BlueprintType)
struct CROWDBUDGET_API FCrowdBudgetLevel
{
	GENERATED_BODY()

	/** Time between two updates. 0 = every frame. */
	UPROPERTY(EditAnywhere, Category = "CrowdBudget", meta = (ClampMin = "0", Units = "s"))
	float Interval = 0;

	/** How good this level is compared with the first one, 0 to 1. */
	UPROPERTY(EditAnywhere, Category = "CrowdBudget", meta = (ClampMin = "0", ClampMax = "1"))
	float Quality = 1;

	/** Cost of one update compared with Update Ms. */
	UPROPERTY(EditAnywhere, Category = "CrowdBudget", meta = (ClampMin = "0"))
	float Cost = 1;

	/** Animation only. Above 0, skipped frames are blended, which costs this much on the same scale. */
	UPROPERTY(EditAnywhere, Category = "CrowdBudget", meta = (ClampMin = "0"))
	float BlendCost = 0;
};

USTRUCT(BlueprintType)
struct CROWDBUDGET_API FCrowdBudgetChannelSettings
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = "CrowdBudget")
	bool bEnabled = true;

	/** Time per frame for all characters together. */
	UPROPERTY(EditAnywhere, Category = "CrowdBudget", meta = (ClampMin = "0", Units = "ms"))
	float BudgetMs = 1;

	/**
	 * What one update of an ordinary character costs. Animation and custom channels learn the real cost while
	 * playing. The others need the right value here to keep to their budget.
	 */
	UPROPERTY(EditAnywhere, Category = "CrowdBudget", meta = (ClampMin = "0", Units = "ms"))
	float UpdateMs = 0.02f;

	/** 1: only what players see counts. 0: only closeness and combat count. */
	UPROPERTY(EditAnywhere, Category = "CrowdBudget", meta = (ClampMin = "0", ClampMax = "1"))
	float VisualShare = 0.5f;

	/** Never worse than this level in melee range of a player, in combat or while critical. */
	UPROPERTY(EditAnywhere, Category = "CrowdBudget", meta = (ClampMin = "0"))
	int32 CombatLevel = 0;

	/** After a level went down it stays down at least this long, unless it is required. */
	UPROPERTY(EditAnywhere, Category = "CrowdBudget", meta = (ClampMin = "0", Units = "s"))
	float DwellSeconds = 1;

	/** Custom channels only. On: the budget also decides when On Update runs. Off: only levels are chosen. */
	UPROPERTY(EditAnywhere, Category = "CrowdBudget")
	bool bRunsUpdates = true;

	/** At most 6. */
	UPROPERTY(EditAnywhere, Category = "CrowdBudget")
	TArray<FCrowdBudgetLevel> Levels;

	static FCrowdBudgetChannelSettings FromCore(const reuse::crowdbudget::ChannelConfig& Channel);
	/** Everything that has no setting stays as it is in Base. */
	reuse::crowdbudget::ChannelConfig ToCore(reuse::crowdbudget::ChannelConfig Base) const;
};

/** What a channel does right now, for tuning and debugging. */
USTRUCT(BlueprintType)
struct CROWDBUDGET_API FCrowdBudgetChannelReport
{
	GENERATED_BODY()

	/** Number of characters at each level. */
	UPROPERTY(BlueprintReadOnly, Category = "CrowdBudget")
	TArray<int32> Characters;

	/** The budget in this frame. Smaller than the setting when the rest of the frame is slow or little is needed. */
	UPROPERTY(BlueprintReadOnly, Category = "CrowdBudget")
	float AllowedMs = 0;

	/** What the chosen levels should cost per frame. */
	UPROPERTY(BlueprintReadOnly, Category = "CrowdBudget")
	float PlannedMs = 0;

	/** What the updates in this frame took. Only known for custom channels. */
	UPROPERTY(BlueprintReadOnly, Category = "CrowdBudget")
	float MeasuredMs = 0;

	/** Real cost of an update compared with Update Ms in the settings. Only learned for Animation and custom channels. */
	UPROPERTY(BlueprintReadOnly, Category = "CrowdBudget")
	float CostRatio = 1;

	/** Longest time that a character is waiting for its next update, in seconds. Animation and custom channels only. */
	UPROPERTY(BlueprintReadOnly, Category = "CrowdBudget")
	float LongestWait = 0;

	/** Even the lowest levels that are permitted cost more than the budget. */
	UPROPERTY(BlueprintReadOnly, Category = "CrowdBudget")
	bool bOvercommitted = false;
};
