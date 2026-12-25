#include "PlaytestBotController.h"

#include "GameFramework/Pawn.h"

void APlaytestBotController::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (APawn* Body = GetPawn())
	{
		Body->FaceRotation(GetControlRotation(), DeltaSeconds);
	}
}
