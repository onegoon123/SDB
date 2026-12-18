#pragma once

#include "CoreMinimal.h"
#include "Animation/AnimInstance.h"
#include "SDBAppearanceAnimInstance.generated.h"

/** Retain the appearance AnimGraph and match its wrists to the driving pawn. */
UCLASS(Transient, Blueprintable)
class SDB_API USDBAppearanceAnimInstance : public UAnimInstance
{
    GENERATED_BODY()

protected:
    virtual void NativeInitializeAnimation() override;
    virtual void NativeBeginPlay() override;
    virtual void NativeUninitializeAnimation() override;
    virtual FAnimInstanceProxy* CreateAnimInstanceProxy() override;
    virtual void DestroyAnimInstanceProxy(FAnimInstanceProxy* InProxy) override;

private:
    void RefreshSource();
    TWeakObjectPtr<USkeletalMeshComponent> Driver;
};
