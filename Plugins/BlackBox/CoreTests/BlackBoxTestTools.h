#pragma once

#include "Core/BlackBoxFormat.h"
#include "Core/BlackBoxQuery.h"
#include "Core/BlackBoxRecorder.h"
#include "coretest.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <map>

/** What the tests share: random numbers, a folder in memory, and reading answers. */
namespace blackboxtest
{
using namespace reuse::blackbox;

struct Random
{
	std::uint64_t State;

	std::uint64_t Next()
	{
		std::uint64_t Z = (State += 0x9E3779B97F4A7C15ull);
		Z = (Z ^ (Z >> 30)) * 0xBF58476D1CE4E5B9ull;
		Z = (Z ^ (Z >> 27)) * 0x94D049BB133111EBull;
		return Z ^ (Z >> 31);
	}
	std::int64_t Below(std::int64_t Limit) { return std::int64_t(Next() % std::uint64_t(Limit)); }
	double Unit() { return double(Next() >> 11) * 0x1p-53; }
	bool Chance(double P) { return Unit() < P; }
	/** Bell-shaped with standard deviation 1, near enough. */
	double Noise()
	{
		double Sum = -6;
		for (int I = 0; I < 12; ++I)
		{
			Sum += Unit();
		}
		return Sum;
	}
};

/** A folder that exists only in memory, and can be told to fail. */
class MemoryStorage final : public Storage
{
public:
	virtual bool Append(const std::string& Name, std::span<const std::uint8_t> Data) override
	{
		if (FailNext > 0 && Name.find(FailOnly) != std::string::npos)
		{
			--FailNext;
			++Failures;
			// Half of it arrives, as on a full disk.
			Files[Name].insert(Files[Name].end(), Data.begin(), Data.begin() + std::ptrdiff_t(Data.size() / 2));
			return false;
		}
		Files[Name].insert(Files[Name].end(), Data.begin(), Data.end());
		return true;
	}
	virtual void Close(const std::string&) override {}
	virtual bool Remove(const std::string& Name) override { return Files.erase(Name) > 0; }
	virtual std::vector<StoredFile> List() override
	{
		std::vector<StoredFile> Result;
		for (const auto& [Name, Data] : Files)
		{
			Result.push_back({Name, Data.size(), 1000});
		}
		return Result;
	}
	std::uint64_t Total() const
	{
		std::uint64_t Sum = 0;
		for (const auto& [Name, Data] : Files)
		{
			Sum += Data.size();
		}
		return Sum;
	}

	std::map<std::string, Bytes> Files;
	int FailNext = 0;
	std::string FailOnly; // part of a file's name
	int Failures = 0;
};

inline std::shared_ptr<Recording> Open(const std::vector<Bytes>& Files)
{
	std::vector<std::unique_ptr<ByteSource>> Sources;
	for (const Bytes& File : Files)
	{
		Sources.push_back(std::make_unique<MemorySource>(File));
	}
	return OpenRecording(std::move(Sources));
}

inline std::shared_ptr<Recording> Open(const MemoryStorage& Folder)
{
	std::vector<Bytes> Files;
	for (const auto& [Name, Data] : Folder.Files)
	{
		Files.push_back(Data);
	}
	return Open(Files);
}

/** Changes contents of a file and then repairs every checksum, so that the decoder sees the nonsense. */
inline void ForgeContents(Bytes& File, Random& R)
{
	std::vector<std::size_t> Chunks;
	ChunkHeader Header;
	for (std::size_t At = FileMagic.size(); ReadHeader(std::span(File).subspan(std::min(At, File.size())), Header); At += HeaderBytes + Header.PayloadBytes)
	{
		Chunks.push_back(At);
	}
	for (int Changes = 1 + int(R.Below(4)); Changes > 0; --Changes)
	{
		const std::size_t At = Chunks[std::size_t(R.Below(std::int64_t(Chunks.size())))];
		ReadHeader(std::span(File).subspan(At), Header);
		if (R.Chance(0.1))
		{
			Header.Events = std::uint32_t(R.Next());
			Header.Last = std::int64_t(R.Next() >> R.Below(60));
		}
		for (std::int64_t Edits = R.Below(6); Edits > 0 && Header.PayloadBytes; --Edits)
		{
			File[At + HeaderBytes + std::size_t(R.Below(Header.PayloadBytes))] = R.Chance(0.3) ? 0xFF : std::uint8_t(R.Next());
		}
		Header.PayloadCrc = Crc32(std::span(File).subspan(At + HeaderBytes, Header.PayloadBytes));
		Bytes Repaired;
		WriteHeader(Repaired, Header);
		std::copy(Repaired.begin(), Repaired.end(), File.begin() + std::ptrdiff_t(At));
	}
}

/** A parsed answer. Missing members give an empty node, so tests can write Answer["a"]["b"][0]. */
struct Node
{
	enum class What { Missing, Null, Bool, Number, Text, List, Object };
	What Is = What::Missing;
	double Amount = 0;
	std::string Contents;
	std::vector<std::string> Names;
	std::vector<Node> Items;

