// Classes and functions the plugin uses that the shared stand-ins lack. Parameter names say what they mean.
class UAISense_Hearing : public UObject { public: static void ReportNoiseEvent(UObject* WorldContextObject, FVector NoiseLocation, float Loudness = 1.f, AActor* Instigator = nullptr, float MaxRange = 0.f, FName Tag = NAME_None); };
class ASpectatorPawn : public APawn { }; // through ADefaultPawn
using FMakeNoiseDelegate = AActor::FMakeNoiseDelegateStub;
