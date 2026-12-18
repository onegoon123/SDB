#pragma once

#include "CoreMinimal.h"
#include "Vehicles/SDBVehicleRider.h"
#include "AI/SDBPursuit.h"
#include "SDBPolicePatrol.generated.h"

class ASDBDrivableVehicle;
class ASDBPlayerController;
class USDBEnemyComponent;
class UAudioComponent;
class UStaticMeshComponent;
struct FStreamableHandle;

// Seat reservations survive dismounts. The vehicle owns exactly one record per front door.
USTRUCT()
struct FSDBNPCSeat
{
    GENERATED_BODY()
    enum class EState : uint8 { Foot, Entering, Seated, Exiting };
    UPROPERTY(Transient) FSDBVehicleRider Rider;
    EState State = EState::Foot;
    double Deadline = 0.;
    bool Busy() const { return State==EState::Entering || State==EState::Exiting; }
    bool Step(ASDBPlayerController& PC, ASDBDrivableVehicle& Car, USDBEnemyComponent& NPC,
              bool Passenger, bool Board, double Now, const FVector* Via = nullptr);
};

// Routing and Chaos inputs only. The caller owns occupants, objectives and arrival rules.
struct FSDBRoadDriver
{
    void Drive(ASDBDrivableVehicle& Vehicle, const FVector& Destination, double Now,
               double SpeedLimit, double Gap, AActor* Left, AActor* Right);
    TArray<FVector> Route;
    double NextRoute = 0.;
    float Stopped = 0.f;
    double ReverseUntil = 0.;
    double NextReverse = 0.;
    double BlockedUntil = 0.;
    float TurnSide = 0.f;
};

/** Shared by dispatch, territory crews and the scripted mission car. */
USTRUCT()
struct FSDBPolicePatrol
{
    GENERATED_BODY()

    static TSharedPtr<FStreamableHandle> RequestAssets();
    enum class EDispatch { Preparing, Ready, Failed };
    EDispatch PrepareDispatch(ASDBPlayerController& PC, int32 Unit, const FVector& FirstApproach);
    bool SpawnRival(ASDBPlayerController& PC, UClass* SedanClass);
    void FollowRivalTarget(const FVector& Destination, double Now, double SpeedLimit);
    void Update(ASDBPlayerController& PC, FSDBPursuit& Case, double Now, float DeltaTime, int32 Unit);
    TWeakObjectPtr<USDBEnemyComponent> Passenger;
    UPROPERTY(Transient) FSDBNPCSeat Left;
    UPROPERTY(Transient) FSDBNPCSeat Right;
    bool bGang = false;
    bool bReturningHome = false;
    FVector Garage = FVector::ZeroVector;
    TOptional<FVector> Entrance;
    bool OnFoot() const { return Left.State==FSDBNPCSeat::EState::Foot && Right.State==FSDBNPCSeat::EState::Foot; }
    bool MovingCrew() const { return Left.State!=FSDBNPCSeat::EState::Foot || bWantCar; }
    bool IsActive() const { return !bStandingDown && Car.IsValid() && Driver.IsValid() && !bOutOfService; }
    void ReleaseCar();
    bool bCarTaken = false;
    void StandDown();
    void Retire();

    TWeakObjectPtr<ASDBDrivableVehicle> Car;
    TWeakObjectPtr<USDBEnemyComponent> Driver;
    double HiddenSince = -1.;
    bool bStandingDown = false;

private:
    TWeakObjectPtr<UStaticMeshComponent> Red, Blue;
    TWeakObjectPtr<UAudioComponent> Siren;
    void StopSiren();
    FSDBRoadDriver RoadDriver;
    bool bWantCar = true;
    double HoldUntil = 0.;
    double WaitUntil = 0.;
    double RetryAt = 0.;
    FVector ReturnGoal = FVector::ZeroVector;
    bool bOutOfService = false;
    FVector LastSearchPoint = FVector::ZeroVector;
    TOptional<FVector> SearchRoad;
    void Drive(const FVector& Destination, double Now, double SpeedLimit, double Gap);
    bool SeatPassenger();
};
