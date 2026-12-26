#pragma once

#include "Core/HordeNavHorde.h"
#include "CoreMinimal.h"
#include "HordeNavCommon.h"
#include "Subsystems/WorldSubsystem.h"
#include "HordeNavSubsystem.generated.h"

class ANavigationData;
class FHordeNavReader;
class ULevel;
class UHordeNavAgentComponent;
struct FHordeNavBuild;

DECLARE_DYNAMIC_MULTICAST_DELEGATE(FHordeNavReady);

/**
 * Moves every agent of the horde. Reads the level's navigation mesh when play begins and again when it
 * changes. Does nothing on clients.
 */
UCLASS()
class HORDENAV_API UHordeNavSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	/** Null in worlds without play. */
	static UHordeNavSubsystem* Get(const UObject* WorldContext);

	/** Server. Agents chase this actor. A positive appeal makes it seem that many centimetres closer, for a decoy. Call again to change it. */
	UFUNCTION(BlueprintCallable, Category = "HordeNav")
	void AddTarget(AActor* Target, float Appeal = 0.f);

	/** Server. Not for players that are targets by themselves: use Set Target Enabled. */
	UFUNCTION(BlueprintCallable, Category = "HordeNav")
	void RemoveTarget(AActor* Target);

	/** Server. Off for a player who is downed, invisible or dead. Lasts as long as the pawn. */
	UFUNCTION(BlueprintCallable, Category = "HordeNav")
	void SetTargetEnabled(AActor* Target, bool bEnabled);

	/** Server. How many agents are after this target. */
	UFUNCTION(BlueprintPure, Category = "HordeNav")
	int32 GetPursuerCount(const AActor* Target) const;

	/** Server. Read the navigation mesh again. Happens by itself when it is regenerated or a level streams in or out. */
	UFUNCTION(BlueprintCallable, Category = "HordeNav")
	void RebuildSurface();

	/** Server. */
	UFUNCTION(BlueprintPure, Category = "HordeNav")
	bool IsReady() const { return Horde.Map() != nullptr; }

	UFUNCTION(BlueprintPure, Category = "HordeNav")
	FHordeNavStats GetStats() const;

	/** Server. The surface has been read, for the first time or again. */
	UPROPERTY(BlueprintAssignable, Category = "HordeNav")
	FHordeNavReady OnSurfaceReady;

	/** Uses this surface instead of the navigation mesh from now on. Blocks while it is processed. */
	void SetSurface(const TArray<TArray<FVector>>& Polygons, const TArray<TArray<int32>>& Neighbors, float AgentRadius);

	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

protected:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

private:
	friend class UHordeNavAgentComponent;
	friend class UHordeNavDoorComponent;
	friend class UHordeNavLinkComponent;

	struct FTarget
	{
		TWeakObjectPtr<AActor> Actor;
		uint32 Handle = 0;
		float Appeal = 0.f;
		bool bEnabled = true;
		bool bPlayer = false;
	};

	bool IsServer() const;
	/** The core works with floats, so positions are relative to a place in the level. */
	reuse::hordenav::Vec3 ToCore(const FVector& V);
	FVector ToWorld(const reuse::hordenav::Vec3& V) const;

	void Join(UHordeNavAgentComponent& Agent);
	void Leave(UHordeNavAgentComponent& Agent);
	FTarget* FindTarget(const AActor* Actor);

	UFUNCTION()
	void HandleNavigationGenerated(ANavigationData* Data);
	void HandleLevelChange(ULevel* Level, UWorld* World);

	void AdvanceSurface();
	void UseSurface(std::unique_ptr<reuse::hordenav::Graph> Map);
	void ImportNavLinkProxies();
	void SyncTargets();
	void StartCrossings();
	void MoveAgent(UHordeNavAgentComponent& Agent, float DeltaTime);
	void DrawDebug() const;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UHordeNavAgentComponent>> Agents;

	reuse::hordenav::Horde Horde;
	TArray<FTarget> Targets;
	TMap<uint32, TWeakObjectPtr<UHordeNavLinkComponent>> Links;
	TArray<uint32> ImportedLinks;

	FVector Origin = FVector::ZeroVector;
	bool bHasOrigin = false;
	bool bOwnSurface = false;
	/** World time to read the navigation mesh, or a negative number. */
	double ReadAt = 0.0;
	bool bWarnedNoMesh = false;
	TSharedPtr<FHordeNavReader> Reader;
	TSharedPtr<FHordeNavBuild> Build;
	float TickMs = 0.f;
};
