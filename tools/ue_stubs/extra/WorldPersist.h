// What Plugins/WorldPersist needs beyond UEStub.h. Written from knowledge of the public API.
#pragma once

// Members that UEStub.h's classes do not declare. A class cannot be reopened, so each name becomes a declared
// member with the same shape. The checks that remain are the object's class, the arguments and the result.
#define GetArchetype() GetOuter()
#define GetRelativeTransform() GetSocketTransform(FName())
#define SetRelativeTransform(T) SetWorldTransform(T)
#define IsNetStartupActor() IsActorBeingDestroyed()
#define IsChildActor() IsActorBeingDestroyed()
#define IsPartitionedWorld() HasBegunPlay()
#define InitializeStandalone(Name, Package) FindFunction(CheckStandaloneArguments(Name, Package))
#define Shutdown() RemoveFromRoot()
#define StructFlags GetStructureSize()
#define SetUEVer(V) SerializeBits((void*)&Checked<FPackageFileVersion>(V), 0)
#define SetCustomVersions(V) SerializeBits((void*)&Checked<FCustomVersionContainer>(V), 0)
#define IsFinite(V) Abs(V)
#define RF_WasLoaded RF_Transient
#define Equals(T) GetLocation().Equals((T).GetLocation())
#define Mobility GetOwner()->GetUniqueID()
#define bDeferConstruction ObjectFlags = RF_Transient; [[maybe_unused]] const bool bDeferred
template <class T> const T& Checked(const T&);

#define MAX_int32 (2147483647)
#define MAX_uint64 (18446744073709551615ull)
#define NAME_SIZE 1024
#define MARK_PROPERTY_DIRTY(Object, Property) ((void)static_cast<const UObject*>(Object), (void)static_cast<const FProperty*>(Property))
namespace EComponentMobility { enum Type : uint32 { Static, Stationary, Movable }; }
struct FObjectKey { FObjectKey(const UObject*); bool operator==(const FObjectKey&) const; }; uint32 GetTypeHash(const FObjectKey&);
namespace ETeleportType { enum Type : int { None, TeleportPhysics, ResetPhysics }; }

struct FPackageFileVersion { }; extern const FPackageFileVersion GPackageFileUEVersion; FArchive& operator<<(FArchive&, FPackageFileVersion&);
class FCustomVersionContainer { public: void Serialize(FArchive&); };
struct FCurrentCustomVersions { static FCustomVersionContainer GetAll(); };
struct FStructuredArchiveSlot { }; class FStructuredArchiveFromArchive { public: explicit FStructuredArchiveFromArchive(FArchive&); FStructuredArchiveSlot GetSlot(); };

