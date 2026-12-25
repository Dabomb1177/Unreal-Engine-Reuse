#include "WorldPersistReflection.h"

#include "Components/SceneComponent.h"
#include "Engine/Level.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Pawn.h"
#include "Net/Core/PushModel/PushModel.h"
#include "Serialization/MemoryReader.h"
#include "Serialization/MemoryWriter.h"
#include "Serialization/ObjectAndNameAsStringProxyArchive.h"
#include "Serialization/StructuredArchive.h"
#include "UObject/EnumProperty.h"
#include "UObject/UnrealType.h"
#include "WorldPersistComponent.h"
#include "WorldPersistLog.h"
#include "WorldPersistSubsystem.h"
#include "WorldPersistText.h"

#include <algorithm>

using namespace reuse::worldpersist;

namespace
{
constexpr std::string_view TransformType = "WorldPersist.Transform", CustomType = "WorldPersist.Custom";
/** Marks the text of a pointer that cannot be restored. No path starts with it. */
constexpr char Unsupported = '?';
/** Structs can contain arrays of themselves. */
constexpr int32 MaxStructDepth = 8;

NameId IdOfText(const FString& Text)
{
	return MakeNameId(WorldPersistToUtf8(Text));
}

void ReadTransform(const FTransform& Transform, ValueSink& Sink)
{
	const FVector Location = Transform.GetLocation(), Scale = Transform.GetScale3D();
	const FQuat Rotation = Transform.GetRotation();
	const auto Numbers = [&Sink](const char* Name, std::initializer_list<double> List)
	{
		Sink.Key(MakeNameId(Name));
		Sink.BeginArray();
		for (const double Number : List)
		{
			Sink.Double(Number);
		}
		Sink.EndArray();
	};
	Sink.BeginStruct();
	Numbers("Location", {Location.X, Location.Y, Location.Z});
	Numbers("Rotation", {Rotation.X, Rotation.Y, Rotation.Z, Rotation.W});
	Numbers("Scale", {Scale.X, Scale.Y, Scale.Z});
	Sink.EndStruct();
}

/** Fields that are missing or make no sense keep what Transform has. */
void WriteTransform(const Value& Saved, FTransform& Transform)
{
	const auto Numbers = [&Saved](const char* Name, std::size_t Count) -> TArray<double>
	{
		TArray<double> Result;
		const Value* Found = Saved.Find(MakeNameId(Name));
		const ValueArray* List = Found ? Found->As<ValueArray>() : nullptr;
		if (List && List->size() == Count)
		{
			for (const Value& Each : *List)
			{
				const double* Number = Each.As<double>();
				if (!Number || !FMath::IsFinite(*Number))
				{
					return {};
				}
				Result.Add(*Number);
			}
		}
		return Result;
	};
	if (const TArray<double> Location = Numbers("Location", 3); Location.Num() == 3)
	{
		Transform.SetLocation(FVector(Location[0], Location[1], Location[2]));
	}
	if (const TArray<double> Rotation = Numbers("Rotation", 4); Rotation.Num() == 4)
	{
		const double Size = Rotation[0] * Rotation[0] + Rotation[1] * Rotation[1] + Rotation[2] * Rotation[2] + Rotation[3] * Rotation[3];
		if (FMath::Abs(Size - 1.) < 0.01)
		{
			Transform.SetRotation(FQuat(Rotation[0], Rotation[1], Rotation[2], Rotation[3]));
		}
	}
	if (const TArray<double> Scale = Numbers("Scale", 3); Scale.Num() == 3)
	{
		Transform.SetScale3D(FVector(Scale[0], Scale[1], Scale[2]));
	}
}

void ReadEnum(const UEnum* Enum, int64 Number, ValueSink& Sink)
{
	// By name, so that saves survive a new order. Combined flags have no name.
	const FString Name = Enum ? Enum->GetNameStringByValue(Number) : FString();
	Name.IsEmpty() ? Sink.Int(Number) : Sink.String(WorldPersistToUtf8(Name));
}

bool WriteEnum(const UEnum* Enum, const Value& Saved, int64& Number)
{
	if (const std::string* Name = Enum ? Saved.As<std::string>() : nullptr)
	{
		Number = Enum->GetValueByNameString(WorldPersistFromUtf8(*Name));
		return Number != INDEX_NONE;
	}
	Value Whole;
	if (!Convert(Saved, ValueType::Int, Whole))
	{
		return false;
	}
	Number = *Whole.As<std::int64_t>();
	return true;
}

/** Pointers that would be null cannot be elements of a set or keys of a map. */
bool IsNullPointer(const FProperty* Property, const void* Data)
{
	const FObjectPropertyBase* Pointer = CastField<FObjectPropertyBase>(Property);
	return Pointer && !CastField<FSoftObjectProperty>(Property) && !Pointer->GetObjectPropertyValue(Data);
}

/** Only for a set or map that is hashed. From the end, because the last element may take the place of a removed one. */
template <class HelperType> void RemoveAll(HelperType& Helper, const TArray<int32>& Ascending)
{
	for (int32 i = Ascending.Num() - 1; i >= 0; --i)
	{
		Helper.RemoveAt(Ascending[i]);
	}
}

/** The members of these structs are not what they are made of, so the engine writes them itself. */
bool IsNativeStruct(const FStructProperty* Property)
{
	return (Property->Struct->StructFlags & STRUCT_SerializeNative) != 0;
}

/** A component that can be somewhere else than its actor put it. */
bool IsMovablePart(const UObject& Object)
{
	const USceneComponent* Scene = Cast<USceneComponent>(&Object);
	return Scene && Scene->Mobility == EComponentMobility::Movable && Scene != Scene->GetOwner()->GetRootComponent();
}

bool CanHavePointers(const FProperty* Property, int32 Depth)
{
	if (CastField<FSoftObjectProperty>(Property))
	{
		return false;
	}
	if (CastField<FObjectPropertyBase>(Property) || Depth > MaxStructDepth)
	{
		return true;
	}
	if (const FArrayProperty* Array = CastField<FArrayProperty>(Property))
	{
		return CanHavePointers(Array->Inner, Depth + 1);
	}
	if (const FMapProperty* Map = CastField<FMapProperty>(Property))
	{
		return CanHavePointers(Map->ValueProp, Depth + 1);
	}
	const FStructProperty* Struct = CastField<FStructProperty>(Property);
	if (Struct && !IsNativeStruct(Struct))
	{
		for (TFieldIterator<FProperty> It(Struct->Struct); It; ++It)
		{
			if (CanHavePointers(*It, Depth + 1))
			{
				return true;
			}
		}
	}
	return false;
}
}

