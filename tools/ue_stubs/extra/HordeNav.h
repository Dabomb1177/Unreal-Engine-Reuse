// Declarations Plugins/HordeNav uses that the shared stand-ins lack. Written from knowledge of the public API.
#pragma once

namespace ENamedThreads { enum Type : int32 { AnyBackgroundThreadNormalTask }; }
void AsyncTask(ENamedThreads::Type, TUniqueFunction<void()>);

namespace ENavLinkDirection { enum Type : int { BothWays, LeftToRight, RightToLeft }; }
struct FNavigationLink { FVector Left, Right; TEnumAsByte<ENavLinkDirection::Type> Direction; };

struct FWorldDelegates { static TStubMulticast<ULevel*, UWorld*> LevelAddedToWorld, LevelRemovedFromWorld; };

struct FKBoxElem { FKBoxElem(); FKBoxElem(float InX, float InY, float InZ); };
struct FKAggregateGeom { TArray<FKBoxElem> BoxElems; };
class UBodySetup : public UObject { public: FKAggregateGeom AggGeom; static UClass* StaticClass(); };
class UBrushComponent : public UPrimitiveComponent { public: TObjectPtr<UBodySetup> BrushBodySetup; static UClass* StaticClass(); };

enum class FNavigationSystemRunMode : uint8 { InvalidMode, GameMode, EditorMode, SimulationMode, PIEMode };
