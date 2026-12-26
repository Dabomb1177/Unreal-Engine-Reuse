// What Plugins/RoundDirector needs beyond UEStub.h.
#pragma once

class UArrowComponent : public UPrimitiveComponent { public: static UClass* StaticClass(); };

// Reflection, to call functions of a component by their names.
enum EPropertyFlags : uint64 { CPF_Parm = 0x80, CPF_OutParm = 0x100, CPF_ReturnParm = 0x400 };
class FProperty { public: bool HasAnyPropertyFlags(uint64 FlagsToCheck) const; template <class T> T* ContainerPtrToValuePtr(void*, int32 = 0) const; template <class T> const T* ContainerPtrToValuePtr(const void*, int32 = 0) const; };
class FBoolProperty : public FProperty { public: bool GetPropertyValue(const void*) const; void SetPropertyValue(void*, bool) const; };
class FFloatProperty : public FProperty { };
class FDoubleProperty : public FProperty { };
class FStructProperty : public FProperty { public: TObjectPtr<UScriptStruct> Struct; };
template <class T> struct TBaseStructure { static UScriptStruct* Get(); };
class UFunction : public UStruct { public: uint8 NumParms; uint16 ParmsSize; };
template <class T> const T* CastField(const FProperty*);
template <class T> class TFieldIterator { public: explicit TFieldIterator(const UStruct*); explicit operator bool() const; TFieldIterator& operator++(); T* operator*() const; T* operator->() const; };
