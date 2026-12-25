#pragma once

#include "CoreMinimal.h"
#include "Core/PersistWorld.h"
#include "Serialization/CustomVersion.h"
#include "UObject/ObjectKey.h"
#include "UObject/ObjectVersion.h"

class AActor;
class FProperty;
class FObjectPropertyBase;
class UStruct;
class UWorldPersistComponent;
class UWorldPersistSubsystem;

/** Turns what an actor saves into values and back. One walk over the properties serves saving and comparing. */
class FWorldPersistReflection
{
public:
	FWorldPersistReflection(UWorldPersistSubsystem& InGame, reuse::worldpersist::PersistentWorld& InMemory) : Game(InGame), Memory(InMemory) {}

	/** Everything the actor saves, as it is now. Remembers whom its pointers mean when Owner is not 0. */
	reuse::worldpersist::PartList Capture(const UWorldPersistComponent& Component, reuse::worldpersist::Handle Owner);
	/** The same as the actor's class and its component templates have it, before anything happened to this actor. */
	reuse::worldpersist::PartList CaptureTemplate(const UWorldPersistComponent& Component);
	/** Changes when anything in Capture would. */
	std::uint64_t Fingerprint(const UWorldPersistComponent& Component, reuse::worldpersist::Handle Owner);

	/** What does not fit stays in the save, and the variable keeps what it has. */
	void Apply(UWorldPersistComponent& Component, const reuse::worldpersist::PartList& Parts, bool bWithTransform);
	/** Whether anything the actor saves is a pointer to an object. */
	bool HasPointers(const UWorldPersistComponent& Component);
	void NotePointers(const UWorldPersistComponent& Component);
	/** Target is live now: sets the pointers of the actor that mean it. */
	void Reconnect(UWorldPersistComponent& Component, const reuse::worldpersist::ObjectId& Target);

	/** Where a saved actor was. */
	static FTransform FindTransform(const reuse::worldpersist::PartList& Parts);

	/** Owner left. */
	void Forget(reuse::worldpersist::Handle Owner) { PartNames.Remove(Owner); }
	/** The editor may change a class at any time, which would leave dangling properties here. */
	void ForgetClasses() { Plans.Reset(); }

private:
	struct FPlan
	{
		reuse::worldpersist::TypeId Type = 0;
		TArray<FProperty*> Properties;
		TArray<reuse::worldpersist::NameId> Names;
		bool bHasPointers = false;
	};
	/** The versions of the engine's own formats that some bytes were written with. */
	struct FVersions
	{
		FPackageFileVersion Engine;
		FCustomVersionContainer Custom;
	};
	/** The object being walked, and a number that tells its properties apart from all others of its owner. */
	struct FPlace
	{
		reuse::worldpersist::Handle Owner = 0;
		reuse::worldpersist::Scope Where = reuse::worldpersist::Scope::World;
		std::uint64_t Path = 0;

		FPlace Inside(std::uint64_t Next) const;
	};

	/** The SaveGame properties that Struct itself declares. */
	const FPlan& PlanFor(const UStruct* Struct);
	/** Visit(Object, Template, Slot) for the actor and each of its components. */
	template <class VisitorType> void ForEachObject(const UWorldPersistComponent& Component, VisitorType&& Visit) const;
	/** Visit(Class, Plan) for each class of Object that has something to save. */
	template <class VisitorType> void ForEachPlan(const UObject& Object, VisitorType&& Visit);
	/** Visit(Property, Pointer, Place) for each object pointer that can be set again later. */
	template <class VisitorType> void ForEachPointer(const UWorldPersistComponent& Component, VisitorType&& Visit);
	template <class VisitorType> void VisitPointers(const FProperty* Property, void* Data, const FPlace& Place, VisitorType&& Visit);

	template <class SinkType, class PartType> void Walk(const UWorldPersistComponent& Component, reuse::worldpersist::Handle Owner, bool bTemplate,
		SinkType& Sink, PartType&& EndPart);
	void ReadFields(const FPlan& Plan, const void* Container, const FPlace& Place, reuse::worldpersist::ValueSink& Sink);
	void ReadProperty(const FProperty* Property, const void* Data, const FPlace& Place, reuse::worldpersist::ValueSink& Sink);
	void ReadPointer(const UObject* Object, const FPlace& Place, reuse::worldpersist::ValueSink& Sink);
	void ReadNative(const FProperty* Property, const void* Data, const FPlace& Place, reuse::worldpersist::ValueSink& Sink);

	/** Returns the fields that did not fit. */
	reuse::worldpersist::Value WriteFields(const FPlan& Plan, void* Container, const FPlace& Place, const reuse::worldpersist::Value& Fields, UObject* Changed);
	/** False when the value does not fit. The property then keeps what it has. */
	bool WriteProperty(const FProperty* Property, void* Data, const FPlace& Place, const reuse::worldpersist::Value& Saved);
	bool WritePointer(const FObjectPropertyBase* Property, void* Data, const FPlace& Place, const reuse::worldpersist::Value& Saved);
	bool WriteNative(const FProperty* Property, void* Data, const FPlace& Place, const reuse::worldpersist::Value& Saved);
	/** The component that a pointer to a component means. Null for a pointer to an actor. */
	const std::string* FindPartName(const FPlace& Place) const;
	void SetPartName(const FPlace& Place, const std::string* Name);
	/** The actor with this id, or its component called Part. Null when it is not loaded. */
	UObject* FindTarget(const reuse::worldpersist::ObjectId& Id, const std::string& Part) const;

	UWorldPersistSubsystem& Game;
	reuse::worldpersist::PersistentWorld& Memory;
	TMap<FObjectKey, TSharedPtr<FPlan>> Plans;
	TMap<uint64, TSharedPtr<FVersions>> ReadVersions;
	reuse::worldpersist::Bytes CurrentVersions;
	/** Of CurrentVersions in the save. */
	uint64 CurrentVersionsId = 0;
	/** Properties whose saved value did not fit. One line in the log for each is enough. */
	TSet<FString> Unfit;
	/** For pointers to components: which component of the actor is meant. By place. */
	TMap<uint64, TMap<uint64, std::string>> PartNames;
};