FWorldPersistReflection::FPlace FWorldPersistReflection::FPlace::Inside(std::uint64_t Next) const
{
	const std::uint64_t Mixed = (std::rotl(Path, 27) ^ Next) * 0x9E3779B97F4A7C15ull;
	return {Owner, Where, Mixed ^ (Mixed >> 32)};
}

const FWorldPersistReflection::FPlan& FWorldPersistReflection::PlanFor(const UStruct* Struct)
{
	if (const TSharedPtr<FPlan>* Known = Plans.Find(FObjectKey(Struct)))
	{
		return **Known;
	}
	const TSharedPtr<FPlan> Plan = MakeShared<FPlan>();
	// Classes are parts of their own, so that each can have a version. A struct's inherited members are its own.
	const bool bClass = Struct->IsA<UClass>();
	bool bAnyMarked = bClass;
	for (TFieldIterator<FProperty> It(Struct); It && !bAnyMarked; ++It)
	{
		bAnyMarked = It->HasAnyPropertyFlags(CPF_SaveGame);
	}
	for (TFieldIterator<FProperty> It(Struct); It; ++It)
	{
		// Inside a saved struct everything is saved, unless its author chose.
		if ((!bClass || It->GetOwnerStruct() == Struct) && (!bAnyMarked || It->HasAnyPropertyFlags(CPF_SaveGame)))
		{
			Plan->Properties.Add(*It);
			Plan->Names.Add(IdOfText(It->GetAuthoredName()));
			Plan->bHasPointers |= CanHavePointers(*It, 0);
		}
	}
	if (bClass && !Plan->Properties.IsEmpty())
	{
		Plan->Type = Memory.LearnName(WorldPersistToUtf8(Struct->GetPathName()));
	}
	Plans.Add(FObjectKey(Struct), Plan);
	return *Plan;
}

template <class VisitorType> void FWorldPersistReflection::ForEachObject(const UWorldPersistComponent& Component, VisitorType&& Visit) const
{
	AActor* Actor = Component.GetOwner();
	Visit(static_cast<UObject&>(*Actor), Actor->GetArchetype(), NameId(0));
	TArray<UActorComponent*, TInlineAllocator<16>> Parts;
	Actor->GetComponents(Parts);
	for (UActorComponent* Each : Parts)
	{
		if (Each != &Component)
		{
			Visit(static_cast<UObject&>(*Each), Each->GetArchetype(), IdOfText(Each->GetName()));
		}
	}
}

template <class VisitorType> void FWorldPersistReflection::ForEachPlan(const UObject& Object, VisitorType&& Visit)
{
	for (const UStruct* Class = Object.GetClass(); Class; Class = Class->GetSuperStruct())
	{
		const FPlan& Plan = PlanFor(Class);
		if (!Plan.Properties.IsEmpty())
		{
			Visit(Plan);
		}
	}
}

// ---------------------------------------------------------------- reading

