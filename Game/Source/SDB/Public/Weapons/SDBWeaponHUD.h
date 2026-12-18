#pragma once
#include "CoreMinimal.h"
#include "GameFramework/HUD.h"
#include "SDBWeaponHUD.generated.h"

class UTexture2D;
class ULocalPlayer;
class SWidget;
class ASDBPlayerController;
class ASDBDrivableVehicle;
class UStaticMeshComponent;

UCLASS()
class SDB_API ASDBWeaponHUD : public AHUD
{
    GENERATED_BODY()
public:
    ASDBWeaponHUD();
    virtual void DrawHUD() override;
    bool HasDoorPrompt() const { return bDoorPrompt; }
    FVector2D DoorScreenPosition() const { return DoorUV; }

protected:
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
    UPROPERTY(VisibleDefaultsOnly, Category="HUD") TObjectPtr<UTexture2D> CrosshairTexture;
    UPROPERTY(VisibleDefaultsOnly, Category="HUD") TObjectPtr<UTexture2D> HitMarkerTexture;

    TWeakObjectPtr<ULocalPlayer> StatusPlayer;
    TSharedPtr<SWidget> StatusOverlay;

    FVector2D DoorUV = FVector2D::ZeroVector;
    TWeakObjectPtr<ASDBDrivableVehicle> BoardableVehicle;
    TWeakObjectPtr<UStaticMeshComponent> BoardingDoor;
    bool bPassengerDoor = false;
    bool bDoorPrompt = false;
    double NextBoardingQueryAt = 0.0;

    void UpdateBoardingPrompt(const ASDBPlayerController& PC, APawn& Pawn);
    void DrawPoliceMarkers(const ASDBPlayerController& PC, const APawn& Pawn);

    void DrawCrosshair(const FVector2D& Center, float UIScale, float SpreadDegrees, const FLinearColor& Color);
    void DrawHitMarker(const FVector2D& Center, float UIScale, double LastHitTime, bool bEnemyKilled);
};
