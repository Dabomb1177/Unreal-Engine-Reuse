// Types Plugins/AntiStuck needs that UEStub.h lacks. Members of known classes are in AntiStuck.members.
#pragma once

using UPTRINT = std::uintptr_t;
enum EBlendMode : int { BLEND_Opaque, BLEND_Masked, BLEND_Translucent };
class UMaterialInterface : public UObject { public: virtual EBlendMode GetBlendMode() const; };

// Reflection, to call functions of a component by their names.
enum EPropertyFlags : uint64 { CPF_Parm = 0x80, CPF_OutParm = 0x100, CPF_ReturnParm = 0x400 };
class FProperty { public: bool HasAnyPropertyFlags(uint64 FlagsToCheck) const; template <class T> T* ContainerPtrToValuePtr(void*, int32 = 0) const; template <class T> const T* ContainerPtrToValuePtr(const void*, int32 = 0) const; };
class FBoolProperty : public FProperty { public: bool GetPropertyValue(const void*) const; void SetPropertyValue(void*, bool) const; };
class FFloatProperty : public FProperty { };
class FDoubleProperty : public FProperty { };
class FStructProperty : public FProperty { public: TObjectPtr<UScriptStruct> Struct; };
class FObjectProperty : public FProperty { public: TObjectPtr<UClass> PropertyClass; UObject* GetObjectPropertyValue(const void*) const; };
template <class T> struct TBaseStructure { static UScriptStruct* Get(); };
class UFunction : public UStruct { public: uint8 NumParms; uint16 ParmsSize; };
template <class T> const T* CastField(const FProperty*);
template <class T> class TFieldIterator { public: explicit TFieldIterator(const UStruct*); explicit operator bool() const; TFieldIterator& operator++(); T* operator*() const; T* operator->() const; };
