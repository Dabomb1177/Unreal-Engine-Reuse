// What Plugins/ArenaEconomy needs beyond UEStub.h. Written from knowledge of the public API.
#pragma once

class AWorldSettings : public AInfo { public: virtual void NotifyBeginPlay(); static UClass* StaticClass(); };
namespace EAutomationExpectedErrorFlags { enum MatchType { Exact, Contains }; }
