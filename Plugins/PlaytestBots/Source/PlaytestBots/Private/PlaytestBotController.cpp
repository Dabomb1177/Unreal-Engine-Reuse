#include "PlaytestBotController.h"

#include "GameFramework/Pawn.h"

APlaytestBotController::APlaytestBotController()
{
	bWantsPlayerState = true;
}

void APlaytestBotController::UpdateControlRotation(float DeltaTime, bool bUpdatePawn)
{
	// The base class would turn the view to where the pawn faces. A player's view leads and the pawn follows.
	APawn* Body = GetPawn();
	if (Body && bUpdatePawn)
	{
		Body->FaceRotation(GetControlRotation(), DeltaTime);
	}
}