template <class SinkType, class PartType> void FWorldPersistReflection::Walk(const UWorldPersistComponent& Component, Handle Owner, bool bTemplate,
	SinkType& Sink, PartType&& EndPart)
{
	const bool bProfile = Component.Scope == EWorldPersistScope::PlayerProfile;
	const Scope Where = bProfile ? Scope::Profile : Scope::World;
	const AActor* Actor = Component.GetOwner();
	const bool bParts = Component.bSaveComponentTransforms && !bProfile && !Actor->IsA<APawn>();
	ForEachObject(Component, [&](UObject& Object, UObject* Template, NameId Slot)
	{
		const UObject& Source = bTemplate && Template && Template->IsA(Object.GetClass()) ? *Template : Object;
		ForEachPlan(Object, [&](const FPlan& Plan)
		{
			ReadFields(Plan, &Source, FPlace{Owner, Where, Plan.Type}.Inside(Slot), Sink);
			EndPart(Slot, Plan.Type, false);
		});

		if (Slot == 0)
		{
			// A spawned actor is always made at its place, so it has no default to compare with.
			if (Component.bSaveTransform && !bProfile && Actor->GetRootComponent())
			{
				ReadTransform(Actor->GetActorTransform(), Sink);
				EndPart(Slot, MakeLongId(TransformType), bTemplate);
			}
		}
		else if (const USceneComponent* Scene = bParts && IsMovablePart(Object) ? Cast<USceneComponent>(&Source) : nullptr)
		{
			ReadTransform(Scene->GetRelativeTransform(), Sink);
			EndPart(Slot, MakeLongId(TransformType), false);
		}

		if (Object.Implements<UWorldPersistCustom>())
		{
			FWorldPersistData Data;
			if (!bTemplate)
			{
				IWorldPersistCustom::Execute_GatherPersistentData(&Object, Data);
			}
			Sink.Leaf(Value(Data.Content));
			EndPart(Slot, MakeLongId(CustomType), true);
		}
	});
}

PartList FWorldPersistReflection::Capture(const UWorldPersistComponent& Component, Handle Owner)
{
	PartList Parts;
	TreeSink Sink;
	Walk(Component, Owner, false, Sink, [&](NameId Slot, TypeId Type, bool bOpen) { Parts.push_back({Slot, Type, 1, bOpen, Sink.Take()}); });
	return Parts;
}

PartList FWorldPersistReflection::CaptureTemplate(const UWorldPersistComponent& Component)
{
	PartList Parts;
	TreeSink Sink;
	Walk(Component, 0, true, Sink, [&](NameId Slot, TypeId Type, bool bOpen)
	{
		Value Fields = Sink.Take();
		Parts.push_back({Slot, Type, 1, bOpen, bOpen ? Value::MakeStruct() : std::move(Fields)});
	});
	return Parts;
}

std::uint64_t FWorldPersistReflection::Fingerprint(const UWorldPersistComponent& Component, Handle Owner)
{
	FingerprintSink Sink;
	Walk(Component, Owner, false, Sink, [&Sink](NameId Slot, TypeId Type, bool) { Sink.Key(Slot); Sink.Int(std::int64_t(Type)); });
	return Sink.Take();
}

void FWorldPersistReflection::ReadFields(const FPlan& Plan, const void* Container, const FPlace& Place, ValueSink& Sink)
{
	Sink.BeginStruct();
	for (int32 i = 0; i < Plan.Properties.Num(); ++i)
	{
		const FProperty* Property = Plan.Properties[i];
		const FPlace Here = Place.Inside(Plan.Names[i]);
		Sink.Key(Plan.Names[i]);
		if (Property->ArrayDim == 1)
		{
			ReadProperty(Property, Property->ContainerPtrToValuePtr<void>(Container), Here, Sink);
			continue;
		}
		Sink.BeginArray();
		for (int32 Index = 0; Index < Property->ArrayDim; ++Index)
		{
			ReadProperty(Property, Property->ContainerPtrToValuePtr<void>(Container, Index), Here.Inside(uint64(Index)), Sink);
		}
		Sink.EndArray();
	}
	Sink.EndStruct();
}

