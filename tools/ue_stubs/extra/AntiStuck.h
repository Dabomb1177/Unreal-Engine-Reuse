// Types Plugins/AntiStuck needs that UEStub.h lacks. Members of known classes are in AntiStuck.members.
#pragma once

using UPTRINT = std::uintptr_t;
enum EBlendMode : int { BLEND_Opaque, BLEND_Masked, BLEND_Translucent };
class UMaterialInterface : public UObject { public: virtual EBlendMode GetBlendMode() const; };
