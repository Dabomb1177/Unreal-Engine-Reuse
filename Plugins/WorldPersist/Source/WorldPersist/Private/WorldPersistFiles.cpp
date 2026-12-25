#include "WorldPersistFiles.h"

#include "HAL/PlatformFileManager.h"
#include "HAL/PlatformProcess.h"
#include "Misc/Paths.h"
#include "WorldPersistLog.h"
#include "WorldPersistText.h"

namespace
{
/** Virus scanners and indexers like to hold a file for a moment right after it was written. */
template <class FunctionType> bool Retry(FunctionType&& Try)
{
	for (int32 Left = 10; !Try(); --Left)
	{
		if (Left == 0)
		{
			return false;
		}
		FPlatformProcess::Sleep(0.05f);
	}
	return true;
}

TUniquePtr<IFileHandle> OpenToWrite(const FString& Name, bool bAppend)
{
	TUniquePtr<IFileHandle> File;
	Retry([&]()
	{
		File.Reset(FPlatformFileManager::Get().GetPlatformFile().OpenWrite(*Name, bAppend, /*bAllowRead*/ bAppend));
		return File.IsValid();
	});
	return File;
}
}

FWorldPersistFiles::FWorldPersistFiles(const FString& InRoot) : Root(InRoot)
{
	FPlatformFileManager::Get().GetPlatformFile().CreateDirectoryTree(*Root);
	Lock = OpenToWrite(Root / TEXT("lock"), false);
	if (!Lock)
	{
		UE_LOG(LogWorldPersist, Error, TEXT("Nothing is loaded or saved: %s cannot be written, or another game or server uses it. Give each its own with SetFolder."), *Root);
	}
}

FString FWorldPersistFiles::Full(const std::string& Path) const
{
	return Root / WorldPersistFromUtf8(Path);
}

bool FWorldPersistFiles::List(const std::string& Folder, std::vector<std::string>& Names)
{
	IPlatformFile& Disk = FPlatformFileManager::Get().GetPlatformFile();
	const FString Path = Full(Folder);
	return Lock && Retry([&]()
	{
		Names.clear();
		return !Disk.DirectoryExists(*Path) || Disk.IterateDirectory(*Path, [&Names](const TCHAR* Found, bool bIsFolder)
		{
			Names.push_back(WorldPersistToUtf8(FPaths::GetCleanFilename(Found)));
			return true;
		});
	});
}

FWorldPersistFiles::ReadStatus FWorldPersistFiles::Read(const std::string& Path, reuse::worldpersist::Bytes& Content)
{
	IPlatformFile& Disk = FPlatformFileManager::Get().GetPlatformFile();
	const FString Name = Full(Path);
	if (Lock && !Disk.FileExists(*Name))
	{
		return ReadStatus::Missing;
	}
	const bool bRead = Lock && Retry([&]()
	{
		const TUniquePtr<IFileHandle> File(Disk.OpenRead(*Name));
		const int64 Size = File ? File->Size() : -1;
		if (Size < 0)
		{
			return false;
		}
		Content.resize(std::size_t(Size));
		// A file that seems shorter than it is would look as if a save had been cut off.
		return Size == 0 || (File->Read(Content.data(), Size) && File->Tell() == Size);
	});
	return bRead ? ReadStatus::Ok : ReadStatus::Failed;
}

bool FWorldPersistFiles::Append(const std::string& Path, const std::uint8_t* Data, std::size_t Size)
{
	const FString Name = Full(Path);
	if (!Lock || !FPlatformFileManager::Get().GetPlatformFile().CreateDirectoryTree(*FPaths::GetPath(Name)))
	{
		return false;
	}
	// Only opening is tried again. A write that failed may have written a part.
	const TUniquePtr<IFileHandle> File = OpenToWrite(Name, true);
	return File && File->Write(Data, int64(Size));
}

bool FWorldPersistFiles::Flush(const std::string& Path)
{
	const FString Name = Full(Path);
	if (!Lock || !FPlatformFileManager::Get().GetPlatformFile().FileExists(*Name))
	{
		return false; // Opening it would make a new, empty file.
	}
	// This becomes fsync or FlushFileBuffers. Both write what other handles wrote to the file too, and journaling file
	// systems then write its name with it.
	const TUniquePtr<IFileHandle> File = OpenToWrite(Name, true);
	return File && File->Flush(/*bFullFlush*/ true);
}

bool FWorldPersistFiles::Rename(const std::string& From, const std::string& To)
{
	IPlatformFile& Disk = FPlatformFileManager::Get().GetPlatformFile();
	const FString Source = Full(From), Target = Full(To);
	// Some platforms would replace the target.
	return Lock && !Disk.FileExists(*Target) && Retry([&]() { return Disk.MoveFile(*Target, *Source); });
}

bool FWorldPersistFiles::Remove(const std::string& Path)
{
	IPlatformFile& Disk = FPlatformFileManager::Get().GetPlatformFile();
	const FString Name = Full(Path);
	if (!Lock || !Retry([&]() { return Disk.DeleteFile(*Name) || !Disk.FileExists(*Name); }))
	{
		return false;
	}
	// An empty folder would look like a slot that is being deleted. Fails, as it should, while files are left.
	bool bEmpty = true;
	const FString Folder = FPaths::GetPath(Name);
	Disk.IterateDirectory(*Folder, [&bEmpty](const TCHAR* Found, bool bIsFolder)
	{
		bEmpty = false;
		return false;
	});
	if (bEmpty)
	{
		Disk.DeleteDirectory(*Folder);
	}
	return true;
}