void FWorldPersistReflection::ReadProperty(const FProperty* Property, const void* Data, const FPlace& Place, ValueSink& Sink)
{
	if (const FBoolProperty* Bool = CastField<FBoolProperty>(Property))
	{
		Sink.Bool(Bool->GetPropertyValue(Data));
	}
	else if (const FEnumProperty* Enum = CastField<FEnumProperty>(Property))
	{
		ReadEnum(Enum->GetEnum(), Enum->GetUnderlyingProperty()->GetSignedIntPropertyValue(Data), Sink);
	}
	else if (const FNumericProperty* Number = CastField<FNumericProperty>(Property))
	{
		if (CastField<FFloatProperty>(Property))
		{
			Sink.Float(float(Number->GetFloatingPointPropertyValue(Data)));
		}
		else if (Number->IsFloatingPoint())
		{
			Sink.Double(Number->GetFloatingPointPropertyValue(Data));
		}
		else if (const UEnum* NumberEnum = Number->GetIntPropertyEnum())
		{
			ReadEnum(NumberEnum, Number->GetSignedIntPropertyValue(Data), Sink);
		}
		else
		{
			Sink.Int(Number->GetSignedIntPropertyValue(Data));
		}
	}
	else if (const FStrProperty* Text = CastField<FStrProperty>(Property))
	{
		const FTCHARToUTF8 Converted(*Text->GetPropertyValue(Data));
		Sink.String({Converted.Get(), size_t(Converted.Length())});
	}
	else if (const FNameProperty* Name = CastField<FNameProperty>(Property))
	{
		Sink.String(WorldPersistToUtf8(Name->GetPropertyValue(Data).ToString()));
	}
	else if (const FStructProperty* Struct = CastField<FStructProperty>(Property); Struct && !IsNativeStruct(Struct))
	{
		ReadFields(PlanFor(Struct->Struct), Data, Place, Sink);
	}
	else if (const FArrayProperty* Array = CastField<FArrayProperty>(Property))
	{
		FScriptArrayHelper Helper(Array, Data);
		Sink.BeginArray();
		for (int32 Index = 0; Index < Helper.Num(); ++Index)
		{
			ReadProperty(Array->Inner, Helper.GetRawPtr(Index), Place.Inside(uint64(Index)), Sink);
		}
		Sink.EndArray();
	}
	else if (const FSetProperty* Set = CastField<FSetProperty>(Property))
	{
		FScriptSetHelper Helper(Set, Data);
		Sink.BeginArray();
		for (int32 Index = 0; Index < Helper.GetMaxIndex(); ++Index)
		{
			if (Helper.IsValidIndex(Index))
			{
				// Without an owner: whom an element means cannot be remembered once the element is null.
				ReadProperty(Set->ElementProp, Helper.GetElementPtr(Index), {0, Place.Where, 0}, Sink);
			}
		}
		Sink.EndArray();
	}
	else if (const FMapProperty* Map = CastField<FMapProperty>(Property))
	{
		FScriptMapHelper Helper(Map, Data);
		Sink.BeginArray();
		for (int32 Index = 0; Index < Helper.GetMaxIndex(); ++Index)
		{
			if (Helper.IsValidIndex(Index))
			{
				Sink.BeginArray();
				ReadProperty(Map->KeyProp, Helper.GetKeyPtr(Index), {0, Place.Where, 0}, Sink);
				ReadProperty(Map->ValueProp, Helper.GetValuePtr(Index), Place.Inside(uint64(Index)), Sink);
				Sink.EndArray();
			}
		}
		Sink.EndArray();
	}
	else if (const FObjectPropertyBase* Pointer = CastField<FObjectPropertyBase>(Property); Pointer && !CastField<FSoftObjectProperty>(Property))
	{
		ReadPointer(Pointer->GetObjectPropertyValue(Data), Place, Sink);
	}
	else
	{
		ReadNative(Property, Data, Place, Sink);
	}
}

void FWorldPersistReflection::ReadPointer(const UObject* Object, const FPlace& Place, ValueSink& Sink)
{
	const auto SendRef = [&Sink](const ObjectId& Id, const std::string* Part)
	{
		if (!Part)
		{
			Sink.Ref(Id);
			return;
		}
		Sink.BeginArray();
		Sink.Ref(Id);
		Sink.String(*Part);
		Sink.EndArray();
	};
	if (!IsValid(Object))
	{
		const ObjectId Id = Place.Owner != 0 ? Memory.SeeNull(Place.Owner, Place.Path) : ObjectId();
		SendRef(Id, Id.IsNull() ? nullptr : FindPartName(Place));
		return;
	}
	const UActorComponent* Part = Cast<UActorComponent>(Object);
	const AActor* Actor = Part ? Part->GetOwner() : Cast<AActor>(Object);
	if (Actor)
	{
		const ObjectId Id = Game.FindId(*Actor);
		if (!Id.IsNull())
		{
			const std::string Name = Part ? WorldPersistToUtf8(Part->GetName()) : std::string();
			if (Place.Owner != 0)
			{
				Memory.SetReference(Place.Owner, Place.Path, Id);
				SetPartName(Place, Part ? &Name : nullptr);
			}
			SendRef(Id, Part ? &Name : nullptr);
			return;
		}
	}
	if (Place.Owner != 0)
	{
		Memory.SetReference(Place.Owner, Place.Path, {});
	}
	const std::string Path = WorldPersistToUtf8(Object->GetPathName());
	Sink.String(Actor || Object->GetTypedOuter<ULevel>() ? Unsupported + Path : Path);
}

void FWorldPersistReflection::ReadNative(const FProperty* Property, const void* Data, const FPlace& Place, ValueSink& Sink)
{
	// The same steps as in the engine's own save games: see SaveGameToMemory and LoadGameFromMemory.
	if (CurrentVersions.empty())
	{
		TArray<uint8> Written;
		FMemoryWriter To(Written, /*bIsPersistent*/ true);
		FPackageFileVersion Engine = GPackageFileUEVersion;
		int32 Format = ECustomVersionSerializationFormat::Latest;
		To << Engine;
		To << Format;
		FCustomVersionContainer Custom = FCurrentCustomVersions::GetAll();
		Custom.Serialize(To, ECustomVersionSerializationFormat::Latest);
		CurrentVersions.assign(Written.GetData(), Written.GetData() + Written.Num());
	}
	if (!Memory.FindShared(Place.Where, CurrentVersionsId))
	{
		CurrentVersionsId = Memory.Share(Place.Where, CurrentVersions);
	}
	TArray<uint8> Written;
	FMemoryWriter To(Written, /*bIsPersistent*/ true);
	To << CurrentVersionsId;
	FObjectAndNameAsStringProxyArchive Proxy(To, false);
	Proxy.ArIsSaveGame = true;
	Proxy.ArNoDelta = true;
	Property->SerializeItem(FStructuredArchiveFromArchive(Proxy).GetSlot(), const_cast<void*>(Data));
	Sink.Raw({Written.GetData(), size_t(Written.Num())});
}

