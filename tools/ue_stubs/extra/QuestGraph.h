// What Plugins/QuestGraph needs beyond UEStub.h. Written from knowledge of the public API.
#pragma once

// Members that UEStub.h's classes do not declare. A class cannot be reopened, so each name becomes a declared
// member with the same shape. What remains checked is the object's class and the arguments.
#define GetOverlappingComponents(Out) GetComponents(Out)
#define SetPlayerName(Name) ActorHasTag(FName(Name)) // both take one text
