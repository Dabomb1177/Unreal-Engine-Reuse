#pragma once

#include "Core/RoundDirectorCore.h"

class AActor;

namespace RoundDirectorSigns
{
/**
 * Asks the components of an enemy why it stands still. They are found by their functions, so that no plugin has to
 * know another: GetWantedMove of whatever steers it, and IsQueued, IsRecovering and HasGivenUp of whatever frees it.
 */
reuse::rounddirector::EnemySigns Read(const AActor& Enemy);
}
