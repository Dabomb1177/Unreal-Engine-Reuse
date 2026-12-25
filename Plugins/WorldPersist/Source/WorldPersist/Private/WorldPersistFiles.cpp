#include "WorldPersistFiles.h"

#include "GenericPlatform/GenericPlatformFile.h"
#include "HAL/PlatformFileManager.h"
#include "Misc/Paths.h"
#include "Templates/UniquePtr.h"
#include "WorldPersistText.h"

FString FWorldPersistFiles::Full(const std::string& Path) const
{
	return Root / WorldPersistFromUtf8(Path);
}

bool FWorldPersistFiles::List(const std::string& Folder, std::vector<std::string>& Names)
{
	IPlatformFile& Disk = FPlatformFileManager::Get().GetPlatformFile();
	const FString Path = Full(Folder);
	return !Disk.DirectoryExists(*Path) || Disk.IterateDirectory(*Path, [&Names](const TCHAR* Found, bool bIsFolder)
	{
		Names.push_back(WorldPersistToUtf8(FPaths::GetCleanFilename(Found)));
		return true;
	});
}

FWorldPersistFiles::ReadStatus FWorldPersistFiles::Read(const std::string& Path, reuse::worldpersist::Bytes& Content)
{
	IPlatformFile& Disk = FPlatformFileManager::Get().GetPlatformFile();
	const FString Name = Full(Path);
	if (!Disk.FileExists(*Name))
	{
		return ReadStatus::Missing;
	}
	const TUniquePtr<IFileHandle> File(Disk.OpenRead(*Name));
	const int64 Size = File ? File->Size() : -1;
	if (Size < 0)
	{
		return ReadStatus::Failed;
	}
	Content.resize(std::size_t(Size));
	return Size == 0 || File->Read(Content.data(), Size) ? ReadStatus::Ok : ReadStatus::Failed;
}

bool FWorldPersistFiles::Append(const std::string& Path, const std::uint8_t* Data, std::size_t Size)
{
	IPlatformFile& Disk = FPlatformFileManager::Get().GetPlatformFile();
	const FString Name = Full(Path);
	if (!Disk.CreateDirectoryTree(*FPaths::GetPath(Name)))
	{
		return false;
	}
	const TUniquePtr<IFileHandle> File(Disk.OpenWrite(*Name, /*bAppend*/ true, /*bAllowRead*/ true));
	return File && File->Write(Data, int64(Size));
}

bool FWorldPersistFiles::Flush(const std::string& Path)
{
	IPlatformFile& Disk = FPlatformFileManager::Get().GetPlatformFile();
	const TUniquePtr<IFileHandle> File(Disk.OpenWrite(*Full(Path), /*bAppend*/ true, /*bAllowRead*/ true));
	return File && File->Flush(/*bFullFlush*/ true);
}

bool FWorldPersistFiles::Rename(const std::string& From, const std::string& To)
{
	return FPlatformFileManager::Get().GetPlatformFile().MoveFile(*Full(To), *Full(From));
}

bool FWorldPersistFiles::Remove(const std::string& Path)
{
	IPlatformFile& Disk = FPlatformFileManager::Get().GetPlatformFile();
	const FString Name = Full(Path);
	if (!Disk.DeleteFile(*Name))
	{
		return !Disk.FileExists(*Name);
	}
	// An empty folder would look like a slot that is being deleted. Fails, as it should, while files are left.
	std::vector<std::string> Left;
	const FString Folder = FPaths::GetPath(Name);
	Disk.IterateDirectory(*Folder, [&Left](const TCHAR* Found, bool bIsFolder)
	{
		Left.emplace_back();
		return false;
	});
	if (Left.empty())
	{
		Disk.DeleteDirectory(*Folder);
	}
	return true;
}