// ---------------------------------------------------------------- writing

void FWorldPersistReflection::Apply(UWorldPersistComponent& Component, const PartList& Parts, bool bWithTransform)
{
	AActor* Actor = Component.GetOwner();
	const Handle Owner = Component.Object;
	const Scope Where = Component.Scope == EWorldPersistScope::PlayerProfile ? Scope::Profile : Scope::World;
	const auto FindPart = [&Parts](NameId Slot, TypeId Type) -> const Value*
	{
		const auto Found = std::find_if(Parts.begin(), Parts.end(), [=](const Part& Each) { return Each.Slot == Slot && Each.Type == Type; });
		return Found != Parts.end() ? &Found->Fields : nullptr;
	};
	PartList Left;
	// Custom data last, so that it finds all variables in place.
	TArray<TPair<UObject*, const Value*>> Custom;
	ForEachObject(Component, [&](UObject& Object, UObject*, NameId Slot)
	{
		ForEachPlan(Object, [&](const FPlan& Plan)
		{
			if (const Value* Fields = FindPart(Slot, Plan.Type))
			{
				Value Unusable = WriteFields(Plan, &Object, FPlace{Owner, Where, Plan.Type}.Inside(Slot), *Fields, &Object);
				if (!Unusable.Fields().empty())
				{
					Left.push_back({Slot, Plan.Type, 1, false, std::move(Unusable)});
				}
			}
		});
		if (const Value* Fields = bWithTransform ? FindPart(Slot, MakeLongId(TransformType)) : nullptr)
		{
			if (Slot == 0)
			{
				FTransform Transform = Actor->GetActorTransform();
				WriteTransform(*Fields, Transform);
				if (!Transform.Equals(Actor->GetActorTransform()))
				{
					Actor->SetActorTransform(Transform, false, nullptr, ETeleportType::TeleportPhysics);
				}
			}
			else if (USceneComponent* Scene = IsMovablePart(Object) ? Cast<USceneComponent>(&Object) : nullptr)
			{
				FTransform Transform = Scene->GetRelativeTransform();
				WriteTransform(*Fields, Transform);
				Scene->SetRelativeTransform(Transform);
			}
		}
		if (const Value* Fields = Object.Implements<UWorldPersistCustom>() ? FindPart(Slot, MakeLongId(CustomType)) : nullptr)
		{
			Custom.Add({&Object, Fields});
		}
	});
	Memory.KeepUnfit(Owner, Left);
	for (const TPair<UObject*, const Value*>& Each : Custom)
	{
		FWorldPersistData Data;
		Data.Content = *Each.Value;
		IWorldPersistCustom::Execute_ApplyPersistentData(Each.Key, Data);
	}
	if (Actor->GetIsReplicated())
	{
		// An actor that starts dormant sends its first state only when it is told that there is news.
		Actor->FlushNetDormancy();
	}
}

Value FWorldPersistReflection::WriteFields(const FPlan& Plan, void* Container, const FPlace& Place, const Value& Fields, UObject* Changed)
{
	Value Left = Value::MakeStruct();
	for (int32 i = 0; i < Plan.Properties.Num(); ++i)
	{
		const FProperty* Property = Plan.Properties[i];
		const Value* Saved = Fields.Find(Plan.Names[i]);
		if (!Saved || Saved->IsNull())
		{
			continue;
		}
		const FPlace Here = Place.Inside(Plan.Names[i]);
		const FStructProperty* Struct = Property->ArrayDim == 1 && Saved->IsStruct() ? CastField<FStructProperty>(Property) : nullptr;
		bool bFits = true;
		if (Struct && !IsNativeStruct(Struct))
		{
			Value Inner = WriteFields(PlanFor(Struct->Struct), Property->ContainerPtrToValuePtr<void>(Container), Here, *Saved, nullptr);
			if (!Inner.Fields().empty())
			{
				Left.Set(Plan.Names[i], std::move(Inner));
			}
		}
		else if (Property->ArrayDim == 1)
		{
			bFits = WriteProperty(Property, Property->ContainerPtrToValuePtr<void>(Container), Here, *Saved);
		}
		else if (const ValueArray* List = Saved->As<ValueArray>())
		{
			for (int32 Index = 0; Index < FMath::Min(Property->ArrayDim, int32(List->size())); ++Index)
			{
				bFits &= WriteProperty(Property, Property->ContainerPtrToValuePtr<void>(Container, Index), Here.Inside(uint64(Index)), (*List)[Index]);
			}
		}
		if (!bFits)
		{
			Left.Set(Plan.Names[i], *Saved);
			if (const FString Path = Property->GetPathName(); !Unfit.Contains(Path))
			{
				Unfit.Add(Path);
				UE_LOG(LogWorldPersist, Warning, TEXT("A saved value of %s does not fit. It stays in the save until the variable changes. If you changed its type, add a migration."), *Path);
			}
		}
		if (Changed && Property->HasAnyPropertyFlags(CPF_Net))
		{
			MARK_PROPERTY_DIRTY(Changed, Property);
		}
	}
	return Left;
}

