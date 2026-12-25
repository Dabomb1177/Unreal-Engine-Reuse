#pragma once

#include "Core/BlackBoxTypes.h"

#include <memory>

namespace reuse::blackbox
{
/** Where a recording's bytes come from, so that large files need not fit in memory. */
class ByteSource
{
public:
	virtual ~ByteSource() = default;
	virtual std::uint64_t Size() const = 0;
	/** Fills Into completely, or returns false. */
	virtual bool Read(std::uint64_t At, std::span<std::uint8_t> Into) = 0;
};

class MemorySource final : public ByteSource
{
public:
	explicit MemorySource(Bytes InData) : Data(std::move(InData)) {}
	virtual std::uint64_t Size() const override { return Data.size(); }
	virtual bool Read(std::uint64_t At, std::span<std::uint8_t> Into) override;

private:
	Bytes Data;
};

class Recording;

/**
 * Opens all files of one recording, or of several recordings of the same session, which are then put on
 * one time line. Damaged parts are skipped and mentioned in answers. Null when no file is a recording.
 */
std::shared_ptr<Recording> OpenRecording(std::vector<std::unique_ptr<ByteSource>> Files);

/**
 * Answers a question in the language described in the README, with a JSON object. Mistakes in the question
 * give {"ok": false, "error": ...}. Other is the second recording of "compare".
 */
std::string Ask(Recording& From, std::string_view Question, Recording* Other = nullptr);
}
