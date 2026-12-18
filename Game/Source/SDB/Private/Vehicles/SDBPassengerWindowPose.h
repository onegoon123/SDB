#pragma once

#include "Animation/AnimInstanceProxy.h"
#include "BonePose.h"
#include "TwoBoneIK.h"

// Mesh-space adjustment over the live passenger seat and two-handed upper-body layer.
struct FSDBPassengerWindowPose
{
    FVector Window = FVector::ZeroVector;
    FVector Forward = FVector::ForwardVector;
    FVector Up = FVector::UpVector;
    float Progress = 0.f;
    float Turn = 0.f;

    void Update(float Dt, bool bAiming, const FVector& Center, const FVector& CarForward,
                const FVector& CarUp, const FVector& View)
    {
        Window = Center;
        Forward = CarForward;
        Up = CarUp;
        Progress = FMath::FInterpConstantTo(Progress, bAiming ? 1.f : 0.f, Dt, bAiming ? 2.4f : 3.f);
        if (bAiming)
        {
            const FVector Right = Up.Cross(Forward);
            const float Desired = FMath::Clamp(float(FMath::Atan2(View.Dot(Right), View.Dot(Forward))), 0.f, 2.8f);
            Turn = FMath::FInterpTo(Turn, Desired, Dt, 14.f);
        }
        else if (Progress == 0.f) Turn = 0.f;
    }

    void Apply(FPoseContext& Output, float CarryWeight) const
    {
        const FBoneContainer& Bones = Output.Pose.GetBoneContainer();
        const auto Bone = [&](FName Name)
        {
            FBoneReference Ref(Name);
            Ref.Initialize(Bones);
            return Ref.GetCompactPoseIndex(Bones);
        };
        const auto Pelvis = Bone(TEXT("pelvis"));
        const auto Waist = Bone(TEXT("spine_01"));
        const auto Chest = Bone(TEXT("spine_03"));
        const auto Head = Bone(TEXT("head"));
        if (!Pelvis.IsValid() || !Waist.IsValid() || !Chest.IsValid() || !Head.IsValid()) return;
        const FVector Right = Up.Cross(Forward);
        const float Lean = FMath::SmoothStep(0.f, 1.f, Progress);
        const float Raise = FMath::SmoothStep(.28f, 1.f, Progress);
        FCSPose<FCompactPose> Base;
        Base.InitPose(Output.Pose);
        FCSPose<FCompactPose> Pose;
        Pose.InitPose(Output.Pose);
        const auto Rotate = [&](FCompactPoseBoneIndex Index, const FQuat& Delta)
        {
            if (!Index.IsValid()) return;
            FTransform T = Pose.GetComponentSpaceTransform(Index);
            T.SetRotation((Delta * T.GetRotation()).GetNormalized());
            const FBoneTransform Change[] = {{Index, T}};
            Pose.SafeSetCSBoneTransforms(MakeArrayView(Change));
        };

        // Lower both arms together on the lap, then raise them through the opening.
        const float Rest = CarryWeight * (1.f - Raise);
        if (Rest > ZERO_ANIMWEIGHT_THRESH)
        {
            const FQuat Lower = FQuat(Up, .48 * Rest) * FQuat(Right, .56 * Rest);
            const auto L = Bone(TEXT("clavicle_l")), R = Bone(TEXT("clavicle_r"));
            if (L.IsValid() && R.IsValid())
            {
                // Rotate around a shared pivot to preserve the authored distance between hands.
                auto A = Pose.GetComponentSpaceTransform(L);
                auto B = Pose.GetComponentSpaceTransform(R);
                const FVector Pivot = (A.GetLocation() + B.GetLocation()) * .5;
                for (auto* Shoulder : {&A, &B})
                {
                    Shoulder->SetLocation(Pivot + Lower.RotateVector(Shoulder->GetLocation() - Pivot));
                    Shoulder->SetRotation((Lower * Shoulder->GetRotation()).GetNormalized());
                }
                TArray<FBoneTransform, TInlineAllocator<2>> Pair;
                Pair.Emplace(L, A);
                Pair.Emplace(R, B);
                if (L > R) Pair.Swap(0, 1);
                Pose.SafeSetCSBoneTransforms(Pair);
            }
        }
        if (Lean > ZERO_ANIMWEIGHT_THRESH)
        {
            // Bend at the waist first. Counter-roll the shoulders so the head stays upright.
            const FQuat Bend(Forward, -.83 * Lean);
            const FQuat Twist(Up, Turn * Lean * .32);
            Rotate(Waist, Bend * Twist);
            Rotate(Chest, FQuat(Up, Turn * Lean) * FQuat(Forward, -.32 * Lean) * (Bend * Twist).Inverse());
            // Counter the forward hunch of the standing clip once the shoulders clear the frame.
            const FVector Across = FQuat(Up, Turn * Lean).RotateVector(Right);
            Rotate(Bone(TEXT("neck_01")), FQuat(Across, -.26 * Raise));
            const FVector Position = Pose.GetComponentSpaceTransform(Head).GetLocation();
            const FVector ToWindow = Window - Position;
            // The sill and mirror sit further out than the middle of the sloping glass.
            const double Slide = FMath::Clamp(ToWindow.Dot(Right) + 17., 0., 25.);
            const double Lift = FMath::Clamp(ToWindow.Dot(Up) + 6., -3., 10.);
            const double Advance = FMath::Clamp(ToWindow.Dot(Forward), -6., 9.);
            auto Hip = Pose.GetComponentSpaceTransform(Pelvis);
            Hip.AddToTranslation((Right * Slide + Up * Lift + Forward * Advance) * Lean);
            const FBoneTransform Shift[] = {{Pelvis, Hip}};
            Pose.SafeSetCSBoneTransforms(MakeArrayView(Shift));

            // Slide on the cushion without sliding the feet along the floor.
            const auto Plant = [&](FName Thigh, FName Calf, FName Foot)
            {
                const auto A = Bone(Thigh), B = Bone(Calf), C = Bone(Foot);
                if (!A.IsValid() || !B.IsValid() || !C.IsValid()) return;
                auto Upper = Pose.GetComponentSpaceTransform(A);
                auto Lower = Pose.GetComponentSpaceTransform(B);
                auto End = Pose.GetComponentSpaceTransform(C);
                const auto Anchor = Base.GetComponentSpaceTransform(C);
                AnimationCore::SolveTwoBoneIK(Upper, Lower, End, Lower.GetLocation(), Anchor.GetLocation(), false, 1., 1.);
                End.SetRotation(Anchor.GetRotation());
                const FBoneTransform Leg[] = {{A, Upper}, {B, Lower}, {C, End}};
                Pose.SafeSetCSBoneTransforms(MakeArrayView(Leg));
            };
            Plant(TEXT("thigh_l"), TEXT("calf_l"), TEXT("foot_l"));
            Plant(TEXT("thigh_r"), TEXT("calf_r"), TEXT("foot_r"));
        }
        FCSPose<FCompactPose>::ConvertComponentPosesToLocalPoses(MoveTemp(Pose), Output.Pose);
        Output.Pose.NormalizeRotations();
    }
};