bool FWorldPersistReflection::WriteProperty(const FProperty* Property, void* Data, const FPlace& Place, const Value& Saved)
{
	Value Fitting;
	if (const FBoolProperty* Bool = CastField<FBoolProperty>(Property))
	{
		if (!Convert(Saved, ValueType::Bool, Fitting))
		{
			return false;
		}
		Bool->SetPropertyValue(Data, *Fitting.As<bool>());
		return true;
	}
	const FEnumProperty* Enum = CastField<FEnumProperty>(Property);
	const FNumericProperty* Number = Enum ? Enum->GetUnderlyingProperty() : CastField<FNumericProperty>(Property);
	if (Number)
	{
		if (Number->IsFloatingPoint())
		{
			if (!Convert(Saved, ValueType::Double, Fitting))
			{
				return false;
			}
			Number->SetFloatingPointPropertyValue(Data, *Fitting.As<double>());
			return true;
		}
		int64 Whole = 0;
		if (!WriteEnum(Enum ? Enum->GetEnum() : Number->GetIntPropertyEnum(), Saved, Whole))
		{
			return false;
		}
		const int64 Before = Number->GetSignedIntPropertyValue(Data);
		Number->SetIntPropertyValue(Data, Whole);
		if (Number->GetSignedIntPropertyValue(Data) != Whole)
		{
			// The type is smaller than the one that was saved.
			Number->SetIntPropertyValue(Data, Before);
			return false;
		}
		return true;
	}
	if (const FStrProperty* Text = CastField<FStrProperty>(Property))
	{
		if (!Convert(Saved, ValueType::String, Fitting))
		{
			return false;
		}
		Text->SetPropertyValue(Data, WorldPersistFromUtf8(*Fitting.As<std::string>()));
		return true;
	}
	if (const FNameProperty* Name = CastField<FNameProperty>(Property))
	{
		const std::string* Content = Saved.As<std::string>();
		if (!Content || Content->size() >= NAME_SIZE)
		{
			return false;
		}
		Name->SetPropertyValue(Data, FName(WorldPersistFromUtf8(*Content)));
		return true;
	}
	if (const FStructProperty* Struct = CastField<FStructProperty>(Property); Struct && !IsNativeStruct(Struct))
	{
		if (!Saved.IsStruct())
		{
			return false;
		}
		WriteFields(PlanFor(Struct->Struct), Data, Place, Saved, nullptr);
		return true;
	}

	const FArrayProperty* Array = CastField<FArrayProperty>(Property);
	const FSetProperty* Set = CastField<FSetProperty>(Property);
	const FMapProperty* Map = CastField<FMapProperty>(Property);
	if (Array || Set || Map)
	{
		const ValueArray* List = Saved.As<ValueArray>();
		if (!List)
		{
			return false;
		}
		bool bFits = true;
		if (Array)
		{
			FScriptArrayHelper Helper(Array, Data);
			Helper.EmptyValues();
			Helper.Resize(int32(List->size()));
			for (int32 Index = 0; Index < Helper.Num(); ++Index)
			{
				bFits &= WriteProperty(Array->Inner, Helper.GetRawPtr(Index), Place.Inside(uint64(Index)), (*List)[Index]);
			}
		}
		else if (Set)
		{
			FScriptSetHelper Helper(Set, Data);
			TArray<int32> Unusable;
			Helper.EmptyElements();
			for (const Value& Each : *List)
			{
				const int32 Index = Helper.AddDefaultValue_Invalid_NeedsRehash();
				const bool bElementFits = WriteProperty(Set->ElementProp, Helper.GetElementPtr(Index), {0, Place.Where, 0}, Each);
				if (!bElementFits || IsNullPointer(Set->ElementProp, Helper.GetElementPtr(Index)))
				{
					Unusable.Add(Index);
				}
				bFits &= bElementFits;
			}
			Helper.Rehash();
			RemoveAll(Helper, Unusable);
		}
		else
		{
			FScriptMapHelper Helper(Map, Data);
			TArray<int32> Unusable;
			Helper.EmptyValues();
			for (const Value& Each : *List)
			{
				const ValueArray* Pair = Each.As<ValueArray>();
				if (!Pair || Pair->size() != 2)
				{
					bFits = false;
					continue;
				}
				const int32 Index = Helper.AddDefaultValue_Invalid_NeedsRehash();
				const bool bPairFits = WriteProperty(Map->KeyProp, Helper.GetKeyPtr(Index), {0, Place.Where, 0}, (*Pair)[0])
					&& WriteProperty(Map->ValueProp, Helper.GetValuePtr(Index), Place.Inside(uint64(Index)), (*Pair)[1]);
				if (!bPairFits || IsNullPointer(Map->KeyProp, Helper.GetKeyPtr(Index)))
				{
					Unusable.Add(Index);
				}
				bFits &= bPairFits;
			}
			Helper.Rehash();
			RemoveAll(Helper, Unusable);
		}
		return bFits;
	}
	if (const FObjectPropertyBase* Pointer = CastField<FObjectPropertyBase>(Property); Pointer && !CastField<FSoftObjectProperty>(Property))
	{
		return WritePointer(Pointer, Data, Place, Saved);
	}
	return WriteNative(Property, Data, Place, Saved);
}