	const Node& operator[](std::string_view Key) const
	{
		static const Node Nothing;
		for (std::size_t I = 0; I < Items.size(); ++I)
		{
			if (Names[I] == Key)
			{
				return Items[I];
			}
		}
		return Nothing;
	}
	const Node& operator[](int I) const { return (*this)[std::string_view(std::to_string(I))]; }
	std::size_t Size() const { return Items.size(); }
	bool True() const { return Is == What::Bool && Amount != 0; }
	// By value, because the answer they come from is often a temporary.
	double Number() const { return Amount; }
	std::string Text() const { return Contents; }
};

class NodeReader
{
public:
	explicit NodeReader(std::string_view InText) : Text(InText) {}

	/** Missing when the text is not JSON, so that a broken answer fails its test. */
	Node Read()
	{
		Node Result = Value();
		return bOk && At == Text.size() ? Result : Node();
	}

private:
	char Peek() const { return At < Text.size() ? Text[At] : '\0'; }
	bool Take(char C) { return Peek() == C && ++At; }
	std::string String()
	{
		std::string Result;
		bOk &= Take('"');
		while (bOk && Peek() != '"')
		{
			if (Take('\\') && Peek() == 'u')
			{
				Result += char(std::strtol(std::string(Text.substr(At + 1, 4)).c_str(), nullptr, 16));
				At += 5;
				continue;
			}
			bOk &= At < Text.size() && std::uint8_t(Peek()) >= 0x20;
			Result += Peek();
			++At;
		}
		bOk &= Take('"');
		return Result;
	}
	Node Value()
	{
		Node Result;
		if (Take('{') || Take('['))
		{
			const bool bObject = Text[At - 1] == '{';
			const char End = bObject ? '}' : ']';
			Result.Is = bObject ? Node::What::Object : Node::What::List;
			for (bool bFirst = true; bOk && !Take(End); bFirst = false)
			{
				bOk &= bFirst || Take(',');
				Result.Names.push_back(bObject ? String() : std::to_string(Result.Items.size()));
				bOk &= !bObject || Take(':');
				Result.Items.push_back(Value());
			}
			return Result;
		}
		if (Peek() == '"')
		{
			Result.Is = Node::What::Text;
			Result.Contents = String();
			return Result;
		}
		for (const auto& [Word, Is, Number] : {std::tuple("true", Node::What::Bool, 1.0), {"false", Node::What::Bool, 0.0}, {"null", Node::What::Null, 0.0}})
		{
			if (Text.substr(At).starts_with(Word))
			{
				At += std::string_view(Word).size();
				Result.Is = Is;
				Result.Amount = Number;
				return Result;
			}
		}
		const std::string Rest(Text.substr(At, 40));
		char* End = nullptr;
		Result.Is = Node::What::Number;
		Result.Amount = std::strtod(Rest.c_str(), &End);
		bOk &= End != Rest.c_str() && Peek() != '+' && Peek() != 'n' && Peek() != 'i';
		At += std::size_t(End - Rest.c_str());
		return Result;
	}

	std::string_view Text;
	std::size_t At = 0;
	bool bOk = true;
};

inline Node Query(Recording& From, std::string_view Question, Recording* Other = nullptr)
{
	const std::string Answer = Ask(From, Question, Other);
	Node Result = NodeReader(Answer).Read();
	if (Result.Is == Node::What::Missing)
	{
		std::printf("not JSON: %.400s\n", Answer.c_str());
	}
	if (std::getenv("BLACKBOX_SHOW"))
	{
		std::printf("? %.*s\n%s\n", int(Question.size()), Question.data(), Answer.c_str());
	}
	return Result;
}

inline double SecondsSince(std::chrono::steady_clock::time_point Start)
{
	return std::chrono::duration<double>(std::chrono::steady_clock::now() - Start).count();
}

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
inline constexpr bool bSlowBuild = true;
#else
inline constexpr bool bSlowBuild = false;
#endif
}
