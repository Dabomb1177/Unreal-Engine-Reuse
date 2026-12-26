// Declarations Plugins/HordeNav uses that the shared stand-ins lack. Written from knowledge of the public API.
#pragma once

namespace ENamedThreads { enum Type : int32 { AnyBackgroundThreadNormalTask }; }
void AsyncTask(ENamedThreads::Type, TUniqueFunction<void()>);

namespace ENavLinkDirection { enum Type : int { BothWays, LeftToRight, RightToLeft }; }
struct FNavigationLink { FVector Left, Right; TEnumAsByte<ENavLinkDirection::Type> Direction; };

struct FWorldDelegates { static TStubMulticast<ULevel*, UWorld*> LevelAddedToWorld, LevelRemovedFromWorld; };
