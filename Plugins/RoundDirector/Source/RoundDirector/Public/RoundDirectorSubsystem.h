#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "UObject/WeakObjectPtr.h"
#include "RoundDirectorSubsystem.generated.h"

class URoundDirectorComponent;
class URoundSpawnPointComponent;

/** Lets spawn points and the director of one world find each other, in whatever order levels load. */
UCLASS()
class ROUNDDIRECTOR_API URoundDirectorSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	/** Null outside a world. */
	static URoundDirectorSubsystem* Get(const UObject* InWorld);

	/** Adds a point, or marks a known one as changed. */
	void AddPoint(URoundSpawnPointComponent* Point);
	void RemovePoint(URoundSpawnPointComponent* Point);
	const TArray<TWeakObjectPtr<URoundSpawnPointComponent>>& GetPoints() const { return Points; }
	/** Changes whenever a point does. */
	uint32 GetRevision() const { return Revision; }

	void SetDirector(URoundDirectorComponent* Director) { ActiveDirector = Director; }
	URoundDirectorComponent* GetDirector() const { return ActiveDirector.Get(); }

private:
	TArray<TWeakObjectPtr<URoundSpawnPointComponent>> Points;
	TWeakObjectPtr<URoundDirectorComponent> ActiveDirector;
	uint32 Revision = 1;
};
