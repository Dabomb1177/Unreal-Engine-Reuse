#pragma once

#include "Components/ActorComponent.h"
#include "Core/CrowdManager.h"
#include "CoreMinimal.h"
#include "CrowdBudgetTickRate.h"
#include "CrowdBudgetTypes.h"
#include "CrowdBudgetComponent.generated.h"

class AActor;
class AController;
class UCrowdBudgetComponent;
class UCrowdBudgetSubsystem;
class UDamageType;
class USkeletalMeshComponent;

DECLARE_DYNAMIC_MULTICAST_DELEGATE_FourParams(FCrowdBudgetLevelChanged, UCrowdBudgetComponent*, Component, ECrowdBudgetChannel, Channel, int32, OldLevel, int32, NewLevel);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_ThreeParams(FCrowdBudgetUpdate, UCrowdBudgetComponent*, Component, ECrowdBudgetChannel, Channel, float, DeltaSeconds);

/**
 * Add it to an AI character, on the server and on clients. It finds the skeletal meshes, the movement
 * component and the AI controller by itself. Every machine decides about its own work only, so nothing
 * here is replicated.
 */
UCLASS(ClassGroup = (Reuse), meta = (BlueprintSpawnableComponent))
class CROWDBUDGET_API UCrowdBudgetComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UCrowdBudgetComponent();

	/** 2 = worth twice as much as an ordinary character, for example a boss. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CrowdBudget", meta = (ClampMin = "0"))
	float Importance = 1;

	/** 2 = costs twice as much as an ordinary character. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CrowdBudget", meta = (ClampMin = "0.01"))
	float CostWeight = 1;

	/** While on, no channel gets worse than its combat level. For example while grabbing a player. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CrowdBudget")
	bool bGameplayCritical = false;

	/** Channels that stay under the control of the engine and the game. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CrowdBudget")
	TArray<ECrowdBudgetChannel> ExcludedChannels;

	/** Fires on the machine where the level changed. */
	UPROPERTY(BlueprintAssignable, Category = "CrowdBudget")
	FCrowdBudgetLevelChanged OnLevelChanged;

	/** The place for the work of custom channels. Delta Seconds is the exact time since the last update. */
	UPROPERTY(BlueprintAssignable, Category = "CrowdBudget")
	FCrowdBudgetUpdate OnUpdate;

	/**
	 * Treats the character as fighting for this long. Damage on the server and montages on every machine
	 * do the same by themselves.
	 */
	UFUNCTION(BlueprintCallable, Category = "CrowdBudget")
	void NotifyCombat(float Seconds = 3);

	/** Fixes the level of a channel. Levels that combat requires still win. False if there is no such level. */
	UFUNCTION(BlueprintCallable, Category = "CrowdBudget")
	bool SetChannelOverride(ECrowdBudgetChannel Channel, int32 Level);

	UFUNCTION(BlueprintCallable, Category = "CrowdBudget")
	void ClearChannelOverride(ECrowdBudgetChannel Channel);

	/**
	 * Lets the next update come as soon as possible, for example of AI after hearing a shot. For AI, Movement
	 * and custom channels, and there still within the budget. A tree that has nothing to do sleeps on.
	 */
	UFUNCTION(BlueprintCallable, Category = "CrowdBudget")
	void RequestUpdate(ECrowdBudgetChannel Channel);

	/** 0 is the best. Also 0 when the channel is not managed on this machine. */
	UFUNCTION(BlueprintPure, Category = "CrowdBudget")
	int32 GetChannelLevel(ECrowdBudgetChannel Channel) const;

	/**
	 * Off gives everything back as it was found, for example when the character dies and becomes a ragdoll.
	 * Off and on again also finds meshes that were added since.
	 */
	UFUNCTION(BlueprintCallable, Category = "CrowdBudget")
	void SetManaged(bool bNewManaged);

	UFUNCTION(BlueprintPure, Category = "CrowdBudget")
	bool IsManaged() const { return bManaged; }

protected:
	virtual void OnRegister() override;
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
	friend UCrowdBudgetSubsystem;

	struct FManagedMesh
	{
		TWeakObjectPtr<USkeletalMeshComponent> Mesh;
		// What the game wants, and what was set here. When it differs from that, the game has changed it.
		bool bCastShadow = true;
		bool bCastShadowNow = true;
		int32 ForcedLod = 0;
		int32 ForcedLodNow = 0;
	};

	// Called by the subsystem, every frame except for Start and Stop.
	void Start(UCrowdBudgetSubsystem& NewSubsystem);
	void Stop();
	/** Looks at the character, and finds what ticks for it now. */
	reuse::crowdbudget::CharacterInput Describe();
	void ApplyLevels(float FrameSeconds);
	void RunUpdate(ECrowdBudgetChannel Channel, float Seconds);

	bool IsActiveIn(ECrowdBudgetChannel Channel) const { return (Active >> static_cast<uint8>(Channel) & 1) != 0; }
	void ApplyAnimation(const reuse::crowdbudget::Decision& Now, const reuse::crowdbudget::Level& At);
	void ReleaseAnimation();
	void ApplyCosmetic(int32 Level);
	void ApplyNetwork(float Interval);

	UFUNCTION()
	void HandleDamage(AActor* DamagedActor, float Damage, const UDamageType* DamageType, AController* InstigatedBy, AActor* DamageCauser);

	UPROPERTY(EditAnywhere, Category = "CrowdBudget")
	bool bManaged = true;

	TWeakObjectPtr<UCrowdBudgetSubsystem> Subsystem; // set while managed
	reuse::crowdbudget::CharacterId Id;
	uint8 Active = 0; // bit N: channel N is managed on this machine now
	uint8 Levels[CrowdBudgetChannels] = {};
	double CombatUntil = 0;

	FCrowdBudgetTickRate Brain;
	FCrowdBudgetTickRate Controller;
	FCrowdBudgetTickRate Movement;
	bool bTurnsWithController = false;

	/** A component that frees the character when it is stuck, like AntiStuck. It is known by a function with that name. */
	TWeakObjectPtr<UActorComponent> Rescuer;
	UFunction* IsRecovering = nullptr; // valid as long as Rescuer is

	TArray<FManagedMesh> Meshes; // the one that animates comes first
	bool bShadows = true; // may be changed
	bool bPoseHeld = false;
	bool bPoseTicks = false; // what was set for the tick of the mesh while it is held
	float NetInterval = 0;     // the limit in use, 0: none
	float NetFrequency = 0;    // what the game wants, while there is a limit
	float NetFrequencyNow = 0; // what was set here
};
