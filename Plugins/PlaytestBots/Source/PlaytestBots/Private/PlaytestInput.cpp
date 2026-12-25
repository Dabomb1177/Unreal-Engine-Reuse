#include "PlaytestInput.h"

#include "Core/Names.h"
#include "Engine/LocalPlayer.h"
#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "InputAction.h"
#include "PlaytestFiles.h"
#include "PlaytestSettings.h"

namespace
{
UEnhancedInputLocalPlayerSubsystem* InputOf(const APawn& Pawn)
{
	const APlayerController* Controller = Cast<APlayerController>(Pawn.GetController());
	const ULocalPlayer* Player = Controller ? Controller->GetLocalPlayer() : nullptr;
	return Player ? ULocalPlayer::GetSubsystem<UEnhancedInputLocalPlayerSubsystem>(Player) : nullptr;
}
}

const UInputAction* PlaytestBots::FindAction(const APawn& Pawn, const FPlaytestButtonRule& Rule)
{
	if (!InputOf(Pawn))
	{
		return nullptr;
	}
	if (const UInputAction* Set = Rule.Action.LoadSynchronous())
	{
		return Set;
	}
	for (const AActor* Listener : {static_cast<const AActor*>(&Pawn), static_cast<const AActor*>(Pawn.GetController())})
	{
		const UEnhancedInputComponent* Input = Cast<UEnhancedInputComponent>(Listener->InputComponent);
		if (!Input)
		{
			continue;
		}
		for (const FName& Name : Rule.ActionNames)
		{
			for (const TUniquePtr<FEnhancedInputActionEventBinding>& Binding : Input->GetActionEventBindings())
			{
				const UInputAction* Action = Binding ? Binding->GetAction() : nullptr;
				if (Action && reuse::playtestbots::IsActionFor(ToCore(Action->GetName()), ToCore(Name.ToString())))
				{
					return Action;
				}
			}
		}
	}
	return nullptr;
}

void PlaytestBots::HoldAction(const APawn& Pawn, const UInputAction& Action)
{
	if (UEnhancedInputLocalPlayerSubsystem* Input = InputOf(Pawn))
	{
		Input->InjectInputForAction(&Action, FInputActionValue(true), {}, {});
	}
}