enum EPropertyFlags : uint64 { CPF_Net = 0x20, CPF_SaveGame = 0x1000000 }; enum EStructFlags { STRUCT_SerializeNative = 0x100 };
class FProperty { public: int32 ArrayDim; bool HasAnyPropertyFlags(uint64) const; FString GetAuthoredName() const; FString GetPathName() const; template <class T> T* ContainerPtrToValuePtr(void*, int32 = 0) const; template <class T> const T* ContainerPtrToValuePtr(const void*, int32 = 0) const; void SerializeItem(FStructuredArchiveSlot, void*, const void* = nullptr) const; };
class FBoolProperty : public FProperty { public: bool GetPropertyValue(const void*) const; void SetPropertyValue(void*, bool) const; };
class FNumericProperty : public FProperty { public: bool IsFloatingPoint() const; UEnum* GetIntPropertyEnum() const; int64 GetSignedIntPropertyValue(const void*) const; double GetFloatingPointPropertyValue(const void*) const; void SetIntPropertyValue(void*, int64) const; void SetFloatingPointPropertyValue(void*, double) const; };
class FFloatProperty : public FNumericProperty { };
class FEnumProperty : public FProperty { public: UEnum* GetEnum() const; FNumericProperty* GetUnderlyingProperty() const; };
class FStrProperty : public FProperty { public: const FString& GetPropertyValue(const void*) const; void SetPropertyValue(void*, const FString&) const; };
class FNameProperty : public FProperty { public: const FName& GetPropertyValue(const void*) const; void SetPropertyValue(void*, const FName&) const; };
class FStructProperty : public FProperty { public: TObjectPtr<UScriptStruct> Struct; };
class FArrayProperty : public FProperty { public: FProperty* Inner; }; class FSetProperty : public FProperty { public: FProperty* ElementProp; }; class FMapProperty : public FProperty { public: FProperty* KeyProp; FProperty* ValueProp; };
class FObjectPropertyBase : public FProperty { public: TObjectPtr<UClass> PropertyClass; UObject* GetObjectPropertyValue(const void*) const; void SetObjectPropertyValue(void*, UObject*) const; };
class FSoftObjectProperty : public FObjectPropertyBase { }; class FClassProperty : public FObjectPropertyBase { public: TObjectPtr<UClass> MetaClass; };
template <class T> const T* CastField(const FProperty*);
struct FScriptArrayHelper { FScriptArrayHelper(const FArrayProperty*, const void*); int32 Num() const; uint8* GetRawPtr(int32); void EmptyValues(int32 = 0); void Resize(int32); };
struct FScriptSetHelper { FScriptSetHelper(const FSetProperty*, const void*); int32 GetMaxIndex() const; bool IsValidIndex(int32) const; uint8* GetElementPtr(int32); void EmptyElements(int32 = 0); int32 AddDefaultValue_Invalid_NeedsRehash(); void RemoveAt(int32, int32 = 1); void Rehash(); };
struct FScriptMapHelper { FScriptMapHelper(const FMapProperty*, const void*); int32 GetMaxIndex() const; bool IsValidIndex(int32) const; uint8* GetKeyPtr(int32); uint8* GetValuePtr(int32); void EmptyValues(int32 = 0); int32 AddDefaultValue_Invalid_NeedsRehash(); void RemoveAt(int32, int32 = 1); void Rehash(); };
enum class EFieldIterationFlags : uint8 { None = 0, IncludeSuper = 1, Default = 7 };
template <class T> struct TFieldIterator { explicit TFieldIterator(const UStruct*, EFieldIterationFlags = EFieldIterationFlags::Default); explicit operator bool() const; TFieldIterator& operator++(); T* operator*() const; T* operator->() const; };

struct FSoftClassPath : FSoftObjectPath { explicit FSoftClassPath(const FString&); template <class T> UClass* TryLoadClass() const; };
class UPackage : public UObject { }; UPackage* CreatePackage(const TCHAR*); FName CheckStandaloneArguments(const TCHAR*, UPackage*);
struct FPackageName { static bool DoesPackageExist(const FString&); };
class AWorldSettings : public AInfo { public: virtual void NotifyBeginPlay(); static UClass* StaticClass(); };
struct FWorldDelegates { static TStubMulticast<ULevel*, UWorld*> LevelAddedToWorld; static TStubMulticast<UWorld*> OnWorldBeginTearDown; };

using FTickerDelegate = TStubDelegate<bool, float>;
struct FTSTicker { struct FDelegateHandle { }; static FTSTicker& GetCoreTicker(); FDelegateHandle AddTicker(const FTickerDelegate&, float = 0.f); static void RemoveTicker(FDelegateHandle); };
class IFileHandle { public: virtual ~IFileHandle(); virtual int64 Size() = 0; virtual bool Read(uint8*, int64) = 0; virtual bool Write(const uint8*, int64) = 0; virtual bool Flush(const bool = false) = 0; };
class IPlatformFile { public: virtual ~IPlatformFile(); bool FileExists(const TCHAR*); bool DirectoryExists(const TCHAR*); bool DeleteFile(const TCHAR*); bool MoveFile(const TCHAR* To, const TCHAR* From); bool CreateDirectoryTree(const TCHAR*); bool DeleteDirectory(const TCHAR*); bool DeleteDirectoryRecursively(const TCHAR*); IFileHandle* OpenRead(const TCHAR*, bool = false); IFileHandle* OpenWrite(const TCHAR*, bool = false, bool = false); bool IterateDirectory(const TCHAR*, TFunctionRef<bool(const TCHAR*, bool)>); };
struct FPlatformFileManager { static FPlatformFileManager& Get(); IPlatformFile& GetPlatformFile(); };
namespace UE::Tasks { enum class ETaskPriority : int8 { High, Normal, BackgroundHigh, BackgroundNormal }; class FPipe { public: explicit FPipe(const TCHAR*); template <class F> void Launch(const TCHAR*, F&& Body, ETaskPriority = ETaskPriority::Normal) { Body(); } bool WaitUntilEmpty(); }; }

