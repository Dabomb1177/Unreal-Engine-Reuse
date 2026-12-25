#pragma once

#include "CoreMinimal.h"

class APawn;
class UInputAction;
struct FPlaytestButtonRule;

// Everything that needs Enhanced Input.
namespace PlaytestBots
{
/** The input action that stands for this button: the one set in the rule, or one by its names that the pawn or its controller listens to. None for players without a device. */
const UInputAction* FindAction(const APawn& Pawn, const FPlaytestButtonRule& Rule);
/** Holds the action down until the next frame, as the player's device would. */
void HoldAction(const APawn& Pawn, const UInputAction& Action);
}
