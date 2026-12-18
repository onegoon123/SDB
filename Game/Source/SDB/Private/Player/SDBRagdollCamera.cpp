#include "Player/SDBRagdollCamera.h"

#include "Camera/PlayerCameraManager.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"

namespace
{
constexpr float BlendInSeconds = 0.14f;
constexpr float BlendOutSeconds = 0.32f;
constexpr float RagdollFOV = 80.0f;
constexpr double MinimumDistance = 330.0;
constexpr double FocusPadding = 18.0;
constexpr double MaximumFocusLag = 65.0;
const FName FrameBones[] = {TEXT("pelvis"), TEXT("head"), TEXT("hand_l"), TEXT("hand_r"),
                           TEXT("foot_l"), TEXT("foot_r")};

FBox GetBodyFrame(const USkeletalMeshComponent& Body)
{
    FBox Frame(ForceInit);
    for (const FName Bone : FrameBones)
        if (Body.GetBoneIndex(Bone) != INDEX_NONE) Frame += Body.GetSocketLocation(Bone);
    return Frame.IsValid ? Frame : Body.Bounds.GetBox();
}

FVector SweepCamera(const APawn& Pawn, const FVector& Pivot, const FVector& Desired)
{
    const FCollisionQueryParams Query(SCENE_QUERY_STAT(SDBRagdollCamera), false, &Pawn);
    const FCollisionShape Shape = FCollisionShape::MakeSphere(12.0f);
    FHitResult Hit;
    if (Pawn.GetWorld()->SweepSingleByChannel(Hit, Pivot, Desired, FQuat::Identity, ECC_Camera, Shape, Query))
        return Hit.Location;
    return Desired;
}
}

USDBRagdollCamera::USDBRagdollCamera()
{
    // Compose the framing before the engine applies camera shakes.
    Priority = 10;
}

void USDBRagdollCamera::Follow(APawn& InPawn, USkeletalMeshComponent& InMesh)
{
    Pawn = &InPawn;
    Mesh = &InMesh;
    Elapsed = 0.0f;
    bEnding = false;
    bHasView = false;
    EnableModifier();
}

void USDBRagdollCamera::StopFollowing(const USkeletalMeshComponent& InMesh)
{
    if (Mesh.Get() != &InMesh || bEnding) return;
    bEnding = true;
    Elapsed = 0.0f;
}

bool USDBRagdollCamera::ModifyCamera(float DeltaTime, FMinimalViewInfo& InOutPOV)
{
    APlayerController* Player = CameraOwner ? CameraOwner->GetOwningPlayerController() : nullptr;
    APawn* ControlledPawn = Pawn.Get();
    if (!Player || !ControlledPawn || Player->GetPawn() != ControlledPawn)
    {
        DisableModifier(true);
        return false;
    }

    if (!Mesh.IsValid() && !bEnding)
    {
        bEnding = true;
        Elapsed = 0.0f;
    }
    Elapsed += DeltaTime;
    if (bEnding)
    {
        if (!bHasView || Elapsed >= BlendOutSeconds)
        {
            DisableModifier(true);
            return false;
        }
        InOutPOV.BlendViewInfo(LastView, 1.0f - FMath::SmoothStep(0.0f, 1.0f, Elapsed / BlendOutSeconds));
        return false;
    }

    const FBox Body = GetBodyFrame(*Mesh.Get());
    const FVector Center = Body.GetCenter();
    const FRotator Control = Player->GetControlRotation();
    if (!bHasView)
    {
        InitialPitch = Control.Pitch;
        SmoothedFocus = Center;
    }
    SmoothedFocus = FMath::VInterpTo(SmoothedFocus, Center, DeltaTime, 15.0f);
    SmoothedFocus = Center + (SmoothedFocus - Center).GetClampedToMaxSize(MaximumFocusLag);

    int32 Width = 0;
    int32 Height = 0;
    Player->GetViewportSize(Width, Height);
    const double Aspect = Width > 0 && Height > 0 ? double(Width) / double(Height) : 16.0 / 9.0;
    const double HalfFovTangent = FMath::Tan(FMath::DegreesToRadians(0.5 * RagdollFOV)) / FMath::Max(1.0, Aspect);
    const double FramingRadius = Body.GetExtent().Size() + FocusPadding + FVector::Dist(Center, SmoothedFocus);
    const double Distance = FMath::Max(MinimumDistance, FramingRadius / FMath::Sin(FMath::Atan(HalfFovTangent)));

    const double Pitch = FMath::Clamp(-28.0 + FRotator::NormalizeAxis(Control.Pitch - InitialPitch), -64.0, -10.0);
    const FVector Pivot = SmoothedFocus + FVector(0.0, 0.0, 22.0);
    FVector CameraLocation = SweepCamera(*ControlledPawn, Pivot, SmoothedFocus - FRotator(Pitch, Control.Yaw, 0).Vector() * Distance);
    if (FVector::DistSquared(Pivot, CameraLocation) < FMath::Square(0.65 * Distance) && Pitch > -56.0)
    {
        const FVector HighCamera = SweepCamera(*ControlledPawn, Pivot,
            SmoothedFocus - FRotator(-56.0, Control.Yaw, 0).Vector() * Distance);
        if (FVector::DistSquared(Pivot, HighCamera) > FVector::DistSquared(Pivot, CameraLocation))
            CameraLocation = HighCamera;
    }

    FMinimalViewInfo FramedView = InOutPOV;
    FramedView.Location = CameraLocation;
    FramedView.Rotation = (Center - CameraLocation).Rotation();
    FramedView.FOV = RagdollFOV;
    InOutPOV.BlendViewInfo(FramedView, FMath::SmoothStep(0.0f, 1.0f, Elapsed / BlendInSeconds));
    LastView = InOutPOV;
    bHasView = true;
    return false;
}
