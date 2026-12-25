// What Plugins/ArenaEconomy needs beyond UEStub.h. Written from knowledge of the public API.
#pragma once

class AWorldSettings : public AInfo { public: virtual void NotifyBeginPlay(); static UClass* StaticClass(); };
class ULocalPlayer : public UObject { };
struct FPackageName { static FString ObjectPathToPackageName(const FString& InObjectPath); static FString GetShortName(const FString& LongName); };
namespace EAutomationExpectedErrorFlags { enum MatchType { Exact, Contains }; }
