#include "Player/SDBAppearanceAnimInstance.h"

#include "Animation/AnimInstanceProxy.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/ChildActorComponent.h"
#include "Weapons/SDBWeaponActor.h"
#include "TwoBoneIK.h"
#include "Player/SDBAppearanceGrip.h"

namespace
{
USkeletalMeshComponent* FindDriver(const USkeletalMeshComponent* Body)
{
    USceneComponent* Parent = Body ? Body->GetAttachParent() : nullptr;
    while (Parent && !Parent->IsA<USkeletalMeshComponent>()) Parent = Parent->GetAttachParent();
    return Cast<USkeletalMeshComponent>(Parent);
}

struct FAppearanceArm
{
    FName Upper, Lower, Wrist;
    FVector Elbow = FVector::ZeroVector;
    FTransform Goal = FTransform::Identity;
    bool bActive = false;

    void Snapshot(const USkeletalMeshComponent* Source, const FTransform& ToBody)
    {
        bActive = Source && Source->GetBoneIndex(Wrist) != INDEX_NONE && Source->GetBoneIndex(Lower) != INDEX_NONE;
        if (bActive)
        {
            Goal = Source->GetSocketTransform(Wrist, RTS_Component) * ToBody;
            Elbow = ToBody.TransformPosition(Source->GetSocketTransform(Lower, RTS_Component).GetLocation());
        }
    }

    void Match(FCompactPose& Pose, FCSPose<FCompactPose>& ComponentPose) const
    {
        if (!bActive) return;
        const FBoneContainer& Bones = Pose.GetBoneContainer();
        auto Find = [&Bones](FName Name)
        {
            return Bones.MakeCompactPoseIndex(FMeshPoseBoneIndex(Bones.GetPoseBoneIndexForBoneName(Name)));
        };
        const auto A = Find(Upper), B = Find(Lower), C = Find(Wrist);
        if (!A.IsValid() || !B.IsValid() || !C.IsValid() ||
            Bones.GetParentBoneIndex(C) != B || Bones.GetParentBoneIndex(B) != A) return;

        FTransform Shoulder = ComponentPose.GetComponentSpaceTransform(A);
        FTransform Forearm = ComponentPose.GetComponentSpaceTransform(B);
        FTransform Hand = ComponentPose.GetComponentSpaceTransform(C);
        // Preserve the target's bone lengths except at the very end of reach.
        AnimationCore::SolveTwoBoneIK(Shoulder, Forearm, Hand, Elbow, Goal.GetLocation(), true, 0.97, 1.04);
        Hand.SetRotation(Goal.GetRotation());
        Pose[A] = Shoulder.GetRelativeTransform(ComponentPose.GetComponentSpaceTransform(Bones.GetParentBoneIndex(A)));
        Pose[B] = Forearm.GetRelativeTransform(Shoulder);
        Pose[C] = Hand.GetRelativeTransform(Forearm);
    }
};

struct FAppearanceProxy final : FAnimInstanceProxy
{
    using FAnimInstanceProxy::FAnimInstanceProxy;
    FSDBAppearanceGrip Grip;
    virtual void CacheBones() override
    {
        FAnimInstanceProxy::CacheBones();
        Grip.Cache(GetRequiredBones());
    }
    FAppearanceArm Arms[2] = {
        {TEXT("upperarm_l"), TEXT("lowerarm_l"), TEXT("hand_l")},
        {TEXT("upperarm_r"), TEXT("lowerarm_r"), TEXT("hand_r")}
    };

    virtual void PreUpdate(UAnimInstance* Instance, float DeltaSeconds) override
    {
        FAnimInstanceProxy::PreUpdate(Instance, DeltaSeconds);
        const auto* Body = Instance->GetSkelMeshComponent();
        const auto* Source = FindDriver(Body);
        const FTransform ToBody = Source ? Source->GetComponentTransform().GetRelativeTransform(Body->GetComponentTransform())
                                         : FTransform::Identity;
        for (auto& Arm : Arms) Arm.Snapshot(Source, ToBody);
        Grip.Update(Arms[0].bActive && Arms[1].bActive ? Cast<APawn>(Source->GetOwner()) : nullptr,
                    Arms[0].Goal, Arms[1].Goal, DeltaSeconds);
        if (Arms[1].bActive && Source->GetOwner() && !Source->GetOwner()->IsA<APawn>())
        {
            for (const USceneComponent* Child : Source->GetAttachChildren())
            {
                const auto* Mount = Cast<UChildActorComponent>(Child);
                if (!Mount || Mount->GetChildActorClass() != ASDBWeaponActor::StaticClass()) continue;
                Grip.Type = ESDBWeaponType::Pistol;
                Grip.Grip = 1.f;
                Grip.Contact = Grip.Flex = 0.f;
                Grip.FitPalm(Mount->GetRelativeTransform(), Arms[1].Goal);
                break;
            }
        }
    }

    virtual bool Evaluate_WithRoot(FPoseContext& Output, FAnimNode_Base* Node) override
    {
        if (!Node || (!Arms[0].bActive && !Arms[1].bActive)) return false;
        // Run the existing retarget graph exactly once. Worker threads use only the pose and snapshots.
        EvaluateAnimationNode_WithRoot(Output, Node);
        FCSPose<FCompactPose> ComponentPose;
        ComponentPose.InitPose(Output.Pose);
        for (const auto& Arm : Arms) Arm.Match(Output.Pose, ComponentPose);
        Grip.Apply(Output.Pose);
        return true;
    }
};
}

void USDBAppearanceAnimInstance::RefreshSource()
{
    auto* Body = GetSkelMeshComponent();
    auto* Source = FindDriver(Body);
    if (!Body || Source == Driver.Get()) return;
    if (Driver.IsValid()) Body->RemoveTickPrerequisiteComponent(Driver.Get());
    Driver = Source;
    // A child actor may finish attaching after the first animation initialization.
    if (Source) Body->AddTickPrerequisiteComponent(Source);
}

void USDBAppearanceAnimInstance::NativeInitializeAnimation()
{
    Super::NativeInitializeAnimation();
    RefreshSource();
}

void USDBAppearanceAnimInstance::NativeBeginPlay()
{
    Super::NativeBeginPlay();
    RefreshSource();
}

void USDBAppearanceAnimInstance::NativeUninitializeAnimation()
{
    if (Driver.IsValid() && GetSkelMeshComponent())
        GetSkelMeshComponent()->RemoveTickPrerequisiteComponent(Driver.Get());
    Driver.Reset();
    Super::NativeUninitializeAnimation();
}

FAnimInstanceProxy* USDBAppearanceAnimInstance::CreateAnimInstanceProxy()
{
    return new FAppearanceProxy(this);
}

void USDBAppearanceAnimInstance::DestroyAnimInstanceProxy(FAnimInstanceProxy* InProxy)
{
    delete static_cast<FAppearanceProxy*>(InProxy);
}
