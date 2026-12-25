#pragma once

#include "Core/MapDoctorCore.h"
#include "CoreMinimal.h"

class ACharacter;
class FMapDoctorProbe;
class UMapDoctorSettings;
class UWorld;

namespace MapDoctor
{
/** The capsule and movement limits that new characters of this class have. */
reuse::mapdoctor::Body ReadBody(const ACharacter& Character);

/** Collects the character, its navmesh, the spawn points and the player starts of a map. Notes say what had to
 *  be assumed. The probe learns which navmesh it is. */
reuse::mapdoctor::MapInput ReadMap(UWorld& World, const ACharacter& Character, const UMapDoctorSettings& Settings, FMapDoctorProbe& Probe, std::vector<std::string>& Notes);

/** False when World Partition only loads what is near a player, so that the rest of the map stays unknown. */
bool IsWhole(const UWorld& World, std::vector<std::string>& Notes);

/** Navigation is still being built. */
bool IsNavmeshChanging(UWorld& World);
}
