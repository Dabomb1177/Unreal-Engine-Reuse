#pragma once

#include "Containers/Ticker.h"
#include "Core/Session.h"
#include "CoreMinimal.h"
#include "PlaytestGameTypes.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "PlaytestSubsystem.generated.h"

class AController;
class APawn;
class FPlaytestWatchdog;
class ULocalPlayer;
class UPlaytestGameAdapter;
namespace PlaytestBots { struct FResults; }

USTRUCT(BlueprintType)
struct PLAYTESTBOTS_API FPlaytestOptions
{
	GENERATED_BODY()

	/** Players in all, 1 to 64. The local player is taken over as the first of them, up to four are real local players. A client can only have those. */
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

	/** Where Result.json, runs and reports go. Empty: Saved/PlaytestBots. Playtests that run at the same time need one each. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Playtest Bots")
	FString Folder;

	/**
	 * Ends the process: exit code 0 when nothing serious was found, 10 when something was, 11 when nothing was but the run could
	 * not judge everything, 12 when there is no result, 13 when the game hung. Any other code: the game crashed or was killed.
	 */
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

/** Outcome is "passed", "not judged", "problems" or "no result". Reports holds one .md file for each level played. */
DECLARE_DYNAMIC_MULTICAST_DELEGATE_ThreeParams(FPlaytestFinished, const FString&, Outcome, const TArray<FString>&, Reports, int32, SeriousProblems);

/**
 * Runs playtests. -PlaytestBots=4 -PlaytestMinutes=10 on the command line starts one by itself. It plays in a standalone game,
 * on a server or, with the local players of this machine, on a client. Does not exist in shipping builds.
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
		TWeakObjectPtr<ULocalPlayer> Player; // Unset for bots that are a player controller only.
		TWeakObjectPtr<AController> Controller;
		TWeakObjectPtr<APawn> LastPawn;
		reuse::playtestbots::Action Input;
		std::array<reuse::playtestbots::Probe, reuse::playtestbots::Sectors> Probes;
		FVector ProbedAt = FVector::ZeroVector;
		double ProbedTime = -1.;
		FVector Arrival = FVector::ZeroVector; // Where it was put last...
		int32 ArrivalSteps = 0;                // ...and how long to wait there for a floor to stream in.
		float DeadFor = 0.f;
		bool bAlive = true; // Without a LastPawn this gives one step of being dead, which keeps the time before a new body apart.
	};
	struct FPlayer
	{
		APawn* Pawn = nullptr;
		FPlaytestPlayer State;
	};
	struct FEnemy
	{
		TWeakObjectPtr<AActor> Actor;
		float Reach;
		bool bHunting;
	};
	struct FPlace
	{
		TWeakObjectPtr<AActor> Actor;
		FVector Where; // To stand there.
		EPlaytestInterest Kind;
		float Worth;
	};

	void Wait(UWorld* World, float DeltaSeconds);
	void AddPlayers(UWorld* World);
	static APawn* PawnOf(FBody& Body);
	/** True once a bot can play. */
	bool FindBodies(UWorld* World);
	void Begin(UWorld* World, const FString& Map);
	void Play(UWorld* World, float DeltaSeconds);
	void Step(UWorld* World);
	void FindPlaces();
	void LookAround(UWorld* World);
	reuse::playtestbots::Observation Observe(FBody& Body, UWorld* World);
	void Put(APawn* Pawn, const FVector& Feet);
	void Act(FBody& Body, const reuse::playtestbots::Command& Order);
	void LetGo(FBody& Body, APawn* Pawn);
	void Revive(FBody& Body);
	void LogFindings();
	/** No more playing: judges what needs the whole run. */
	void EndPlaying();
	/** Stores and reports the run. Afterwards another one can begin. WhyEarly: what kept it from playing its time, if anything did. */
	void Conclude(const FString& WhyEarly = FString());
	void ReleaseBodies(bool bRemovePlayers);
	/** Ends the playtest. The message says why there is no result, if there is none. */
	void Finish(const FString& Message);
	void StartWatchdog();
	reuse::playtestbots::RunRecord MakeRecord(bool bFinished) const;

	UPROPERTY(Transient)
	TObjectPtr<UPlaytestGameAdapter> Adapter;

	// Weak, or they would hold on to the actors of a level that is gone.
	TArray<FEnemy> Enemies;
	TArray<FPlace> Places;

	FTSTicker::FDelegateHandle Ticker;
	FPlaytestOptions Options;
	EPlaytestPhase Phase = EPlaytestPhase::Idle;
	TUniquePtr<reuse::playtestbots::Session> Run;
	TSharedPtr<FPlaytestWatchdog> Watchdog;
	TArray<FBody> Bodies;
	TArray<TWeakObjectPtr<ULocalPlayer>> OwnPlayers; // Added here, so removed here.
	TWeakObjectPtr<UWorld> Level;
	FString LevelName, RunFile;
	TSharedPtr<PlaytestBots::FResults> Results;
	int64 StartedAt = 0;
	double SecondsLeft = 0.;    // Of playing time, for all levels together.
	double WaitedSeconds = 0.;
	double ReplayUntil = 0.;
	double Clock = 0.;          // Time since the last step.
	double FrameEnd = 0.;
	double NextScan = 0., NextSample = 0., NextSave = 0.;
	int32 Logged = 0;
	bool bSourcesLogged = false;
	bool bUsedPlaces = false;   // There was something to use.

	// Of the current step, kept to avoid allocating.
	TArray<FPlayer> Players;
	std::vector<reuse::playtestbots::Threat> SeenThreats;
	std::vector<reuse::playtestbots::Interest> SeenInterests;
	std::vector<reuse::playtestbots::Ally> SeenAllies;
};
