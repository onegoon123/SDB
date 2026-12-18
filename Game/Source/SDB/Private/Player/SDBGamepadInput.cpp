#include "Player/SDBPlayerController.h"
#include "Player/SDBCitySound.h"
#include "Engine/World.h"
#include "Engine/GameViewportClient.h"

#include "AI/SDBEnemyComponent.h"
#include "Combat/SDBHealthComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "InputCoreTypes.h"
#include "Vehicles/SDBVehicleDamageComponent.h"
#include "Weapons/SDBWeaponComponent.h"
#include "Weapons/SDBWeaponOverlayAnimInstance.h"
#if PLATFORM_WINDOWS
#include "GenericPlatform/InputDeviceRegistry.h"
#include "Player/SDBDualSenseRumble.h"
#endif

namespace
{
constexpr double AimAssistRange = 3000.0;
constexpr double AimAssistAngle = 4.0;
constexpr double AimAssistCorrectionRate = 4.0;
const FName AimAssistChest(TEXT("spine_03"));
}

#if PLATFORM_WINDOWS
void ASDBPlayerController::FDualSenseRumbleDeleter::operator()(FSDBDualSenseRumble* Rumble) const
{
    delete Rumble;
}
#endif

bool ASDBPlayerController::IsUsingDualSense() const
{
#if PLATFORM_WINDOWS
    if (bUsingGamepad && LastGamepadDevice.IsValid())
    {
        const TOptional<FInputDeviceDescriptor> Device = FInputDeviceRegistry::FindDescriptor(LastGamepadDevice);
        return Device && Device->InputDeviceName == TEXT("GameInput") && Device->HardwareDeviceIdentifier == TEXT("DualSense");
    }
#endif
    return false;
}

void ASDBPlayerController::TickActor(float DeltaTime, ELevelTick TickType, FActorTickFunction& TickFunction)
{
    Super::TickActor(DeltaTime, TickType, TickFunction);
    if (IsValid(this) && IsFreeRoaming() && !IsPaused() && GetWorld()->AllowAudioPlayback() &&
        GetWorld()->GetGameViewport() && !GetWorld()->GetGameViewport()->IgnoreInput())
    {
        if (!CitySound) CitySound = MakeShared<FSDBCitySound>();
        CitySound->bRadio = bRadio;
        CitySound->Tick(*this);
    }
#if PLATFORM_WINDOWS
    if (!IsValid(this) || !IsLocalController()) return;
    FForceFeedbackValues RumbleValues;
    if (TickType != LEVELTICK_PauseTick && !IsPaused() && bForceFeedbackEnabled && bUsingGamepad &&
        LastGamepadDevice.IsValid() &&
        IPlatformInputDeviceMapper::Get().GetInputDeviceConnectionState(LastGamepadDevice) == EInputDeviceConnectionState::Connected)
    {
        if (IsUsingDualSense())
        {
            // Reuse Unreal's mixed and scaled rumble channels for the controller's USB output.
            RumbleValues = ForceFeedbackValues;
            if (!DualSenseRumble && (RumbleValues.LeftLarge > 0.0f || RumbleValues.RightLarge > 0.0f ||
                                    RumbleValues.LeftSmall > 0.0f || RumbleValues.RightSmall > 0.0f))
                DualSenseRumble.Reset(new FSDBDualSenseRumble());
        }
    }
    if (DualSenseRumble) DualSenseRumble->Update(RumbleValues);
#endif
}

void ASDBPlayerController::UpdateRotation(float DeltaTime)
{
    ApplyGamepadAimAssist(DeltaTime);
    Super::UpdateRotation(DeltaTime);
}

void ASDBPlayerController::ApplyGamepadAimAssist(float DeltaTime)
{
    APawn* Shooter = GetPawn();
    const FVector2D LookInput(RotationInput.Yaw, RotationInput.Pitch);
    if (!bUsingGamepad || !Shooter || IsLookInputIgnored() || !CanUseOnFootActions() || LookInput.IsNearlyZero() ||
        Weapons->WeaponState != ESDBWeaponState::Ready || !IsInputKeyDown(EKeys::Gamepad_LeftTrigger)) return;
    const USDBWeaponDefinition* Definition = Weapons->GetDefinition();
    if (!Definition) return;

    FVector ViewLocation;
    FRotator ViewRotation;
    GetPlayerViewPoint(ViewLocation, ViewRotation);
    const FVector Forward = ViewRotation.Vector();
    const double Range = FMath::Min(AimAssistRange, static_cast<double>(Definition->Range));
    const double ConeDot = FMath::Cos(FMath::DegreesToRadians(AimAssistAngle));
    double BestDot = ConeDot;
    FVector TargetDirection = Forward;
    for (TActorIterator<APawn> It(GetWorld()); It; ++It)
    {
        const APawn& Candidate = **It;
        if (FVector::DistSquared(Candidate.GetActorLocation(), ViewLocation) > FMath::Square(Range) ||
            !Candidate.FindComponentByClass<USDBEnemyComponent>()) continue;
        const USDBHealthComponent* Health = Candidate.FindComponentByClass<USDBHealthComponent>();
        if (!Health || !Health->IsAlive()) continue;

        const USkeletalMeshComponent* Mesh = USDBWeaponOverlayAnimInstance::FindCharacterMesh(Candidate);
        const FVector Target = Mesh ? Mesh->GetSocketLocation(AimAssistChest) : Candidate.GetActorLocation();
        const FVector Direction = (Target - ViewLocation).GetSafeNormal();
        const double Dot = FVector::DotProduct(Forward, Direction);
        if (Dot <= BestDot || USDBVehicleDamageComponent::TraceWeapon(this, ViewLocation, Target, Shooter, nullptr).GetActor() != &Candidate)
            continue;
        BestDot = Dot;
        TargetDirection = Direction;
    }
    if (BestDot <= ConeDot) return;

    // Slow the stick near a visible target and keep the correction smaller than the player's input.
    const double Weight = FMath::SmoothStep(ConeDot, 1.0, BestDot);
    const FRotator Error = (TargetDirection.Rotation() - ViewRotation).GetNormalized();
    const FVector2D TargetError(Error.Yaw, Error.Pitch);
    const double CorrectionLimit = FMath::Min(AimAssistCorrectionRate * DeltaTime, LookInput.Size() * .25);
    const FVector2D Correction = TargetError.GetSafeNormal() * FMath::Min(TargetError.Size(), CorrectionLimit) * Weight;
    const FVector2D Adjusted = LookInput * FMath::Lerp(1.0, .55, Weight) + Correction;
    RotationInput.Yaw = Adjusted.X;
    RotationInput.Pitch = Adjusted.Y;
}

void ASDBPlayerController::PlayWeaponFireFeedback(ESDBWeaponType Type)
{
    if (!bUsingGamepad || !IsLocalController() || !bForceFeedbackEnabled) return;

    const bool bShotgun = Type == ESDBWeaponType::Shotgun;
    const bool bRifle = Type == ESDBWeaponType::Rifle;
    const float Strength = bShotgun ? .68f : (bRifle ? .32f : .42f);
    const float Duration = bShotgun ? .13f : (bRifle ? .065f : .085f);
    WeaponFeedback = PlayDynamicForceFeedback(Strength, Duration, bShotgun, false, false, true,
        EDynamicForceFeedbackAction::Start, WeaponFeedback);
}
