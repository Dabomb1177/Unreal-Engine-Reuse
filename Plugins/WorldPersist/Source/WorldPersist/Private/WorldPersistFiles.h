#pragma once

#include "CoreMinimal.h"
#include "Core/PersistStorage.h"
#include "GenericPlatform/GenericPlatformFile.h"
#include "Templates/UniquePtr.h"

/**
 * Ordinary files below one folder. Safe to use from any thread, by one thread at a time. Only one at a time can have a
 * folder, also between processes. For the others every call fails, so they never mix their saves with those of the first.
 */
class FWorldPersistFiles final : public reuse::worldpersist::IFileSystem
{
public:
	explicit FWorldPersistFiles(const FString& InRoot);

	virtual bool List(const std::string& Folder, std::vector<std::string>& Names) override;
	virtual ReadStatus Read(const std::string& Path, reuse::worldpersist::Bytes& Content) override;
	virtual bool Append(const std::string& Path, const std::uint8_t* Data, std::size_t Size) override;
	virtual bool Flush(const std::string& Path) override;
	virtual bool Rename(const std::string& From, const std::string& To) override;
	virtual bool Remove(const std::string& Path) override;

private:
	FString Full(const std::string& Path) const;

	const FString Root;
	/** Open for writing for as long as this lives. Nobody else can open it then. */
	TUniquePtr<IFileHandle> Lock;
};
