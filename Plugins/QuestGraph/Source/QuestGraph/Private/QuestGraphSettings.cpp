#include "QuestGraphSettings.h"

#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "QuestGraphTypes.h"

DEFINE_LOG_CATEGORY(LogQuestGraph);

FName UQuestGraphSettings::GetCategoryName() const { return TEXT("Plugins"); }

TArray<FString> UQuestGraphSettings::FindFiles()
{
	TArray<FString> Names;
	IFileManager::Get().FindFiles(Names, *PathOf(TEXT("*")), true, false);
	for (FString& Name : Names)
	{
		Name = FPaths::GetBaseFilename(Name);
	}
	Names.Sort();
	return Names;
}

FString UQuestGraphSettings::PathOf(const FString& Name)
{
	return FPaths::Combine(FPaths::ProjectDir(), GetDefault<UQuestGraphSettings>()->Folder, Name + TEXT(".quest"));
}

bool UQuestGraphSettings::ReadFile(const FString& Name, std::string& Text)
{
	const FString Path = PathOf(Name);
	TArray<uint8> Bytes;
	if (!FPaths::FileExists(Path) || !FFileHelper::LoadFileToArray(Bytes, *Path))
	{
		return false;
	}
	Text.assign(reinterpret_cast<const char*>(Bytes.GetData()), Bytes.Num());
	return true;
}
