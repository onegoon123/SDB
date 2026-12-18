#pragma once

#include "CoreMinimal.h"
#include "Components/PoseableMeshComponent.h"
#include "SDBFittedPose.generated.h"

// Non-rendering leader for a fitted outfit. Reuse the pawn's finished animation
// (including vehicle poses) without evaluating an extra animation graph per part.
UCLASS(Transient)
class USDBFittedPose final : public UPoseableMeshComponent
{
    GENERATED_BODY()
public:
    void Bind(USkeletalMeshComponent& Driver, USkeletalMesh& Body);
    bool BindRigidHair(USkeletalMeshComponent& Hair);
    void BeginCuff(USkeletalMeshComponent& Subject);
    bool bSeated = false;
    bool bPatrol = false;
    FVector OutfitOffset = FVector::ZeroVector;
private:
    struct FBone
    {
        FQuat Basis;
        int32 SourceIndex;
    };
    TArray<FBone> Mapping;
    // Lists include the twist/corrective bones that travel with each segment.
    struct FLimb
    {
        int32 Start = INDEX_NONE;
        int32 Joint = INDEX_NONE;
        int32 End = INDEX_NONE;
        TArray<int32> Upper, Lower, Tip;
        bool Bind(const FReferenceSkeleton& Rig, FName A, FName B, FName C);
        void Reach(TArray<FTransform>& Pose, const FVector& Goal, const FVector& Hint, bool bUsePole = false) const;
    };
    struct FArm : FLimb
    {
        void Gesture(TArray<FTransform>& Pose, const FVector& Goal, const FVector& Pole, double Weight,
            const FVector& PalmDirection = FVector::ZeroVector) const;
        double Length = 0.;
        int32 Knuckle = INDEX_NONE;
        int32 Collar = INDEX_NONE;
        int32 Pectoral = INDEX_NONE;
        int32 Lat = INDEX_NONE;
    };
    FArm Arms[2];
    struct FLeg : FLimb
    {
        int32 Toe = INDEX_NONE;
        double AnkleDelta = 0.;
    };
    FLeg Legs[2];
    bool bHasLimbs = false;
    void FitContacts(TArray<FTransform>& Pose, const TArray<FTransform>& Motion, bool bGrip) const;
    int32 Chest = INDEX_NONE;
    int32 Neck = INDEX_NONE;
    TArray<TPair<int32, double>> TorsoRadii;
    double ShoulderClearance = 0.;
    bool bAthletic = false;
    void FitUpperBody(TArray<FTransform>& Pose) const;
    TWeakObjectPtr<USkeletalMeshComponent> Source;
    int32 SourceBones = 0;
    int32 Pelvis = INDEX_NONE;
    int32 Head = INDEX_NONE;
    TWeakObjectPtr<USkeletalMeshComponent> RigidHair;
    FTransform HeadBindInverse = FTransform::Identity;
    TArray<int32> BodyChain, HeadChain;
    double LastLookUpdate = 0., LookYaw = 0.;
    TWeakObjectPtr<USkeletalMeshComponent> CuffTarget;
    TWeakObjectPtr<class UStaticMeshComponent> Cuffs[2];
    double CuffStart = 0.;
    bool bLatched = false;
    void PoseArrest(TArray<FTransform>& Pose);
    void PoseCitizen(TArray<FTransform>& Pose, class ASDBTrafficCitizen& Person, double Now);
    void UpdateHair(const TArray<FTransform>& Pose) const;
    int32 GripHand = INDEX_NONE;
    int32 TriggerFinger = INDEX_NONE;
    double HeightRatio = 1.;
    double LastPublish = -1.;
    bool bPublishedSeated = false;
    void Publish();
};
