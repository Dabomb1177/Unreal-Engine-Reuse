#pragma once

#include "Core/MapDoctorCore.h"
#include "CoreMinimal.h"

class ACharacter;
class UMapDoctorSettings;
class UWorld;

namespace MapDoctor
{
/** The capsule and movement limits that new characters of this class have. */
reuse::mapdoctor::Body ReadBody(const ACharacter& Character);

/** Collects the character, its navmesh, the spawn points and the player starts of a map. Notes say what had to be assumed. */
reuse::mapdoctor::MapInput ReadMap(UWorld& World, const ACharacter& Character, const UMapDoctorSettings& Settings, std::vector<std::string>& Notes);

/** Navigation is still being built. */
bool IsNavmeshChanging(UWorld& World);
}
