// Declarations for Plugins/HordeNav that UEStub.h lacks. Members cannot be added to a class that is
// already declared, so classes are extended and renamed. Where the plugin gets a pointer to the class
// itself, a macro replaces the missing member by one of the same type.
#pragma once

namespace ENamedThreads { enum Type : int32 { AnyBackgroundThreadNormalTask }; }
void AsyncTask(ENamedThreads::Type, TUniqueFunction<void()>);

namespace ENavLinkDirection { enum Type : int { BothWays, LeftToRight, RightToLeft }; }
struct FNavigationLink { FVector Left, Right; TEnumAsByte<ENavLinkDirection::Type> Direction; };
class AStubNavLinkProxy : public ANavLinkProxy { public: TArray<FNavigationLink> PointLinks; static UClass* StaticClass(); };
#define ANavLinkProxy AStubNavLinkProxy

struct FStubWorldDelegates { static TStubMulticast<ULevel*, UWorld*> LevelAddedToWorld, LevelRemovedFromWorld; };
#define FWorldDelegates FStubWorldDelegates

#define GetSimpleCollisionRadius() GetDefaultHalfHeight() // float AActor::GetSimpleCollisionRadius() const
#define DispatchBeginPlay() ForceNetUpdate()              // void AActor::DispatchBeginPlay(bool bFromLevelStreaming = false)
