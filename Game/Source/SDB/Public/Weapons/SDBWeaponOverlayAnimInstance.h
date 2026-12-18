#pragma once

#include "CoreMinimal.h"
#include "Animation/AnimInstance.h"
#include "SDBWeaponOverlayAnimInstance.generated.h"

/** Native post-process layer. Its input is the untouched output of the GASP AnimBP. */
UCLASS(Transient)
class SDB_API USDBWeaponOverlayAnimInstance : public UAnimInstance
{
    GENERATED_BODY()
public:
    USDBWeaponOverlayAnimInstance();
    UPROPERTY(Transient) TArray<TObjectPtr<UAnimSequence>> SeatedPistolClips;
    UPROPERTY(Transient) TObjectPtr<UAnimSequence> PistolCover;
    UFUNCTION(BlueprintPure, Category="Weapons|Animation") float GetCoverWeight() const;
    /** Dominant clip from the last evaluated seated upper-body pose. */
    UFUNCTION(BlueprintPure, Category="Weapons|Animation") FName GetSeatedPistolClip() const;
    /** Scripted passenger without a pawn/controller. Keep the live seat animation as the base. */
    void UpdateSeatedPassenger(const FTransform& Grip, const FTransform& Vehicle, const FVector& Window,
                               const FVector& Target, bool bAim, float ShotAge, float DeltaSeconds);
    static USkeletalMeshComponent* FindCharacterMesh(const AActor& Pawn);
    void StartVehicleExitBlend(TArray<FTransform>&& SourcePose, int32 PelvisBoneIndex,
                               const FTransform& SourcePelvis, float BlendSeconds);

    UFUNCTION(BlueprintPure, Category="Weapons|Animation") float GetUpperBodyWeight() const;
    UFUNCTION(BlueprintPure, Category="Weapons|Animation") float GetAimWeight() const;
    UFUNCTION(BlueprintPure, Category="Weapons|Animation") float GetMovingWeight() const;
    /** True only after the aiming posture has actually been evaluated. */
    UFUNCTION(BlueprintPure, Category="Weapons|Animation") bool IsFirePoseReady() const;
    UFUNCTION(BlueprintPure, Category="Weapons|Animation") bool IsArmsOnlyCarry() const;
    /** Maximum local pose difference from GASP on pelvis, spine, neck and head during carry. */
    UFUNCTION(BlueprintPure, Category="Weapons|Animation") float GetLocomotionTorsoError() const;
protected:
    virtual FAnimInstanceProxy* CreateAnimInstanceProxy() override;
    virtual void DestroyAnimInstanceProxy(FAnimInstanceProxy* InProxy) override;
};
