// What Plugins/QuestGraph needs beyond UEStub.h. Written from knowledge of the public API. New members of known classes
// are in QuestGraph.members.
#pragma once

class AWorldSettings : public AInfo { public: virtual void NotifyBeginPlay(); static UClass* StaticClass(); };
