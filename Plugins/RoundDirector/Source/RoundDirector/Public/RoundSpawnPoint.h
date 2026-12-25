#pragma once

#include "Components/SceneComponent.h"
#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "RoundSpawnPoint.generated.h"

/** A place where the round director may put enemies. Add it to any actor, on the floor. Only the server uses it. */
UCLASS(ClassGroup = (Reuse), meta = (BlueprintSpawnableComponent))
class ROUNDDIRECTOR_API URoundSpawnPointComponent : public USceneComponent
{
	GENERATED_BODY()

public:
	/** The point is used only while this zone is open. None is always open. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Round Director")
	FName Zone;

	/** Archetypes that may appear here. Empty is all. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Round Director")
	TArray<FName> OnlyArchetypes;

	/** Enemies near the point that make it full. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Round Director", meta = (ClampMin = "1"))
	int32 Capacity = 4;

	/** Added to the point's score. The distance to the player is worth 0 to 1. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Round Director")
	float Preference = 0.f;

	/** Takes the point in or out of use. */
	UFUNCTION(BlueprintCallable, Category = "Round Director")
	void SetPointEnabled(bool bEnabled);

	UFUNCTION(BlueprintPure, Category = "Round Director")
	bool IsPointEnabled() const { return bPointEnabled; }

	/** The same for the same point in every session, so that saves can refer to it. */
	uint64 GetPointId() const { return PointId; }

	/** Tells the director that the component moved or its settings changed. */
	UFUNCTION(BlueprintCallable, Category = "Round Director")
	void RefreshPoint();

protected:
	virtual void OnRegister() override;
	virtual void OnUnregister() override;

private:
	UPROPERTY(EditAnywhere, Category = "Round Director")
	bool bPointEnabled = true;

	uint64 PointId = 0;
};

/** The same as an actor, to drag into a level. */
UCLASS()
class ROUNDDIRECTOR_API ARoundSpawnPoint : public AActor
{
	GENERATED_BODY()

public:
	ARoundSpawnPoint();

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Round Director")
	TObjectPtr<URoundSpawnPointComponent> SpawnPoint;
};
