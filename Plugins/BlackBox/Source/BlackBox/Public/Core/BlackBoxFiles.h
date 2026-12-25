#pragma once

#include "Core/BlackBoxTypes.h"

#include <memory>

namespace reuse::blackbox
{
struct StoredFile
{
	std::string Name;
	std::uint64_t Size = 0;
	double IdleSeconds = 0; // since it was last written
};

/** The folder recordings are kept in. Called from one thread at a time. */
class Storage
{
public:
	virtual ~Storage() = default;
	/** Adds to the end of a file, creating it if needed, and hands the bytes to the operating system. */
	virtual bool Append(const std::string& Name, std::span<const std::uint8_t> Data) = 0;
	/** Nothing more will be added to this file. */
	virtual void Close(const std::string& Name) = 0;
	virtual bool Remove(const std::string& Name) = 0;
	virtual std::vector<StoredFile> List() = 0;
};

struct StorageConfig
{
	/** Start of every file name. Begin it with the date and time, so that names sort by age. */
	std::string Stem = "recording";
	std::uint64_t MaxTotalBytes = std::uint64_t(1) << 30;
	std::uint64_t MaxFileBytes = std::uint64_t(16) << 20;
};

/**
 * Which files to delete so that the folder fits its budget. Detail goes first, oldest first. Main files may
 * fill half of the budget before they are deleted, so important events outlive detail without starving it.
 * What another running game writes to, going by the last minute, and files that are not recordings are left alone.
 */
std::vector<std::string> PlanRotation(std::vector<StoredFile> Files, std::uint64_t MaxTotalBytes,
	std::span<const std::string> InUse);

/** "Stem.main.0001.bbox" */
std::string FileName(std::string_view Stem, Lane Which, std::uint32_t Segment);
}