UObject* FWorldPersistReflection::FindTarget(const ObjectId& Id, const std::string& Part) const
{
	AActor* Actor = Id.IsNull() ? nullptr : Game.FindActor(Id);
	if (!Actor || Part.empty())
	{
		return Actor;
	}
	TArray<UActorComponent*, TInlineAllocator<16>> Parts;
	Actor->GetComponents(Parts);
	UActorComponent** Found = Parts.FindByPredicate([Name = MakeNameId(Part)](const UActorComponent* Each) { return IdOfText(Each->GetName()) == Name; });
	return Found ? *Found : nullptr;
}

bool FWorldPersistReflection::WritePointer(const FObjectPropertyBase* Property, void* Data, const FPlace& Place, const Value& Saved)
{
	UObject* Object = nullptr;
	if (const std::string* Path = Saved.As<std::string>())
	{
		if (!Path->empty() && Path->front() == Unsupported)
		{
			UE_LOG(LogWorldPersist, Warning, TEXT("%s pointed to %s, which has no World Persist component. The pointer was not restored."),
				*Property->GetPathName(), *WorldPersistFromUtf8(Path->substr(1)));
			return true;
		}
		Object = LoadObject<UObject>(nullptr, *WorldPersistFromUtf8(*Path));
		if (!Object)
		{
			return false;
		}
	}
	else
	{
		const ValueArray* Pair = Saved.As<ValueArray>();
		const bool bPart = Pair && Pair->size() == 2;
		const ObjectId* Id = (bPart ? Pair->front() : Saved).As<ObjectId>();
		const std::string* Part = bPart ? Pair->back().As<std::string>() : nullptr;
		if (!Id || (bPart && !Part))
		{
			return false;
		}
		if (Place.Owner != 0)
		{
			// Null until the target is there. Reconnect sets it then.
			Memory.SetReference(Place.Owner, Place.Path, *Id);
			SetPartName(Place, Part);
		}
		Object = FindTarget(*Id, Part ? *Part : std::string());
	}
	// A save must not be able to put an object of another class there.
	const FClassProperty* ClassPointer = CastField<FClassProperty>(Property);
	const UClass* AsClass = Cast<UClass>(Object);
	if (Object && (!Object->IsA(Property->PropertyClass) || (ClassPointer && !(AsClass && AsClass->IsChildOf(ClassPointer->MetaClass)))))
	{
		return false;
	}
	Property->SetObjectPropertyValue(Data, Object);
	return true;
}

bool FWorldPersistReflection::WriteNative(const FProperty* Property, void* Data, const FPlace& Place, const Value& Saved)
{
	const Bytes* Content = Saved.As<Bytes>();
	if (!Content || Content->size() < sizeof(std::uint64_t))
	{
		return false;
	}
	const TArray<uint8> Written(Content->data(), int32(Content->size()));
	FMemoryReader From(Written, /*bIsPersistent*/ true);
	uint64 VersionId = 0;
	From << VersionId;
	TSharedPtr<FVersions> Versions = ReadVersions.FindRef(VersionId);
	if (!Versions)
	{
		const Bytes* Shared = Memory.FindShared(Place.Where, VersionId);
		if (!Shared)
		{
			return false;
		}
		const TArray<uint8> Table(Shared->data(), int32(Shared->size()));
		FMemoryReader FromTable(Table, /*bIsPersistent*/ true);
		Versions = MakeShared<FVersions>();
		int32 Format = 0;
		FromTable << Versions->Engine;
		FromTable << Format;
		Versions->Custom.Serialize(FromTable, ECustomVersionSerializationFormat::Type(Format));
		ReadVersions.Add(VersionId, Versions);
	}
	From.SetUEVer(Versions->Engine);
	From.SetCustomVersions(Versions->Custom);
	FObjectAndNameAsStringProxyArchive Proxy(From, true);
	Proxy.ArIsSaveGame = true;
	Proxy.ArNoDelta = true;
	Property->SerializeItem(FStructuredArchiveFromArchive(Proxy).GetSlot(), Data);
	return !From.IsError() && !Proxy.IsError();
}

// ---------------------------------------------------------------- pointers

const std::string* FWorldPersistReflection::FindPartName(const FPlace& Place) const
{
	const TMap<uint64, std::string>* Names = PartNames.Find(Place.Owner);
	return Names ? Names->Find(Place.Path) : nullptr;
}

void FWorldPersistReflection::SetPartName(const FPlace& Place, const std::string* Name)
{
	if (Name)
	{
		PartNames.FindOrAdd(Place.Owner).Add(Place.Path, *Name);
	}
	else if (TMap<uint64, std::string>* Names = PartNames.Find(Place.Owner))
	{
		Names->Remove(Place.Path);
	}
}

