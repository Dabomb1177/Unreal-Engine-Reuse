#pragma once

#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "CoreMinimal.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "MapDoctorTestEnemy.generated.h"

/** An enemy with a body of its own and a component that walkers must not have. */
UCLASS(NotBlueprintable, NotPlaceable, Transient)
class AMapDoctorTestEnemy : public ACharacter
{
	GENERATED_BODY()

public:
	AMapDoctorTestEnemy()
	{
		GetCapsuleComponent()->InitCapsuleSize(50, 110);
		GetCapsuleComponent()->SetCollisionObjectType(ECC_Vehicle);
		GetCapsuleComponent()->SetCollisionResponseToChannel(ECC_Camera, ECR_Overlap);
		GetCharacterMovement()->MaxStepHeight = 30;
		GetCharacterMovement()->SetWalkableFloorAngle(35);
		GetCharacterMovement()->MaxWalkSpeed = 210;
		CreateDefaultSubobject<UBoxComponent>(TEXT("Mover"));
	}
};
