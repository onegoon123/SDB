#pragma once

#include "BonePose.h"
#include "Weapons/SDBWeaponComponent.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/Controller.h"
#include "Engine/World.h"

// The KH mesh has shorter palms than the GASP driver. Fit the visible hands in
// prop space after retargeting, without moving the attachment or the camera.
struct FSDBAppearanceGrip
{
    struct FDigit
    {
        FCompactPoseBoneIndex Bones[3];

        void Cache(const FBoneContainer& Container, const TCHAR* Finger, TCHAR Side)
        {
            for (int32 I = 0; I < 3; ++I)
            {
                const FName Name(*FString::Printf(TEXT("%s_0%d_%c"), Finger, I + 1, Side));
                FBoneReference Ref(Name);
                Ref.Initialize(Container);
                Bones[I] = Ref.GetCompactPoseIndex(Container);
            }
        }

        // Aim each phalanx along its fitted tangent. Keep the retargeted twist,
        // joint pivots and lengths, including the mesh's own metacarpal spread.
        void Curl(FCompactPose& Pose, FCSPose<FCompactPose>& Base, const FQuat& Frame, float Weight,
                  FVector First, FVector Second, FVector Tip) const
        {
            if (!Bones[0].IsValid() || !Bones[1].IsValid() || !Bones[2].IsValid()) return;
            const FVector Tangents[] = {First, Second, Tip};
            FQuat Parent = Base.GetComponentSpaceTransform(Pose.GetParentBoneIndex(Bones[0])).GetRotation();
            for (int32 I = 0; I < 3; ++I)
            {
                FTransform& Local = Pose[Bones[I]];
                const FVector Axis = Pose[Bones[FMath::Min(I + 1, 2)]].GetTranslation().GetSafeNormal();
                const FVector Desired = Parent.UnrotateVector(Frame.RotateVector(Tangents[I].GetSafeNormal()));
                const FQuat Rotation = Local.GetRotation();
                const FQuat Fit = FQuat::FindBetweenNormals(Rotation.RotateVector(Axis), Desired) * Rotation;
                Local.SetRotation(FQuat::Slerp(Rotation, Fit, Weight));
                Parent = Parent * Fit;
            }
        }
    };

    enum { Thumb, Index, Middle, Ring, Pinky, DigitCount };
    FDigit Left[DigitCount], Right[DigitCount];
    FTransform Frame = FTransform::Identity;
    float Grip = 0.f, Support = 0.f, Contact = 0.f, Flex = 0.f, Aim = 0.f;
    uint16 BoneSerial = 0;
    ESDBWeaponType Type = ESDBWeaponType::Pistol;

    void Cache(const FBoneContainer& Bones)
    {
        if (BoneSerial && BoneSerial == Bones.GetSerialNumber()) return;
        BoneSerial = Bones.GetSerialNumber();
        const TCHAR* Names[] = {TEXT("thumb"), TEXT("index"), TEXT("middle"), TEXT("ring"), TEXT("pinky")};
        for (int32 I = 0; I < DigitCount; ++I)
        {
            Left[I].Cache(Bones, Names[I], 'l');
            Right[I].Cache(Bones, Names[I], 'r');
        }
    }

    void FitPalm(const FTransform& Attachment, FTransform& RightWrist)
    {
        Frame = Attachment * RightWrist;
        const bool Pistol = Type == ESDBWeaponType::Pistol;
        const bool Shotgun = Type == ESDBWeaponType::Shotgun;
        // Offsets in model centimetres. Roll the palm around the grip so the
        // little finger sits on the same side as the index knuckle.
        const FVector Shift = Pistol ? FVector(1.8, 1.2, -2.5) :
            Shotgun ? FVector(-.75, 2.8, 1.05) : FVector(.45, 1.8, -3.2);
        const FQuat Roll(Frame.GetUnitAxis(EAxis::X), FMath::DegreesToRadians(Grip * (Shotgun ? 13. : 26.)));
        RightWrist.AddToTranslation(Frame.TransformVector(Shift * Grip));
        RightWrist.SetRotation(Roll * RightWrist.GetRotation());
    }

