#include "Vehicles/SDBVehicleBoardingAnimInstance.h"

#include "Animation/AnimSingleNodeInstanceProxy.h"
#include "BonePose.h"
#include "TwoBoneIK.h"
#include "Vehicles/SDBVehiclePose.h"

namespace
{
// The captured GASP pose and the boarding clip use the same car-side component frame.
struct FSDBVehicleBoardingAnimProxy : FAnimSingleNodeInstanceProxy
{
    using FAnimSingleNodeInstanceProxy::FAnimSingleNodeInstanceProxy;

    TArray<FTransform> SourceBones;
    FTransform SourcePelvis = FTransform::Identity;
    int32 PelvisBoneIndex = INDEX_NONE;
    float BlendClipSeconds = 0.0f;

    virtual bool Evaluate(FPoseContext& Output) override
    {
        if (!FAnimSingleNodeInstanceProxy::Evaluate(Output)) return false;
        if (!SourceBones.IsEmpty() && GetCurrentTime() < BlendClipSeconds)
        {
            const float Alpha = FMath::SmoothStep(0.0f, BlendClipSeconds, GetCurrentTime());
            SDBVehiclePose::BlendFromSnapshot(Output.Pose, SourceBones, PelvisBoneIndex, SourcePelvis, Alpha);
        }
        // Retargeted crouches can fold a knee inwards when a foot plants
        // outside the door. Solve in the leg plane, preserving both foot anchors.
        FCSPose<FCompactPose> Pose;
        Pose.InitPose(Output.Pose);
        const auto& Bones = Output.Pose.GetBoneContainer();
        auto Find = [&](FName Name)
        {
            FBoneReference Bone(Name);
            Bone.Initialize(Bones);
            return Bone.GetCompactPoseIndex(Bones);
        };
        const auto Left=Find(TEXT("thigh_l")), Right=Find(TEXT("thigh_r"));
        if (!Left.IsValid() || !Right.IsValid()) return true;
        const FVector Across = (Pose.GetComponentSpaceTransform(Right).GetLocation() -
            Pose.GetComponentSpaceTransform(Left).GetLocation()).GetSafeNormal2D();
        const FVector Forward = FVector::CrossProduct(Across,FVector::UpVector);
        TArray<FBoneTransform,TInlineAllocator<6>> Legs;
        for (int Side=0;Side<2;++Side)
        {
            const auto T=Side ? Right : Left;
            const auto K=Find(Side ? TEXT("calf_r") : TEXT("calf_l"));
            const auto F=Find(Side ? TEXT("foot_r") : TEXT("foot_l"));
            const auto B=Find(Side ? TEXT("ball_r") : TEXT("ball_l"));
            if (!K.IsValid() || !F.IsValid() || !B.IsValid()) continue;
            auto Thigh=Pose.GetComponentSpaceTransform(T);
            auto Calf=Pose.GetComponentSpaceTransform(K);
            auto Foot=Pose.GetComponentSpaceTransform(F);
            const FVector Start=Thigh.GetLocation();
            const FVector End=Foot.GetLocation();
            const FVector Axis=(End-Start).GetSafeNormal();
            const FVector Toe=(Pose.GetComponentSpaceTransform(B).GetLocation()-End).GetSafeNormal2D();
            const FVector Out=Across*(Side ? 1. : -1.);
            const FVector Bend=FVector::VectorPlaneProject(Calf.GetLocation()-Start,Axis);
            const FVector Desired=FVector::VectorPlaneProject(Toe*.68+Forward*.32+Out*.22+FVector::UpVector*.25,Axis);
            const double Weight=FMath::SmoothStep(3.,13.,Bend.Size()) *
                (1.-FMath::SmoothStep(.25,.92,Bend.GetSafeNormal().Dot(Desired.GetSafeNormal())));
            if (Weight < .001 || Desired.IsNearlyZero()) continue;
            const FVector Pole=Start+FMath::Lerp(Bend.GetSafeNormal(),Desired.GetSafeNormal(),Weight*.82)*70.;
            AnimationCore::SolveTwoBoneIK(Thigh,Calf,Foot,Pole,End,false,1.,1.);
            Legs.Emplace(T,Thigh); Legs.Emplace(K,Calf); Legs.Emplace(F,Foot);
        }
        if (!Legs.IsEmpty())
        {
            Legs.Sort([](const FBoneTransform& A,const FBoneTransform& B){return A.BoneIndex<B.BoneIndex;});
            Pose.SafeSetCSBoneTransforms(Legs);
            FCSPose<FCompactPose>::ConvertComponentPosesToLocalPoses(MoveTemp(Pose),Output.Pose);
            Output.Pose.NormalizeRotations();
        }
        return true;
    }
};
}

FAnimInstanceProxy* USDBVehicleBoardingAnimInstance::CreateAnimInstanceProxy()
{
    return new FSDBVehicleBoardingAnimProxy(this);
}

void USDBVehicleBoardingAnimInstance::Start(UAnimationAsset& Animation, TArray<FTransform>&& SourceBones,
                                            int32 PelvisBoneIndex, const FTransform& SourcePelvis,
                                            float BlendSeconds, float PlayRate)
{
    SetAnimationAsset(&Animation, false, PlayRate);
    auto& Proxy = GetProxyOnGameThread<FSDBVehicleBoardingAnimProxy>();
    Proxy.SourceBones = MoveTemp(SourceBones);
    Proxy.SourcePelvis = SourcePelvis;
    Proxy.PelvisBoneIndex = PelvisBoneIndex;
    Proxy.BlendClipSeconds = BlendSeconds * PlayRate;
    PlayAnim(false, PlayRate);
}
