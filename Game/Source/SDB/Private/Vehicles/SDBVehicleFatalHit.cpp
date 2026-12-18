#include "Vehicles/SDBVehicleFatalHit.h"

#include "Animation/AnimSequence.h"
#include "Animation/AnimSingleNodeInstanceProxy.h"
#include "Animation/PoseSnapshot.h"
#include "BonePose.h"
#include "Components/SkeletalMeshComponent.h"
#include "GameFramework/Pawn.h"
#include "TwoBoneIK.h"
#include "Vehicles/SDBDrivableVehicle.h"
#include "Vehicles/SDBVehiclePose.h"
#include "Weapons/SDBWeaponOverlayAnimInstance.h"

namespace
{
struct FSeatReaction : FAnimSingleNodeInstanceProxy
{
    using FAnimSingleNodeInstanceProxy::FAnimSingleNodeInstanceProxy;
    TArray<FTransform> Snapshot;
    FTransform InitialHip = FTransform::Identity;
    int32 HipIndex = INDEX_NONE;
    FVector Forward = FVector::ForwardVector, Right = FVector::RightVector;
    float FrontImpulse = 0.f, SideImpulse = 0.f;
    float Time = 0.f;
    bool bPassenger = false;

    virtual void UpdateAnimationNode(const FAnimationUpdateContext& Context) override
    {
        FAnimSingleNodeInstanceProxy::UpdateAnimationNode(Context);
        Time = FMath::Min(Time + Context.GetDeltaTime(), USDBVehicleFatalHit::SettleSeconds);
    }

    virtual bool Evaluate(FPoseContext& Output) override
    {
        if (!FAnimSingleNodeInstanceProxy::Evaluate(Output)) return false;
        if (HipIndex == INDEX_NONE) return true;
        // Ease back from the actual displayed pose, including an occupant leaning out.
        if (Time < .5f)
            SDBVehiclePose::BlendFromSnapshot(Output.Pose, Snapshot, HipIndex, InitialHip,
                FMath::SmoothStep(.05f, .5f, Time));

        const auto& Bones = Output.Pose.GetBoneContainer();
        const auto Bone = [&](FName Name)
        {
            FBoneReference Ref(Name);
            Ref.Initialize(Bones);
            return Ref.GetCompactPoseIndex(Bones);
        };
        const auto Hip = Bone(TEXT("pelvis"));
        if (!Hip.IsValid()) return true;
        FCSPose<FCompactPose> Pose;
        Pose.InitPose(Output.Pose);
        const auto Ramp = [this](float Begin, float End) { return FMath::SmoothStep(Begin, End, Time); };
        const float Impact = Ramp(0.f, .085f) * (1.f - Ramp(.085f, .32f));
        const float Sag = Ramp(.12f, .79f) - .085f * Ramp(.79f, 1.06f) + .025f * Ramp(1.06f, 1.25f);
        const float Drop = Ramp(.21f, .85f) - .08f * Ramp(.85f, 1.19f);
        const float Pitch = FrontImpulse * 13.f * Impact + (bPassenger ? 21.f : 42.f) * Sag;
        const float Roll = SideImpulse * 12.f * Impact + (bPassenger ? 23.f : 5.f * SideImpulse) * Sag;
        const auto Bend = [&](FName Name, float ForwardDegrees, float SideDegrees)
        {
            const auto Index = Bone(Name);
            if (!Index.IsValid()) return;
            auto Joint = Pose.GetComponentSpaceTransform(Index);
            const FQuat Rotation = FQuat(Right, FMath::DegreesToRadians(ForwardDegrees)) *
                                   FQuat(Forward, FMath::DegreesToRadians(-SideDegrees));
            Joint.SetRotation((Rotation * Joint.GetRotation()).GetNormalized());
            const FBoneTransform Changed[] = {{Index, Joint}};
            Pose.SafeSetCSBoneTransforms(MakeArrayView(Changed));
        };
        Bend(TEXT("spine_01"), Pitch * .45f, Roll * .5f);
        Bend(TEXT("spine_03"), Pitch * .35f, Roll * .35f);
        Bend(TEXT("spine_05"), Pitch * .2f, Roll * .15f);
        Bend(TEXT("neck_01"), Drop * 21.f - FrontImpulse * 8.f * Impact, Drop * 7.f);
        Bend(TEXT("head"), Drop * 12.f, 0.f);

        const FVector Up = Forward.Cross(Right);
        const FVector Lap = Pose.GetComponentSpaceTransform(Hip).GetLocation();
        const auto Release = [&](FName UpperName, FName LowerName, FName HandName, double Side)
        {
            const auto A = Bone(UpperName), B = Bone(LowerName), C = Bone(HandName);
            if (!A.IsValid() || !B.IsValid() || !C.IsValid()) return;
            const double Weight = Side < 0 ? Ramp(.12f, .74f) : Ramp(.21f, .9f);
            if (Weight <= ZERO_ANIMWEIGHT_THRESH) return;
            auto Upper = Pose.GetComponentSpaceTransform(A);
            auto Lower = Pose.GetComponentSpaceTransform(B);
            auto Hand = Pose.GetComponentSpaceTransform(C);
            const FVector Rest = Lap + Forward * (Side < 0 ? 34. : 22.) + Right * (Side * 17.) + Up * 6.;
            const FVector Pole = Lap + Right * (Side * 33.) - Up * 8.;
            AnimationCore::SolveTwoBoneIK(Upper, Lower, Hand, Pole, Rest, false, 1., 1.);
            const FBoneTransform Arm[] = {{A, Upper}, {B, Lower}, {C, Hand}};
            Pose.LocalBlendCSBoneTransforms(MakeArrayView(Arm), Weight);
        };
        Release(TEXT("upperarm_l"), TEXT("lowerarm_l"), TEXT("hand_l"), -1.);
        Release(TEXT("upperarm_r"), TEXT("lowerarm_r"), TEXT("hand_r"), 1.);
        FCSPose<FCompactPose>::ConvertComponentPosesToLocalPoses(MoveTemp(Pose), Output.Pose);
        Output.Pose.NormalizeRotations();
        return true;
    }
};
}

