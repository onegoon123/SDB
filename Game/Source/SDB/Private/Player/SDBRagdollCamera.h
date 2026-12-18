#pragma once

#include "Camera/CameraModifier.h"
#include "Camera/CameraTypes.h"
#include "SDBRagdollCamera.generated.h"

class APawn;
class USkeletalMeshComponent;

/** Frames the controlled player's physical mesh until they finish getting up. */
UCLASS()
class USDBRagdollCamera : public UCameraModifier
{
    GENERATED_BODY()

public:
    USDBRagdollCamera();
    void Follow(APawn& InPawn, USkeletalMeshComponent& InMesh);
    void StopFollowing(const USkeletalMeshComponent& InMesh);
    virtual bool ModifyCamera(float DeltaTime, FMinimalViewInfo& InOutPOV) override;

private:
    TWeakObjectPtr<APawn> Pawn;
    TWeakObjectPtr<USkeletalMeshComponent> Mesh;
    FVector SmoothedFocus = FVector::ZeroVector;
    FMinimalViewInfo LastView;
    float Elapsed = 0.0f;
    float InitialPitch = 0.0f;
    bool bEnding = false;
    bool bHasView = false;
};
