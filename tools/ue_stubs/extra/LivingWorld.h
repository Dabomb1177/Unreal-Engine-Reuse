// Declarations for Plugins/LivingWorld that UEStub.h lacks.
#pragma once

class AWorldSettings : public AInfo { public: virtual void NotifyBeginPlay(); static UClass* StaticClass(); };