FAnimInstanceProxy* USDBVehicleFatalHit::CreateAnimInstanceProxy() { return new FSeatReaction(this); }

bool USDBVehicleFatalHit::Start(APawn& Pawn, ASDBDrivableVehicle& Car, const FVector& Direction)
{
    auto* Mesh = USDBWeaponOverlayAnimInstance::FindCharacterMesh(Pawn);
    auto* Node = Mesh ? Mesh->GetSingleNodeInstance() : nullptr;
    auto* Idle = Node ? Cast<UAnimSequence>(Node->GetAnimationAsset()) : nullptr;
    // Boarding, carjacking, ejection and walk-out already have their own release paths.
    if (!Idle || (Idle != Car.DriveAnimation && Idle != Car.PassengerIdleAnimation)) return false;
    const bool bRight = Idle == Car.PassengerIdleAnimation;
    FPoseSnapshot Snapshot;
    Mesh->SnapshotPose(Snapshot);
    const int32 HipIndex = Mesh->GetBoneIndex(TEXT("pelvis"));
    if (!Snapshot.bIsValid || !Snapshot.LocalTransforms.IsValidIndex(HipIndex)) return false;
    const FTransform Hip = Mesh->GetSocketTransform(TEXT("pelvis"), RTS_Component);
    Mesh->SetForcedLOD(1);
    Mesh->SetComponentTickIntervalAndCooldown(0.f);
    Mesh->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
    Mesh->SetDisablePostProcessBlueprint(true);
    Mesh->SetAnimInstanceClass(StaticClass());
    auto* Instance = CastChecked<USDBVehicleFatalHit>(Mesh->GetAnimInstance());
    Instance->SetAnimationAsset(Idle, false, 0.f);
    Instance->PlayAnim(false, 0.f);
    auto& Pose = Instance->GetProxyOnGameThread<FSeatReaction>();
    Pose.Snapshot = MoveTemp(Snapshot.LocalTransforms);
    Pose.HipIndex = HipIndex;
    Pose.InitialHip = Hip;
    Pose.bPassenger = bRight;
    const auto& Frame = Mesh->GetComponentTransform();
    Pose.Forward = Frame.InverseTransformVectorNoScale(Car.GetActorForwardVector());
    Pose.Right = Frame.InverseTransformVectorNoScale(Car.GetActorRightVector());
    Pose.FrontImpulse = Direction.Dot(Car.GetActorForwardVector());
    Pose.SideImpulse = Direction.Dot(Car.GetActorRightVector());
    Pawn.SetActorEnableCollision(false);
    if (!bRight) Car.Park();
    Mesh->TickAnimation(0.f, false);
    Mesh->RefreshBoneTransforms();
    return true;
}
