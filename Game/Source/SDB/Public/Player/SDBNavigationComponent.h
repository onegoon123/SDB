#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "SDBNavigationComponent.generated.h"

class ASDBDrivableVehicle;
struct FInputKeyEventArgs;

/** A map pin belongs to the player. Route guidance belongs to the current drive. */
UCLASS(ClassGroup=(SDB))
class SDB_API USDBNavigationComponent : public UActorComponent
{
    GENERATED_BODY()

public:
    USDBNavigationComponent();
    UFUNCTION(BlueprintCallable, Category="Map") void SetDestination(FVector Location);
    UFUNCTION(BlueprintCallable, Category="Map") void ClearDestination();
    UFUNCTION(BlueprintPure, Category="Map") bool IsGuiding() const;
    UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category="Map") bool bMapOpen = false;
    UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category="Map") bool bHasDestination = false;
    UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category="Map") FVector Destination = FVector::ZeroVector;
    /** Closest reachable point on the road network. Valid while guiding. */
    UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category="Map") FVector DrivingGoal = FVector::ZeroVector;
    UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category="Map") float RemainingMeters = 0.f;

    enum class ETurn { Finish, Left, Right, Reverse, Join };
    bool HandleInput(const FInputKeyEventArgs& Input);
    void CloseMap();
    bool IsAvailable() const { return bAvailable; }
    bool IsPointingAtHideout(FVector2D Anchor) const;
    const ASDBDrivableVehicle* DrivingCar() const;
    const TArray<FVector>& GetRoute() const { return Route; }
    ETurn GetTurn() const { return Turn; }
    float GetTurnMeters() const { return TurnMeters; }
    bool HasArrived() const;
    bool IsApproachOnly() const;
    bool ReachedApproach() const { return bReachedApproach; }
    FVector2D GetCursor() const { return Cursor; }
    FVector2D GetCenter() const { return Center; }
    double CmPerUnit() const { return 360. / Zoom; }
    static FVector2D MapSize() { return FVector2D(896., 688.); }
    // Offset the badge from its anchor so a destination pin can occupy the same site.
    static FVector2D HideoutBadge(FVector2D Relative)
    {
        const FVector2D Half = MapSize() * .5;
        return {FMath::Clamp(Relative.X, 17.-Half.X, Half.X-17.),
            Relative.Y + (Relative.Y + Half.Y < 62. ? 38. : -38.)};
    }

protected:
    virtual void BeginPlay() override;
    virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* TickFunction) override;

private:
    bool bAvailable = false;
    bool bReachedApproach = false;
    FVector2D Center = FVector2D::ZeroVector;
    FVector2D Cursor = FVector2D::ZeroVector;
    FVector2D Stick = FVector2D::ZeroVector;
    double Zoom = 1.;
    double LastInputTime = 0.;
    double ArrivedUntil = 0.;
    double NextUpdate = 0.;
    int32 GoalLane = INDEX_NONE;
    TArray<double> Costs;
    TArray<int32> NextLane;
    TArray<FVector> Route;
    ETurn Turn = ETurn::Finish;
    float TurnMeters = 0.f;

    void MoveCursor(FVector2D Delta);
    void BuildRoutes(int32 StartNode);
    void UpdateRoute(const ASDBDrivableVehicle& Car);
    void StopGuidance();
};
