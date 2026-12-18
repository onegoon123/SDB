#include "Player/SDBShoulderCamera.h"

#include "Camera/PlayerCameraManager.h"
#include "Engine/World.h"
#include "Player/SDBPlayerController.h"
#include "Weapons/SDBWeaponComponent.h"

USDBShoulderCamera::USDBShoulderCamera()
{
    // Ragdoll framing and camera shakes compose on top of the walking view.
    Priority = 9;
}

bool USDBShoulderCamera::ModifyCamera(float DeltaTime, FMinimalViewInfo& InOutPOV)
{
    const auto* Controller = Cast<ASDBPlayerController>(CameraOwner->GetOwningPlayerController());
    const APawn* Pawn = Controller ? Controller->GetPawn() : nullptr;
    // During a vehicle blend UE evaluates both POVs. GetViewTarget() would
    // return the incoming actor for both calls, including the outgoing car.
    const FTViewTarget& View = &InOutPOV == &CameraOwner->PendingViewTarget.POV
        ? CameraOwner->PendingViewTarget : CameraOwner->ViewTarget;
    if (!Pawn || View.Target != Pawn)
    {
        Alpha = 0.f;
        return false;
    }

    // Preserve GASP's free-look to hip-fire blend, shifting 80/70 degrees to 70/60.
    InOutPOV.Rotation.Pitch += Controller->StrikeKick() * .66f;
    const auto* Weapons = Controller->Weapons.Get();
    const bool bAim = Weapons && Weapons->WeaponState != ESDBWeaponState::Holstered &&
        !Weapons->IsDrivingWeaponMode() && Weapons->IsAiming();
    constexpr float AimSeconds = .2f;
    constexpr float OnFootFOVOffset = -10.f;
    constexpr float AimFOV = 45.f;
    Alpha = FMath::Clamp(Alpha + (bAim ? DeltaTime : -DeltaTime) / AimSeconds, 0.f, 1.f);
    InOutPOV.FOV = FMath::Lerp(InOutPOV.FOV + OnFootFOVOffset, AimFOV, FMath::SmoothStep(0.f, 1.f, Alpha));

    constexpr float SwapSeconds = 0.22f;
    LeftBlend = FMath::Clamp(LeftBlend + (bLeftShoulder ? DeltaTime : -DeltaTime) / SwapSeconds, 0.0f, 1.0f);
    if (LeftBlend <= 0.0f) return false;

    // Mirror the live rig's lateral offset, including its free-look to aim blend.
    // Leave pitch, yaw and the rig's vertical motion alone.
    const FVector Right = FRotator(0.0, InOutPOV.Rotation.Yaw, 0.0).RotateVector(FVector::RightVector);
    const FVector Origin = Pawn->GetActorLocation();
    const double Side = FVector::DotProduct(InOutPOV.Location - Origin, Right);
    const FVector Desired = InOutPOV.Location - Right * (2.0 * Side * FMath::SmoothStep(0.0f, 1.0f, LeftBlend));

    // GASP only checked the original arm. Sweep the new arm from the character
    // so a corner between the player and the camera also blocks the view.
    const FVector Pivot = Origin + FVector::UpVector * Pawn->BaseEyeHeight;
    FCollisionQueryParams Query(SCENE_QUERY_STAT(SDBShoulderCamera), false, Pawn);
    FHitResult Hit;
    InOutPOV.Location = Pawn->GetWorld()->SweepSingleByChannel(
        Hit, Pivot, Desired, FQuat::Identity, ECC_Camera, FCollisionShape::MakeSphere(12.0f), Query)
        ? Hit.Location : Desired;
    return false;
}
