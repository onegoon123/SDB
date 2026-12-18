#pragma once

#include "CoreMinimal.h"
#include "AI/SDBWantedComponent.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "Subsystems/WorldSubsystem.h"
#include "SDBCityAI.generated.h"

class ASDBTrafficCitizen;
enum class ESDBNPCGroup : uint8;

UCLASS()
class USDBCrimeSubsystem final : public UWorldSubsystem
{
    GENERATED_BODY()
public:
    void Witness(ASDBPlayerController& PC, ESDBCrime Crime, AActor* Victim);
    void Cancel();
private:
    TWeakObjectPtr<ASDBTrafficCitizen> WitnessPawn;
    ESDBCrime Pending = ESDBCrime::VehicleTheft;
    FVector Location = FVector::ZeroVector;
    double WitnessedAt = 0.;
    double Expires = 0.;
    double Finish = 0.;
    FTimerHandle Call;
    void UpdateCall();
};

// Shared inventory, independent timers across player death / RestartLevel.
UCLASS()
class USDBHideoutProgress final : public UGameInstanceSubsystem
{
    GENERATED_BODY()
public:
    UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category="Hideout") int64 Cash = 0;
    // Presence means looted. Zero means waiting for the player to leave.
    TMap<int32, double> Cooldowns;
};

UCLASS()
class ASDBGangTerritory : public AActor
{
    GENERATED_BODY()
public:
    ASDBGangTerritory();
    UPROPERTY(EditAnywhere) FVector Bounds = FVector(820,955,350);
    UPROPERTY(EditAnywhere) FVector Door = FVector(-550,1050,105);
    UPROPERTY(EditAnywhere) FVector Parking = FVector(-1020,1443,42);
    UPROPERTY(EditAnywhere) TArray<FVector> Posts;
    UPROPERTY(EditAnywhere) float SearchSeconds = 30.f;
    void Step(ASDBPlayerController& PC, double Time, float Dt);
    void ResetCrew();
    bool Inside(const FVector& Location) const;
    bool Engaged() const { return Case.InProgress(); }
    void Disturb(const FVector& Position);
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;
private:
    UPROPERTY(Transient) FSDBPolicePatrol Crew;
    FSDBPursuit Case;
    double NextSpawn = 0.;
    double DisturbedUntil = 0.;
    bool bSpawned = false;
    bool bAtHome = true;
    bool SpawnCrew(ASDBPlayerController& PC);
    void OpenEntrance(float Dt);
    void ReleaseEntrance();
    TWeakObjectPtr<AActor> Gate;
    double OpenAngle=0.;
};


UCLASS()
class ASDBHideout final : public AActor
{
    GENERATED_BODY()
public:
    ASDBHideout();
    static constexpr double HalfWidth = 2400.;
    static constexpr double HalfDepth = 1920.;
    UPROPERTY(VisibleInstanceOnly, Category="Hideout") int32 SiteId = 0;
    UPROPERTY(VisibleInstanceOnly, Category="Hideout") FString SiteName;
    UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category="Hideout") bool bHasFirearms = false;
    UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category="Hideout") bool bHasRifles = false;
    UPROPERTY(VisibleInstanceOnly, Category="Hideout") TArray<FVector> Posts;
    UPROPERTY(EditAnywhere, Category="Hideout", meta=(ClampMin="1", Units="s")) float RespawnSeconds = 600.f;
    UPROPERTY(EditAnywhere, Category="Hideout") int32 CashReward = 50000;
    static bool IsFreeRoam(const ASDBPlayerController& PC);
    FVector Entrance = FVector::ZeroVector;
    void BuildYard();
    void Step(ASDBPlayerController& PC, double Time, float Dt);
    void Disturb(const FVector& Position);
    bool Engaged() const { return Case.InProgress(); }
    bool Inside(const FVector& Location) const;
    bool TryLoot(ASDBPlayerController& PC);
    bool CanLoot(const ASDBPlayerController& PC) const;
    bool IsCleared() const { return !Posts.IsEmpty() && Defeated.Num() == Posts.Num() && !IsLooted(); }
    int32 RemainingGuards() const { return Posts.Num() - Defeated.Num(); }
    UFUNCTION(BlueprintPure, Category="Hideout") FVector LootPosition() const;
    UFUNCTION(BlueprintPure, Category="Hideout") bool IsLooted() const;
    UFUNCTION(BlueprintPure, Category="Hideout") double RemainingSeconds() const;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;
private:
    UFUNCTION()
    void GuardHit(AActor* Victim, float Damage, const UDamageType* Type, AController* InstigatorController, AActor* Causer);
    USDBHideoutProgress& Progress() const;
    void Unload();
    FVector Stash = FVector::ZeroVector;
    TArray<TWeakObjectPtr<USDBEnemyComponent>> Guards;
    TSet<int32> Defeated;
    FSDBPursuit Case;
    double DisturbedUntil = 0.;
};

UCLASS()
class USDBPursuitSubsystem final : public UTickableWorldSubsystem
{
    GENERATED_BODY()
public:
    virtual void OnWorldBeginPlay(UWorld& World) override;
    virtual void Tick(float DeltaTime) override;
    virtual bool IsTickable() const override { return bHanbit; }
    virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(USDBPursuitSubsystem,STATGROUP_Tickables); }
    bool GangActive() const;
    const TArray<TWeakObjectPtr<ASDBHideout>>& GetHideouts() const { return Hideouts; }
    ASDBHideout* NearestHideout(const FVector& Location) const;
    int32 DrawAppearance(ESDBNPCGroup Group, int32 Count);
    bool IsLoadingAppearances() const;
    void Disturb(const FVector& Position);
private:
    struct FAppearanceDeck
    {
        TArray<int32> Remaining;
        int32 Last = INDEX_NONE;
        int32 Size = 0;
    };
    TMap<ESDBNPCGroup, FAppearanceDeck> AppearanceDecks;
    TSharedPtr<FStreamableHandle> AppearanceAssets;
    int32 NextAppearance = INDEX_NONE;
    bool bHanbit = false;
    float Elapsed = 0;
    TWeakObjectPtr<ASDBGangTerritory> Club;
    TArray<TWeakObjectPtr<ASDBHideout>> Hideouts;
    void ClearYardPlanting(ULevel* Level, UWorld* World);
    double NextThreat = 0.;
};