    void Update(const APawn* Pawn, FTransform& LeftWrist, FTransform& RightWrist, float Dt)
    {
        const auto* Controller = Pawn ? Pawn->GetController() : nullptr;
        const auto* Combat = Controller ? Controller->FindComponentByClass<USDBWeaponComponent>() : nullptr;
        Grip = Combat && Combat->IsBoundToPawn(Pawn) ? Combat->GetHandGripWeight() : 0.f;
        if (Grip <= ZERO_ANIMWEIGHT_THRESH)
        {
            Support = Aim = 0.f;
            return;
        }

        const auto* Definition = Combat->GetDefinition();
        Type = Definition->WeaponType;
        FitPalm(Definition->GripTransform, RightWrist);
        const bool Pistol = Type == ESDBWeaponType::Pistol;
        const bool Shotgun = Type == ESDBWeaponType::Shotgun;
        const float Age = Pawn->GetWorld()->GetTimeSeconds() - Combat->LastShotTime;
        Aim = FMath::FInterpConstantTo(Aim, Combat->WeaponState == ESDBWeaponState::Ready &&
            Combat->ShouldUseAimPose() ? 1.f : 0.f, Dt, 6.f);
        Flex = FMath::SmoothStep(0.f, .03f, Age) * (1.f - FMath::SmoothStep(.075f, .18f, Age));

        // The support hand can leave for reloads, seating and draw/stow clips.
        // Fade with proximity during aim entry and return, never pull a free
        // hand across the body to meet a distant prop.
        const FVector Anchor = Pistol ? FVector(2.6, -7.45, -4.45) :
            Shotgun ? FVector(26.8, -9.1, 1.45) : FVector(27.4, -9.7, 4.45);
        const FVector Local = Frame.InverseTransformPosition(LeftWrist.GetLocation());
        const bool TwoHands = Combat->WeaponState == ESDBWeaponState::Ready &&
            (!Combat->IsDrivingWeaponMode() || Type == ESDBWeaponType::Rifle);
        const float Distance = FVector::Distance(Anchor, Local);
        const float Target = TwoHands ? 1.f - FMath::SmoothStep(9.f, 16.f, Distance) : 0.f;
        Support = FMath::FInterpConstantTo(Support, Target, Dt, 9.f);
        Contact = Support * Grip * (1.f - FMath::SmoothStep(12.f, 21.f, Distance));
        const FQuat Orientation = Pistol ? FQuat(-.934, -.287, .145, .156) : FQuat(.765, .367, -.463, -.258);
        LeftWrist.SetLocation(FMath::Lerp(LeftWrist.GetLocation(), Frame.TransformPosition(Anchor), Contact));
        LeftWrist.SetRotation(FQuat::Slerp(LeftWrist.GetRotation(), Frame.GetRotation() * Orientation.GetNormalized(), Contact));
    }

    void Apply(FCompactPose& Pose) const
    {
        if (Grip <= ZERO_ANIMWEIGHT_THRESH) return;
        FCSPose<FCompactPose> Base;
        Base.InitPose(Pose);
        const FQuat Q = Frame.GetRotation();
        const bool Pistol = Type == ESDBWeaponType::Pistol;
        const bool Shotgun = Type == ESDBWeaponType::Shotgun;
        Right[Thumb].Curl(Pose, Base, Q, Grip, {3,-2.5,1.4}, {3,-.35,.2}, {2,.55,-.35});
        const double Bend = Aim * .85 + Flex * .55;
        const double Lift = Shotgun ? -.9 : Pistol ? .55 : .85;
        Right[Index].Curl(Pose, Base, Q, Grip, {4, Shotgun ? -.35 : .75, Lift - Aim * (Shotgun ? 1.95 : .5)},
                          {2, -.14 - Bend, -.35 - Aim * .25}, {1 - Bend, -.3 - Bend, -.2});
        if (Shotgun)
        {
            Right[Middle].Curl(Pose, Base, Q, Grip, {1.6,-3,-1}, {-.3,-2.4,.7}, {-1,-1,2});
            Right[Ring].Curl(Pose, Base, Q, Grip, {1,-3,-.3}, {-.2,-2,1.6}, {-.4,.2,2});
            Right[Pinky].Curl(Pose, Base, Q, Grip, {.3,-3,.3}, {-.2,-1.5,1.9}, {-.4,.1,2});
        }
        else
        {
            const double Drop = Pistol ? 1.25 : 1.8;
            Right[Middle].Curl(Pose, Base, Q, Grip, {3.4,-1.85,-Drop}, {-.4,-3,-.1}, {-2,-1,.1});
            Right[Ring].Curl(Pose, Base, Q, Grip, {3.2,-1.75,-Drop * .65}, {-.2,-3,.1}, {-2,-.8,.15});
            Right[Pinky].Curl(Pose, Base, Q, Grip, {2.6,-1.5,-Drop * .4}, {.6,-2,.1}, {-1.3,-2,.2});
        }
        const float W = Contact;
        if (W <= ZERO_ANIMWEIGHT_THRESH) return;
        if (Pistol)
        {
            Left[Thumb].Curl(Pose, Base, Q, W, {4,1.5,2.4}, {2,1,.7}, {2,.2,.2});
            for (int32 I = Index; I < DigitCount; ++I)
                Left[I].Curl(Pose, Base, Q, W, {3,2.7,-.35}, {-.2,3,.1}, {-1.7,1.5,.3});
        }
        else
        {
            Left[Thumb].Curl(Pose, Base, Q, W, {3,3,.55}, {2,2,.25}, {1, Shotgun ? .35 : .9,-.45});
            Left[Index].Curl(Pose, Base, Q, W, {-.2,3,-3.2}, {0,2,.25}, {0,1,2});
            for (int32 I = Middle; I < DigitCount; ++I)
                Left[I].Curl(Pose, Base, Q, W, {-.2,4,-1.3}, {-.2,2,.8}, {0,.45,2});
        }
    }
};
