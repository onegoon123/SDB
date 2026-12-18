#include "World/SDBCitizenGesture.h"
#include "Animation/AnimSingleNodeInstanceProxy.h"
#include "BonePose.h"
#include "World/SDBGestureIK.h"

namespace
{
struct FCitizenPose : FAnimSingleNodeInstanceProxy
{
    using FAnimSingleNodeInstanceProxy::FAnimSingleNodeInstanceProxy;
    bool Calling=false, Counter=false, Driving=false;
    float Progress=0, Duration=1;
    virtual void UpdateAnimationNode(const FAnimationUpdateContext& Context) override
    {
        Progress+=Context.GetDeltaTime();
        FAnimSingleNodeInstanceProxy::UpdateAnimationNode(Context);
    }
    virtual bool Evaluate(FPoseContext& Output) override
    {
        if (!FAnimSingleNodeInstanceProxy::Evaluate(Output)) return false;
        FCSPose<FCompactPose> Pose;
        Pose.InitPose(Output.Pose);
        const auto& Bones=Output.Pose.GetBoneContainer();
        auto Bone=[&](FName Name)
        {
            FBoneReference Ref(Name);
            Ref.Initialize(Bones);
            return Ref.GetCompactPoseIndex(Bones);
        };
        const auto Head=Bone(TEXT("head"));
        if (!Head.IsValid()) return true;
        const FVector Center=Pose.GetComponentSpaceTransform(Head).GetLocation();
        const float Weight=FMath::SmoothStep(0.f,.28f,FMath::Min(Progress,Duration-Progress));
        TArray<FBoneTransform,TInlineAllocator<6>> Parts;
        FVector Hub = FVector::ZeroVector;
        if (Driving)
        {
            auto Left = Bone(TEXT("hand_l")), Right = Bone(TEXT("hand_r"));
            if (!Left.IsValid() || !Right.IsValid()) return true;
            Hub = (Pose.GetComponentSpaceTransform(Left).GetLocation() + Pose.GetComponentSpaceTransform(Right).GetLocation())*.5;
        }
        for (int Side=Calling ? 1 : 0; Side<2; ++Side)
        {
            const auto U=Bone(Side ? TEXT("upperarm_r") : TEXT("upperarm_l"));
            const auto L=Bone(Side ? TEXT("lowerarm_r") : TEXT("lowerarm_l"));
            const auto H=Bone(Side ? TEXT("hand_r") : TEXT("hand_l"));
            if (!U.IsValid() || !L.IsValid() || !H.IsValid()) continue;
            auto Upper=Pose.GetComponentSpaceTransform(U);
            auto Lower=Pose.GetComponentSpaceTransform(L);
            auto Hand=Pose.GetComponentSpaceTransform(H);
            // The body faces local +Y. Its right shoulder lies on -X.
            const double Sign=Side ? -1. : 1.;
            if (Driving)
            {
                // Keep the authored steering-wheel grip and wrist orientation.
                const FVector Goal=Hub+FVector(Sign*16.,-1.,-6.);
                AnimationCore::SolveTwoBoneIK(Upper,Lower,Hand,Center+FVector(Sign*37.,6.,-66.),Goal,false,1.,1.);
            }
            else
            {
                if (Weight<=0.f) continue;
                const FVector Shoulder=Upper.GetLocation();
                const double Spread=FMath::Abs(Shoulder.X-Center.X);
                const double Push=Counter && Side ? FMath::SmoothStep(.29,.48,double(Progress)) *
                    (1.-FMath::SmoothStep(.48,.71,double(Progress))) : 0.;
                // The left hand stays near the cheek during a right-handed push.
                const FVector Goal=Center+(Calling ? FVector(Sign*15.,6.,0.) :
                    Counter ? FVector(Sign*15.,25.+37.*Push,-8.-6.*Push) :
                    FVector(Sign*(Spread+12.),19.+Side*2.,6.-Side*3.));
                // A near-ear target needs a forward bend pole to keep the elbow clear of the torso.
                const FVector Pole=Calling ? FVector(Sign*.27,1.,-1.) : FVector(Sign*(Counter ? .28 : .25),.08,-1.);
                const SDBGesture::FArmMotion Motion(Shoulder,Lower.GetLocation(),Hand.GetLocation(),Goal,Pole,Weight);
                Upper.SetRotation(Motion.Upper*Upper.GetRotation());
                Lower.SetLocation(Motion.Elbow);
                Lower.SetRotation(Motion.Lower*Lower.GetRotation());
                Hand.SetLocation(Motion.Wrist);
                Hand.SetRotation(Motion.Lower*Hand.GetRotation());
            }
            Parts.Emplace(U,Upper);
            Parts.Emplace(L,Lower);
            Parts.Emplace(H,Hand);
        }
        if (Parts.IsEmpty()) return true;
        Parts.Sort([](const FBoneTransform& A,const FBoneTransform& B){ return A.BoneIndex<B.BoneIndex; });
        Pose.SafeSetCSBoneTransforms(Parts);
        FCSPose<FCompactPose>::ConvertComponentPosesToLocalPoses(MoveTemp(Pose),Output.Pose);
        Output.Pose.NormalizeRotations();
        return true;
    }
};
}

FAnimInstanceProxy* USDBCitizenGesture::CreateAnimInstanceProxy() { return new FCitizenPose(this); }

void USDBCitizenGesture::Start(UAnimationAsset& Base,bool Calling,bool Counter,float Duration)
{
    SetAnimationAsset(&Base,true,1.f);
    auto& Pose=GetProxyOnGameThread<FCitizenPose>();
    Pose.Driving=false;
    Pose.Calling=Calling;
    Pose.Counter=Counter;
    Pose.Duration=Duration;
    Pose.Progress=0.f;
    PlayAnim(true,1.f);
}

void USDBCitizenGesture::Drive(UAnimationAsset& Clip)
{
    SetAnimationAsset(&Clip,true,1.f);
    auto& Pose = GetProxyOnGameThread<FCitizenPose>();
    Pose.Driving = true;
    Pose.Calling = Pose.Counter = false;
    PlayAnim(true,1.f);
}
