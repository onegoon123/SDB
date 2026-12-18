#include "Player/SDBVehicleAimCamera.h"

#include "Camera/PlayerCameraManager.h"
#include "Engine/World.h"
#include "Player/SDBPlayerController.h"
#include "Vehicles/SDBDrivableVehicle.h"
#include "Vehicles/SDBVehicleDriverComponent.h"
#include "Weapons/SDBWeaponComponent.h"

namespace
{
constexpr float AimBlendInSeconds = 0.18f;
constexpr float AimBlendOutSeconds = 0.24f;
constexpr double SideOffset = 165.0;
constexpr double HeightOffset = 28.0;
constexpr float CameraProbeRadius = 12.0f;
}

USDBVehicleAimCamera::USDBVehicleAimCamera()
{
    Priority = 11;
}

bool USDBVehicleAimCamera::ModifyCamera(float DeltaTime, FMinimalViewInfo& InOutPOV)
{
    const auto* Controller = Cast<ASDBPlayerController>(CameraOwner->GetOwningPlayerController());
    const auto* Driver = Controller ? Controller->VehicleDriver.Get() : nullptr;
    const ASDBDrivableVehicle* Vehicle = Driver ? Driver->Vehicle.Get() : nullptr;
    if (!Vehicle || !Driver->IsSeated() || CameraOwner->GetViewTarget() != Vehicle)
    {
        AimBlend = 0.0f;
        return false;
    }

    const bool bAiming = Controller->Weapons->IsVehicleAiming();
    const float BlendSeconds = bAiming ? AimBlendInSeconds : AimBlendOutSeconds;
    AimBlend = FMath::Clamp(AimBlend + (bAiming ? DeltaTime : -DeltaTime) / BlendSeconds, 0.0f, 1.0f);
    if (AimBlend <= 0.0f) return false;

    // Keep the current orbit direction so the center reticle and the camera aim ray stay aligned.
    const FVector Right = FRotator(0.0, InOutPOV.Rotation.Yaw, 0.0).RotateVector(FVector::RightVector);
    const float Weight = FMath::SmoothStep(0.0f, 1.0f, AimBlend);
    const FVector Desired = InOutPOV.Location + Weight * (Right * SideOffset + FVector::UpVector * HeightOffset);
    FCollisionQueryParams Query(SCENE_QUERY_STAT(SDBVehicleAimCamera), false, Vehicle);
    Query.AddIgnoredActor(Controller->GetPawn());
    FHitResult Hit;
    const FCollisionShape Probe = FCollisionShape::MakeSphere(CameraProbeRadius);
    InOutPOV.Location = Vehicle->GetWorld()->SweepSingleByChannel(
        Hit, InOutPOV.Location, Desired, FQuat::Identity, ECC_Camera, Probe, Query) ? Hit.Location : Desired;
    return false;
}
