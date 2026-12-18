#pragma once
#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "AI/SDBPolicePatrol.h"
#include "Player/SDBFreeRoam.h"
#include "SDBStreetEvents.generated.h"

class ASDBTrafficCitizen;
class ASDBPlayerController;
class ASDBDrivableVehicle;
class UStaticMeshComponent;

// Single-player city events share the controller lifetime, including local respawns.
UCLASS()
class USDBStreetEvents final : public UActorComponent
{
    GENERATED_BODY()
public:
    USDBStreetEvents();
    static USDBStreetEvents* Find(const UObject& Context);
    bool HasOutfit() const { return bOutfit; }
    bool HasCar() const { return bPurchased; }
    bool Interact();
    enum class ETarget { None, Bounty, Cash, Closed };
    ETarget AimTarget();
    SDBRoam::ETradeResult Shop(const SDBRoam::FOffer& Offer);
    void Crash(ASDBDrivableVehicle& Car, float Delta);
    void Injured(APawn& Person, bool Bullet);
    void Signal(ASDBDrivableVehicle& Car, int32 Mode, double Duration, bool Toggle = false);
    double Slowdown(const ASDBDrivableVehicle& Car, double Now) const;
    void Watch(const FVector& Point, AActor* Except = nullptr);
    bool TryDispute(ASDBTrafficCitizen& A, ASDBTrafficCitizen& B);
    void MarkBounty(int32 Site, AActor* Guard) { if (!Paid.Contains(Site)) BountyTarget=Guard; }
    void Bounty(int32 Site, int32 Slot, ASDBPlayerController& PC);
    static void Drop(const AActor& Victim, float Radius);
private:
    void TickComponent(float Dt, ELevelTick Type, FActorComponentTickFunction* Fn) override;
    ASDBTrafficCitizen* Target(bool& Market) const;
    ASDBDrivableVehicle* Deliver(const FVector& At, bool Rescue);
    void Emergency(double Now, float Dt);
    void Lights(double Now);
    bool Wear(bool Alternate);
    struct FBlink
    {
        TWeakObjectPtr<ASDBDrivableVehicle> Car;
        TWeakObjectPtr<UStaticMeshComponent> Bulbs[4];
        int32 Side = 0;
        double Ends = 0.;
    };
    TArray<FBlink> Indicators;
    TWeakObjectPtr<APawn> Dressed, Patient;
    TWeakObjectPtr<ASDBDrivableVehicle> Owned, Ambulance;
    TWeakObjectPtr<ASDBTrafficCitizen> Medic;
    TWeakObjectPtr<UStaticMeshComponent> Beacon[2];
    FSDBRoadDriver Route;
    // Only throttle the visual prompt. Recheck range and visibility at the actual key press.
    TWeakObjectPtr<ASDBTrafficCitizen> PromptTarget;
    double NextPrompt = 0.;
    bool bMarketPrompt = false;
    double NextDrop = 0., NextIncident = 0.;
    TArray<TWeakObjectPtr<ASDBDrivableVehicle>> Abandoned;
    TMap<TWeakObjectPtr<APawn>,double> Bleeds;
    double RescueUntil = 0., NextCall = 0., TreatAt = 0., Retry = 0.;
    double NextCrowd = 0., NextEvent = 0., NextShop = 0., NextBump = 0., NextScene = 0.;
    FVector Accident = FVector::ZeroVector;
    double QueueUntil = 0.;
    TSet<TWeakObjectPtr<APawn>> Robbed;
    TSet<int32> Paid;
    TWeakObjectPtr<AActor> BountyTarget;
    bool bOutfit = false, bAlternate = false, bPurchased = false;
};
