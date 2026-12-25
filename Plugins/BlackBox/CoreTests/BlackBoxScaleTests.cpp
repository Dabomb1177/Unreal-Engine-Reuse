#include "BlackBoxTestTools.h"

#include <algorithm>
#include <cmath>

using namespace blackboxtest;

TEST(MillionsOfEventsAreCheapToRecordAndAsk)
{
	// 200 zombies for an hour: positions, attacks, decisions, frames and rounds.
	const int Frames = bSlowBuild ? 4000 : 100000;
	MemoryStorage Folder;
	Recorder Mine({}, &Folder);
	const TypeId Position = Mine.Register({"position", {{"pos", Kind::Position}, {"speed", Kind::Float}}});
	const TypeId Damage = Mine.Register({"damage", {{"amount", Kind::Float}, {"weapon", Kind::Text}, {"by", Kind::Entity}}});
	const TypeId Act = Mine.Register({"act", {{"distance", Kind::Float}, {"health", Kind::Float}, {"seen", Kind::Bool}}, Lane::Detail, true});
	const TypeId Frame = Mine.Register({"frame", {{"ms", Kind::Float}}});
	const TypeId Round = Mine.Register({"round", {{"number", Kind::Int}}, Lane::Main});
	for (EntityId Z = 1; Z <= 200; ++Z)
	{
		Mine.DefineEntity(Z, "Zombie", "BP_Zombie_C_" + std::to_string(Z));
	}
	Random R{1};
	std::vector<double> X(201), Y(201);
	double RecordSeconds = 0, DrainSeconds = 0, WorstDrain = 0;
	std::uint64_t Events = 0, Decisions = 0, Damages = 0;
	double DamageSum = 0, DecideSeconds = 0;
	const char* const Weapons[] = {"knife", "pistol", "ray gun"};
	struct Step
	{
		double X, Y, Speed, Amount;
		const char* Weapon;
	};
	std::vector<Step> Steps(28);
	for (int F = 0; F < Frames; ++F)
	{
		const TimeUs Time = F * 33'333LL;
		for (Step& S : Steps)
		{
			S = {R.Unit() * 10, R.Unit() * 10, 100 + double(R.Below(1000)) / 10, double(R.Below(400)) / 4, Weapons[R.Below(3)]};
		}
		auto Start = std::chrono::steady_clock::now();
		const Value Ms[] = {Value::OfFloat(16 + Steps[0].X / 10)};
		Mine.Record(Frame, Time, 0, Ms);
		for (int I = 0; I < 25; ++I)
		{
			const Step& S = Steps[std::size_t(I)];
			const EntityId Z = EntityId(1 + (F * 25 + I) % 200);
			X[Z] += S.X;
			Y[Z] += S.Y;
			const Value V[] = {Value::OfPosition(X[Z], Y[Z], 88), Value::OfFloat(S.Speed)};
			Mine.Record(Position, Time, Z, V);
		}
		for (std::size_t I = 25; I < 28; ++I)
		{
			const Step& S = Steps[I];
			const Value V[] = {Value::OfFloat(S.Amount), Value::OfText(S.Weapon), Value::OfEntity(EntityId(1 + (F + int(I)) % 200))};
			Mine.Record(Damage, Time, EntityId(1 + (F * 7 + int(I)) % 200), V);
			DamageSum += S.Amount;
			++Damages;
		}
		Events += 29;
		RecordSeconds += SecondsSince(Start);
		if (F % 3 == 0)
		{
			Start = std::chrono::steady_clock::now();
			const Value V[] = {Value::OfFloat(Steps[1].X * 100), Value::OfFloat(Steps[2].X * 10), Value::OfBool(F % 2)};
			const Option Options[] = {{"attack", Steps[3].X, {}}, {"wander", 5, {}}, {"flee", 2, {}}};
			Mine.Decide(Act, Time, EntityId(1 + F % 200), V, Options, Steps[3].X > 5 ? 0 : 1);
			DecideSeconds += SecondsSince(Start);
			++Decisions;
		}
		if (F % 1800 == 0)
		{
			const Value Number[] = {Value::OfInt(F / 1800 + 1)};
			Mine.Record(Round, Time, 0, Number);
			++Events;
		}
		if (F % 15 == 0)
		{
			Start = std::chrono::steady_clock::now();
			Mine.Drain(Time);
			const double Took = SecondsSince(Start);
			DrainSeconds += Took;
			WorstDrain = std::max(WorstDrain, Took);
		}
	}
	Events += Decisions;
	Mine.Close(Frames * 33'333LL);
	EXPECT_EQ(Mine.Stats().Lost, 0u);
	const double Total = double(Events);
	std::printf("%.2f million events: %.0f ns to record one, %.0f ns for a decision, %.0f ns to encode and store one in the background (worst batch %.1f ms), %.1f bytes each\n",
		Total / 1e6, RecordSeconds * 1e9 / double(Events - Decisions), DecideSeconds * 1e9 / double(Decisions), DrainSeconds * 1e9 / Total, WorstDrain * 1000, double(Folder.Total()) / Total);
	EXPECT(double(Folder.Total()) / Total < 20);

	const auto Timed = [&](Recording& From, const char* Question)
	{
		const auto Start = std::chrono::steady_clock::now();
		const Node Answer = Query(From, Question);
		EXPECT(Answer["ok"].True());
		std::printf("%7.1f ms, %4.0f of %4.0f chunks: %s\n", SecondsSince(Start) * 1000, Answer["chunks"]["read"].Number(), Answer["chunks"]["of"].Number(), Question);
		return Answer;
	};
	auto Start = std::chrono::steady_clock::now();
	const std::shared_ptr<Recording> Read = Open(Folder);
	REQUIRE(Read);
	std::printf("%7.1f ms to open %.0f MB\n", SecondsSince(Start) * 1000, double(Folder.Total()) / 1e6);
	EXPECT_EQ(Timed(*Read, "info")["events"].Number(), Total);
	const Node Sum = Timed(*Read, "stats count, sum(amount) of damage")["result"];
	EXPECT_EQ(Sum["count"].Number(), double(Damages));
	EXPECT_NEAR(Sum["sum(amount)"].Number(), DamageSum, 1e-6 * DamageSum);
	Timed(*Read, "stats count, p95(speed) of position by entity order by p95(speed) desc limit 3");
	Timed(*Read, "why zombie 41 at 2:00");
	Timed(*Read, "events * last 10s limit 5");
	Timed(*Read, "count damage by last(round.number) order by count desc limit 1");
	Timed(*Read, "outliers for zombie");
}
