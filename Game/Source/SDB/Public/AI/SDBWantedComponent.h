#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "AI/SDBPolicePatrol.h"
#include "AI/SDBPursuit.h"
#include "SDBWantedComponent.generated.h"

class AController;
class APawn;
class ASDBPlayerController;
class USDBEnemyComponent;
class USDBWeaponComponent;
class USDBWeaponDefinition;
struct FStreamableHandle;

UENUM(BlueprintType)
enum class ESDBWantedLevel : uint8
{
    Clear, Arrest, Subdue, Lethal
};

UENUM(BlueprintType)
enum class ESDBCrime : uint8
{
    VehicleTheft, PublicGunfire, InjureCitizen, KillCitizen, InjureOfficer, KillOfficer
};

/** One pursuit per local player, including while the player's Pawn is attached to a car. */
UCLASS(ClassGroup=(SDB))
class SDB_API USDBWantedComponent : public UActorComponent
{
    GENERATED_BODY()

public:
    USDBWantedComponent();
    FSDBPolicePatrol* AvailablePatrol(const ASDBDrivableVehicle& Car);
    void SetPoliceEnabled(AActor& Source, bool bEnabled);
    bool IsPoliceEnabled() const { return PoliceBlockers.IsEmpty(); }
    UFUNCTION(BlueprintCallable, Category="Police") void ReportCrime(ESDBCrime Crime);
    UFUNCTION(BlueprintCallable, Category="Police") void ClearWanted();
    UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category="Police")
    ESDBWantedLevel Level = ESDBWantedLevel::Clear;
    UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category="Police")
    float CaptureProgress = 0.f;
    UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category="Police")
    int32 ActivePatrols = 0;
    UFUNCTION(BlueprintPure, Category="Police") bool IsStunned() const;
    static constexpr double TaserReach = 560.;
    static constexpr double TaserClearance = 155.;
    bool HoldTaserRange(double Now) const { return Level == ESDBWantedLevel::Subdue && Now >= NextStun; }
    UFUNCTION(BlueprintPure, Category="Police") bool IsReportPending() const { return !Reports.IsEmpty(); }
    UPROPERTY(EditDefaultsOnly, Category="Police", meta=(ClampMin="0.5", Units="s"))
    float ReportDelaySeconds = 5.f;
    UPROPERTY(EditDefaultsOnly, Category="Police", meta=(ClampMin="0.5", Units="s"))
    float FlightSeconds = 8.f;
    UPROPERTY(EditDefaultsOnly, Category="Police", meta=(ClampMin="1", Units="s"))
    float EscapeSeconds = 60.f;

    void ReportPublicGunfire();
    void Incident(ESDBCrime Crime, AActor* Victim = nullptr);
    void ReceiveCall(ESDBCrime Crime, const FVector& Location, double WitnessedAt, double Delay=0.);
    void FootArrival(const FVector& Location);
    FVector GetFootGoal(int32 Slot) const;
    bool BeginCoverScan(double Now);
    bool CanFirePoliceShot(double Now) const { return Level == ESDBWantedLevel::Lethal && Now >= NextShot; }
    bool FirePoliceShot(USDBWeaponComponent& Weapon, double ErrorRadius, double Now);
    FSDBPursuit Pursuit;
    static void ReportVictim(AActor& Victim, AController* Instigator, AActor* Causer, bool bFatal);
    const FVector& GetLastKnownPosition() const { return Pursuit.Lead; }
    const TArray<TWeakObjectPtr<USDBEnemyComponent>>& GetOfficers() const { return Officers; }
    void Sighted(const APawn& Player);
    bool GetContainmentGoal(const USDBEnemyComponent& Officer, const FVector& Player, FVector& Out) const;
    static FVector GetRestraintPoint(const APawn& Player);
    bool IsSearching() const;
    int32 SearchSecondsLeft() const;
    bool IsPatrolNearby() const { return bPatrolNearby; }

protected:
    virtual void BeginPlay() override;
    virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* TickFunction) override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
    // Each mission or cutscene owns only its own request, even across pawn changes.
    TSet<TWeakObjectPtr<AActor>> PoliceBlockers;
    UFUNCTION() void OnBlockerEndPlay(AActor* Source, EEndPlayReason::Type Reason);

    void StartResponse(ESDBWantedLevel Minimum, const FVector& Position, double WitnessedAt);
    struct FCrimeReport
    {
        ESDBWantedLevel Level;
        double DueAt;
        double ReportedAt;
        FVector Location;
    };
    TArray<FCrimeReport> Reports;
    void ProcessReports(double Now, const FVector& Position);
    UPROPERTY(Transient) TArray<FSDBPolicePatrol> Patrols;
    UPROPERTY(Transient) FSDBPolicePatrol PendingPatrol;
    ESDBWantedLevel PendingLevel = ESDBWantedLevel::Clear;
    void CancelDispatch();
    TSharedPtr<FStreamableHandle> PatrolAssets;
    double NextPatrolAt = 0.;
    bool bHanbit = false;
    bool bPatrolNearby = false;
    void UpdatePatrols(ASDBPlayerController& PC, double Now, float DeltaTime);
    TArray<TWeakObjectPtr<USDBEnemyComponent>> Officers;
    TWeakObjectPtr<USDBEnemyComponent> CapturingOfficer;
    FVector PreviousPosition = FVector::ZeroVector;
    double NextDispatch = 0.;
    double NextCoverScan = 0.;
    double NextShot = 0.;
    float FlightTime = 0.f;
    UPROPERTY(Transient) TObjectPtr<USDBWeaponDefinition> TaserDefinition;
    UPROPERTY(Transient) TObjectPtr<USDBWeaponComponent> Taser;
    TWeakObjectPtr<USDBEnemyComponent> AimingOfficer;
    double DrawnAt = 0.;
    double FiredAt = -1.;
    double NextStun = 0.;
    int32 SpawnIndex = 0;
    void ReleaseTaser();
    void RaiseTo(ESDBWantedLevel NewLevel);
    void DispatchOnFoot(ASDBPlayerController& PC, double Now);
    void UpdateCapture(ASDBPlayerController& PC, float DeltaTime, bool bMoving);
};
