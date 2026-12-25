#pragma once

#include "Containers/Ticker.h"
#include "Core/Session.h"
#include "CoreMinimal.h"
#include "PlaytestGameTypes.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "PlaytestSubsystem.generated.h"

class AController;
class APawn;
class UPlaytestGameAdapter;

USTRUCT(BlueprintType)
struct PLAYTESTBOTS_API FPlaytestOptions
{
	GENERATED_BODY()

	/** Players in all, 1 to 64. A local player is taken over as the first of them. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Playtest Bots")
	int32 Bots = 4;

	/** Playing time in minutes of game time. 0 only writes the reports again from the runs on disk. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Playtest Bots")
	float Minutes = 10.f;

	/** Other seeds make the bots take other ways. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Playtest Bots")
	int32 Seed = 1;

	/** Skill of the worst and the best bot, 0 for a first-time player to 1 for an expert. The others lie between. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Playtest Bots")
	float WorstSkill = 0.2f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Playtest Bots")
	float BestSkill = 0.9f;

	/** Names the build in reports and comparisons, for example a commit. Empty: the engine's build version. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Playtest Bots")
	FString Build;

	/** Where runs and reports go. Empty: Saved/PlaytestBots. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Playtest Bots")
	FString Folder;

	/** Ends the process with exit code 0 when nothing serious was found, 1 when something was, 2 when the run was not possible. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Playtest Bots")
	bool bExitWhenDone = false;

	/** Reads PlaytestBots=, PlaytestMinutes=, PlaytestSeed=, PlaytestWorstSkill=, PlaytestBestSkill=, PlaytestBuild= and PlaytestFolder=. False when neither bots nor minutes are given. */
	bool Parse(const TCHAR* Text);
};

UENUM(BlueprintType)
enum class EPlaytestPhase : uint8
{
	Idle,
	/** For a level in which bots can play. */
	Waiting,
	Playing,
	/** Repeating what led to problems, to shorten it. */
	Replaying
};

/** ReportFile is empty when the run was not possible. */
DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FPlaytestFinished, const FString&, ReportFile, int32, SeriousProblems);

/**
 * Runs playtests. -PlaytestBots=4 -PlaytestMinutes=10 on the command line starts one by itself. It plays on the server, in a
 * standalone game or, with the local player only, on a client. Does not exist in shipping builds.
 */
UCLASS()
class PLAYTESTBOTS_API UPlaytestSubsystem : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	/** False when a run is under way already. */
	UFUNCTION(BlueprintCallable, Category = "Playtest Bots")
	bool StartRun(const FPlaytestOptions& InOptions);

	/** Ends the run now and reports what was found so far. */
	UFUNCTION(BlueprintCallable, Category = "Playtest Bots")
	void StopRun();

	UFUNCTION(BlueprintPure, Category = "Playtest Bots")
	EPlaytestPhase GetPhase() const { return Phase; }

	/** Different problems found in this run so far. */
	UFUNCTION(BlueprintPure, Category = "Playtest Bots")
	int32 GetProblemCount() const { return Run ? int32(Run->Findings().size()) : 0; }

	/** The pawns the bots play at the moment. */
	UFUNCTION(BlueprintPure, Category = "Playtest Bots")
	TArray<APawn*> GetBotPawns() const;

	UPROPERTY(BlueprintAssignable, Category = "Playtest Bots")
	FPlaytestFinished OnFinished;

	/** One frame. Called by the engine's ticker. */
	bool Tick(float DeltaSeconds);

private:
	/** The body of one bot, and the input it holds. */
	struct FBody
	{
		TWeakObjectPtr<AController> Controller;
		TWeakObjectPtr<APawn> LastPawn;
		reuse::playtestbots::Action Input;
		std::array<reuse::playtestbots::Probe, reuse::playtestbots::Sectors> Probes;
		FVector ProbedAt = FVector::ZeroVector;
		double ProbedTime = -1.;
		FVector Arrival = FVector::ZeroVector; // Where it was put last...
		int32 ArrivalSteps = 0;                // ...and how long to wait there for a floor to stream in.
		float DeadFor = 0.f;
		bool bOurs = false; // Spawned here, so removed here.
		bool bAlive = true; // Without a LastPawn this gives one step of being dead, which keeps the time before a new body apart.
	};
	struct FPlayer
	{
		APawn* Pawn = nullptr;
		FPlaytestPlayer State;
	};

	void Wait(UWorld* World, float DeltaSeconds);
	bool FindBodies(UWorld* World);
	void Begin(UWorld* World, const FString& Map);
	void Play(UWorld* World, float DeltaSeconds);
	void Step(UWorld* World);
	void FindInterests();
	void LookAround(UWorld* World);
	reuse::playtestbots::Observation Observe(FBody& Body, UWorld* World);
	void Put(APawn* Pawn, const FVector& Feet);
	void Act(FBody& Body, const reuse::playtestbots::Command& Order);
	void LetGo(FBody& Body, APawn* Pawn);
	void Revive(FBody& Body);
	void LogFindings();
	/** Judges and stores the run. Afterwards another one can begin. */
	void Conclude();
	void ReleaseBodies();
	void Finish(int32 ExitCode);
	reuse::playtestbots::RunRecord MakeRecord(bool bFinished) const;

	UPROPERTY(Transient)
	TObjectPtr<UPlaytestGameAdapter> Adapter;

	UPROPERTY(Transient)
	TArray<FPlaytestThreat> Threats;

	UPROPERTY(Transient)
	TArray<FPlaytestInterest> Interests;

	TArray<FVector> InterestPlaces; // Where to stand for each.

	FTSTicker::FDelegateHandle Ticker;
	FPlaytestOptions Options;
	EPlaytestPhase Phase = EPlaytestPhase::Idle;
	TUniquePtr<reuse::playtestbots::Session> Run;
	TArray<FBody> Bodies;
	TWeakObjectPtr<UWorld> Level;
	FString LevelName, RunFile, ReportFile;
	int64 StartedAt = 0;
	double SecondsLeft = 0.;    // Of playing time, for all levels together.
	double WaitedSeconds = 0.;
	double ReplayUntil = 0.;
	double Clock = 0.;          // Time since the last step.
	double FrameEnd = 0.;
	double NextScan = 0., NextSample = 0., NextSave = 0.;
	int32 Logged = 0, SeriousProblems = 0;
	bool bSourcesLogged = false;

	// Of the current step, kept to avoid allocating.
	TArray<FPlayer> Players;
	std::vector<reuse::playtestbots::Threat> SeenThreats;
	std::vector<reuse::playtestbots::Interest> SeenInterests;
	std::vector<reuse::playtestbots::Ally> SeenAllies;
};