template <class VisitorType> void FWorldPersistReflection::ForEachPointer(const UWorldPersistComponent& Component, VisitorType&& Visit)
{
	const Scope Where = Component.Scope == EWorldPersistScope::PlayerProfile ? Scope::Profile : Scope::World;
	ForEachObject(Component, [&](UObject& Object, UObject*, NameId Slot)
	{
		ForEachPlan(Object, [&](const FPlan& Plan)
		{
			const FPlace Place = FPlace{Component.Object, Where, Plan.Type}.Inside(Slot);
			for (int32 i = 0; Plan.bHasPointers && i < Plan.Properties.Num(); ++i)
			{
				const FProperty* Property = Plan.Properties[i];
				const FPlace Here = Place.Inside(Plan.Names[i]);
				const auto VisitHere = [&](const FObjectPropertyBase* Pointer, void* Data, const FPlace& At) { Visit(Object, Property, Pointer, Data, At); };
				for (int32 Index = 0; Index < Property->ArrayDim; ++Index)
				{
					VisitPointers(Property, Property->ContainerPtrToValuePtr<void>(&Object, Index), Property->ArrayDim == 1 ? Here : Here.Inside(uint64(Index)), VisitHere);
				}
			}
		});
	});
}

template <class VisitorType> void FWorldPersistReflection::VisitPointers(const FProperty* Property, void* Data, const FPlace& Place, VisitorType&& Visit)
{
	if (CastField<FSoftObjectProperty>(Property))
	{
		return;
	}
	if (const FObjectPropertyBase* Pointer = CastField<FObjectPropertyBase>(Property))
	{
		Visit(Pointer, Data, Place);
	}
	else if (const FStructProperty* Struct = CastField<FStructProperty>(Property); Struct && !IsNativeStruct(Struct))
	{
		const FPlan& Plan = PlanFor(Struct->Struct);
		for (int32 i = 0; Plan.bHasPointers && i < Plan.Properties.Num(); ++i)
		{
			const FProperty* Member = Plan.Properties[i];
			const FPlace Here = Place.Inside(Plan.Names[i]);
			for (int32 Index = 0; Index < Member->ArrayDim; ++Index)
			{
				VisitPointers(Member, Member->ContainerPtrToValuePtr<void>(Data, Index), Member->ArrayDim == 1 ? Here : Here.Inside(uint64(Index)), Visit);
			}
		}
	}
	else if (const FArrayProperty* Array = CastField<FArrayProperty>(Property); Array && CanHavePointers(Array->Inner, 0))
	{
		FScriptArrayHelper Helper(Array, Data);
		for (int32 Index = 0; Index < Helper.Num(); ++Index)
		{
			VisitPointers(Array->Inner, Helper.GetRawPtr(Index), Place.Inside(uint64(Index)), Visit);
		}
	}
	else if (const FMapProperty* Map = CastField<FMapProperty>(Property); Map && CanHavePointers(Map->ValueProp, 0))
	{
		FScriptMapHelper Helper(Map, Data);
		for (int32 Index = 0; Index < Helper.GetMaxIndex(); ++Index)
		{
			if (Helper.IsValidIndex(Index))
			{
				VisitPointers(Map->ValueProp, Helper.GetValuePtr(Index), Place.Inside(uint64(Index)), Visit);
			}
		}
	}
}

bool FWorldPersistReflection::HasPointers(const UWorldPersistComponent& Component)
{
	bool bAny = false;
	ForEachObject(Component, [&](UObject& Object, UObject*, NameId)
	{
		ForEachPlan(Object, [&bAny](const FPlan& Plan) { bAny |= Plan.bHasPointers; });
	});
	return bAny;
}

void FWorldPersistReflection::NotePointers(const UWorldPersistComponent& Component)
{
	TreeSink Ignored;
	ForEachPointer(Component, [&](UObject&, const FProperty*, const FObjectPropertyBase* Pointer, void* Data, const FPlace& Place)
	{
		ReadPointer(Pointer->GetObjectPropertyValue(Data), Place, Ignored);
		Ignored.Take();
	});
}

void FWorldPersistReflection::Reconnect(UWorldPersistComponent& Component, const ObjectId& Target)
{
	bool bChanged = false;
	ForEachPointer(Component, [&](UObject& Object, const FProperty* Outermost, const FObjectPropertyBase* Pointer, void* Data, const FPlace& Place)
	{
		if (Memory.GetReference(Place.Owner, Place.Path) != Target || IsValid(Pointer->GetObjectPropertyValue(Data)))
		{
			return;
		}
		const std::string* Part = FindPartName(Place);
		UObject* Found = FindTarget(Target, Part ? *Part : std::string());
		if (Found && Found->IsA(Pointer->PropertyClass))
		{
			Pointer->SetObjectPropertyValue(Data, Found);
			bChanged = true;
			if (Outermost->HasAnyPropertyFlags(CPF_Net))
			{
				MARK_PROPERTY_DIRTY(&Object, Outermost);
			}
		}
	});
	if (bChanged && Component.GetOwner()->GetIsReplicated())
	{
		Component.GetOwner()->FlushNetDormancy();
	}
}

FTransform FWorldPersistReflection::FindTransform(const PartList& Parts)
{
	FTransform Transform;
	for (const Part& Each : Parts)
	{
		if (Each.Slot == 0 && Each.Type == MakeLongId(TransformType))
		{
			WriteTransform(Each.Fields, Transform);
		}
	}
	return Transform;
}
