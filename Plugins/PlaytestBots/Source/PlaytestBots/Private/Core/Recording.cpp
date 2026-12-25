#include "Core/Recording.h"

#include <algorithm>
#include <cstdio>

namespace reuse::playtestbots
{
namespace
{
// A part begins with one byte: which fields changed (1 move, 2 buttons, 4 yaw, 8 pitch) or that it is a checkpoint.
constexpr std::uint8_t CheckpointMark = 0x80;

void PutNumber(std::vector<std::uint8_t>& To, std::uint64_t Value)
{
	for (; Value >= 0x80; Value >>= 7)
	{
		To.push_back(std::uint8_t(Value | 0x80));
	}
	To.push_back(std::uint8_t(Value));
}

void PutSigned(std::vector<std::uint8_t>& To, std::int64_t Value)
{
	PutNumber(To, (std::uint64_t(Value) << 1) ^ std::uint64_t(Value >> 63));
}

struct Reader
{
	std::span<const std::uint8_t> Data;
	std::size_t At = 0;
	bool bGood = true;

	bool AtEnd() const { return At >= Data.size(); }
	std::uint8_t Byte()
	{
		if (AtEnd())
		{
			bGood = false;
			return 0;
		}
		return Data[At++];
	}
	std::uint64_t Number()
	{
		std::uint64_t Value = 0;
		for (int Shift = 0; Shift < 64; Shift += 7)
		{
			const std::uint8_t Part = Byte();
			Value |= std::uint64_t(Part & 0x7f) << Shift;
			if (!(Part & 0x80))
			{
				return Value;
			}
		}
		bGood = false;
		return 0;
	}
	std::int64_t Signed()
	{
		const std::uint64_t Value = Number();
		return std::int64_t(Value >> 1) ^ -std::int64_t(Value & 1);
	}
};

constexpr std::size_t Simplifications = 10;

std::int16_t Wrapped(std::int64_t Value) { return std::int16_t(std::uint16_t(std::uint64_t(Value) & 0xffff)); }

void AddSteps(std::vector<Segment>& Segments, const Action& Input, std::uint32_t Steps)
{
	if (!Segments.empty() && Segments.back().Input == Input)
	{
		Segments.back().Steps += Steps;
	}
	else if (Steps > 0)
	{
		Segments.push_back({Input, Steps});
	}
}
}

void Tape::Append(std::vector<std::uint8_t>& To, const Action& Previous, const Segment& Part)
{
	if (Part.Steps == 0)
	{
		return;
	}
	const Action& Now = Part.Input;
	To.push_back(std::uint8_t((Now.Move != Previous.Move ? 1 : 0) | (Now.Buttons != Previous.Buttons ? 2 : 0) | (Now.Yaw != Previous.Yaw ? 4 : 0) | (Now.Pitch != Previous.Pitch ? 8 : 0)));
	if (Now.Move != Previous.Move) { To.push_back(Now.Move); }
	if (Now.Buttons != Previous.Buttons) { To.push_back(Now.Buttons); }
	if (Now.Yaw != Previous.Yaw) { PutSigned(To, Wrapped(std::int64_t(Now.Yaw) - Previous.Yaw)); }
	if (Now.Pitch != Previous.Pitch) { PutSigned(To, Wrapped(std::int64_t(Now.Pitch) - Previous.Pitch)); }
	PutNumber(To, Part.Steps);
}

void Tape::Record(const Action& Input, const Vec3& Position, bool bGrounded)
{
	if (bGrounded && IsSane(Position) && (bNeedCheckpoint || Total - Checkpoints.back().Step >= CheckpointSteps))
	{
		Append(Data, Written, Pending);
		Pending = {};
		Written = {};
		Checkpoints.push_back({Total, Data.size()});
		Data.push_back(CheckpointMark);
		PutSigned(Data, std::llround(Position.X));
		PutSigned(Data, std::llround(Position.Y));
		PutSigned(Data, std::llround(Position.Z));
		bNeedCheckpoint = false;
	}
	++Total;
	if (Checkpoints.empty())
	{
		return; // Nothing can be replayed from an unknown place.
	}
	if (Pending.Steps > 0 && !(Pending.Input == Input))
	{
		Append(Data, Written, Pending);
		Written = Pending.Input;
		Pending.Steps = 0;
	}
	Pending.Input = Input;
	++Pending.Steps;
}

void Tape::Cut()
{
	FirstUsable = Checkpoints.size();
	bNeedCheckpoint = true;
}

std::vector<std::uint8_t> Tape::Bytes() const
{
	std::vector<std::uint8_t> Copy = Data;
	Append(Copy, Written, Pending);
	return Copy;
}

std::vector<Reproduction> Tape::Tail(std::uint64_t WindowSteps) const
{
	std::size_t First = Checkpoints.size();
	while (First > FirstUsable && Total - Checkpoints[First - 1].Step <= WindowSteps)
	{
		--First;
	}
	std::vector<Reproduction> Parts, Result;
	if (First == Checkpoints.size())
	{
		return Result;
	}
	std::vector<std::uint8_t> Recent(Data.begin() + std::ptrdiff_t(Checkpoints[First].Offset), Data.end());
	Append(Recent, Written, Pending);
	Decode(Recent, Parts);
	for (std::size_t I = 0; I < Parts.size(); ++I)
	{
		Reproduction& Whole = Result.emplace_back();
		Whole.Start = Parts[I].Start;
		for (std::size_t Later = I; Later < Parts.size(); ++Later)
		{
			for (const Segment& Part : Parts[Later].Segments)
			{
				AddSteps(Whole.Segments, Part.Input, Part.Steps);
			}
		}
	}
	return Result;
}

bool Tape::Decode(std::span<const std::uint8_t> Bytes, std::vector<Reproduction>& Parts)
{
	Parts.clear();
	Reader In{Bytes};
	Action Now;
	while (!In.AtEnd())
	{
		const std::uint8_t Head = In.Byte();
		if (Head == CheckpointMark)
		{
			Vec3 Start;
			Start.X = double(In.Signed());
			Start.Y = double(In.Signed());
			Start.Z = double(In.Signed());
			if (!In.bGood || !IsSane(Start))
			{
				return false;
			}
			Parts.push_back({Start, {}});
			Now = {};
			continue;
		}
		if (Head > 15 || Parts.empty())
		{
			return false;
		}
		if (Head & 1) { Now.Move = In.Byte(); }
		if (Head & 2) { Now.Buttons = In.Byte(); }
		if (Head & 4) { Now.Yaw = Wrapped(Now.Yaw + std::int64_t(Wrapped(In.Signed()))); }
		if (Head & 8) { Now.Pitch = Wrapped(Now.Pitch + std::int64_t(Wrapped(In.Signed()))); }
		const std::uint64_t Steps = In.Number();
		if (!In.bGood || Now.Move > 32 || Steps == 0 || Steps > 0xffffffu)
		{
			return false;
		}
		AddSteps(Parts.back().Segments, Now, std::uint32_t(Steps));
	}
	return true;
}

Reducer::Reducer(std::vector<Reproduction> InStarts, int InMaxReplays) : Starts(std::move(InStarts)), MaxReplays(std::max(InMaxReplays, ConfirmTries))
{
	if (Starts.empty())
	{
		Stage = Stages::Finished;
		return;
	}
	Shortest = Trial = Starts.front();
}

void Reducer::Enter(Stages Next)
{
	Stage = Next;
	Index = 0;
	Chunk = Next == Stages::Remove ? std::max<std::size_t>(Shortest.Segments.size() / 2, 1) : 0;
}

bool Reducer::ProposeInStage()
{
	Trial = Shortest;
	std::vector<Segment>& Parts = Trial.Segments;
	switch (Stage)
	{
	case Stages::LaterStart: // Index counts from the last start back to the second.
		if (Index + 1 >= Starts.size())
		{
			return false;
		}
		Trial = Starts[Starts.size() - 1 - Index];
		return true;

	case Stages::Remove:
		while (Index >= Parts.size())
		{
			if (Chunk <= 1)
			{
				return false;
			}
			Index = 0;
			Chunk /= 2;
		}
		Parts.erase(Parts.begin() + std::ptrdiff_t(Index), Parts.begin() + std::ptrdiff_t(std::min(Index + Chunk, Parts.size())));
		return true;

	case Stages::Shorten: // Chunk is the number of steps to take off segment Index.
		while (Index < Parts.size())
		{
			if (Chunk == 0 || Chunk >= Parts[Index].Steps)
			{
				Chunk = Parts[Index].Steps / 2;
			}
			if (Chunk > 0)
			{
				Parts[Index].Steps -= std::uint32_t(Chunk);
				return true;
			}
			++Index;
			Chunk = 0;
		}
		return false;

	case Stages::Simplify: // Per segment: carry on with the one before instead; else drop the look direction, then each button.
		for (; Index < Parts.size() * Simplifications; ++Index)
		{
			const std::size_t Part = Index / Simplifications, Kind = Index % Simplifications;
			if (Kind == 0)
			{
				if (Part == 0)
				{
					continue;
				}
				// One segment less, so that simplifying the rest can never lead back here.
				Parts[Part - 1].Steps += Parts[Part].Steps;
				Parts.erase(Parts.begin() + std::ptrdiff_t(Part));
				return true;
			}
			Action& Input = Parts[Part].Input;
			const Action Before = Input;
			if (Kind == 1)
			{
				Input.Yaw = Input.Pitch = 0;
			}
			else
			{
				Input.Buttons = std::uint8_t(Input.Buttons & ~(1u << (Kind - 2)));
			}
			if (!(Input == Before))
			{
				return true;
			}
		}
		return false;

	default:
		return false;
	}
}

void Reducer::Propose()
{
	if (Played >= MaxReplays && Stage != Stages::Verify)
	{
		Enter(Stages::Verify);
	}
	while (Stage != Stages::Verify && !ProposeInStage())
	{
		switch (Stage)
		{
		case Stages::LaterStart: Enter(Stages::Remove); break;
		case Stages::Remove: Enter(Stages::Shorten); break;
		case Stages::Shorten: Enter(Stages::Simplify); break;
		default:
		{
			// Equal neighbours become one part; then another round, as long as rounds still help.
			std::vector<Segment> Merged;
			for (const Segment& Part : Shortest.Segments)
			{
				AddSteps(Merged, Part.Input, Part.Steps);
			}
			Shortest.Segments = std::move(Merged);
			const bool bAgain = bChanged;
			bChanged = false;
			Enter(bAgain ? Stages::Remove : Stages::Verify);
		}
		}
	}
	if (Stage == Stages::Verify)
	{
		Trial = Shortest;
	}
}

void Reducer::Submit(bool bShown)
{
	if (Done())
	{
		return;
	}
	++Played;
	if (Stage == Stages::Confirm)
	{
		if (bShown)
		{
			bReproduced = true;
			Enter(Stages::LaterStart);
			Propose();
		}
		else if (Played >= ConfirmTries)
		{
			Stage = Stages::Finished;
		}
		return;
	}
	if (Stage == Stages::Verify)
	{
		++Tried;
		Shown += bShown;
		if (Tried >= ConfirmTries)
		{
			Stage = Stages::Finished;
		}
		return;
	}
	if (bShown)
	{
		Shortest = Trial;
		bChanged = true;
	}
	switch (Stage)
	{
	case Stages::LaterStart:
		if (bShown) { Enter(Stages::Remove); } else { ++Index; }
		break;
	case Stages::Remove:
		if (!bShown) { Index += Chunk; }
		break;
	case Stages::Shorten:
		// After a success try the same cut again; after a failure a smaller one, until single steps fail too.
		if (!bShown && Chunk == 1) { ++Index; Chunk = 0; }
		else if (!bShown) { Chunk /= 2; }
		break;
	default:
		// After joining two segments, Index already means the next one.
		Index += !bShown || Index % Simplifications != 0;
		break;
	}
	Propose();
}

std::string Describe(const Reproduction& Steps, double StepSeconds)
{
	char Line[200];
	std::snprintf(Line, sizeof Line, "Stand at (%.0f, %.0f, %.0f)", Steps.Start.X, Steps.Start.Y, Steps.Start.Z);
	std::string Text = Line;
	for (std::size_t I = 0; I < Steps.Segments.size(); ++I)
	{
		const Action& Input = Steps.Segments[I].Input;
		std::uint64_t Count = Steps.Segments[I].Steps;
		// Where the player looks only matters when it is not for walking.
		while (I + 1 < Steps.Segments.size() && Steps.Segments[I + 1].Input.Move == Input.Move && Steps.Segments[I + 1].Input.Buttons == Input.Buttons)
		{
			Count += Steps.Segments[++I].Steps;
		}
		if (Input.Move)
		{
			std::snprintf(Line, sizeof Line, ", then move toward yaw %.0f", Input.MoveYaw());
		}
		else
		{
			std::snprintf(Line, sizeof Line, ", then stand still");
		}
		Text += Line;
		static constexpr std::pair<Button, const char*> Names[] = {{ButtonJump, "jump"}, {ButtonCrouch, "crouch"}, {ButtonSprint, "sprint"}, {ButtonFire, "fire"}, {ButtonInteract, "interact"}, {ButtonReload, "reload"}};
		for (const auto& [Bit, Name] : Names)
		{
			if (Input.Buttons & Bit)
			{
				Text += " + ";
				Text += Name;
			}
		}
		std::snprintf(Line, sizeof Line, " for %.1f s", double(Count) * StepSeconds);
		Text += Line;
	}
	return Text + ".";
}
}
