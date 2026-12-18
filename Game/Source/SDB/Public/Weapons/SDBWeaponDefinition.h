#pragma once

#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "SDBWeaponDefinition.generated.h"

class UAnimSequence;
class USkeletalMesh;
class UStaticMesh;
class USoundWave;
class UMaterialInterface;
class UTexture2D;

UENUM(BlueprintType)
enum class ESDBWeaponType : uint8 { Pistol, Rifle, Shotgun };

/** Project-owned weapon configuration; animation assets are retargeted onto GASP. */
UCLASS(BlueprintType)
class SDB_API USDBWeaponDefinition : public UDataAsset
{
    GENERATED_BODY()
public:
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Weapon") ESDBWeaponType WeaponType = ESDBWeaponType::Pistol;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Weapon") FText DisplayName;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Weapon") bool bAutomatic = false;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Weapon", meta=(ClampMin="0.03")) float FireInterval = 0.25f;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Weapon", meta=(ClampMin="0")) float Damage = 25.f;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Weapon", meta=(ClampMin="100")) float Range = 15000.f;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Weapon", meta=(ClampMin="0", ClampMax="15")) float SpreadDegrees = 0.4f;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Weapon|Accuracy", meta=(ClampMin="0", ClampMax="1"))
    float AimSpreadMultiplier = .45f;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Weapon|Accuracy", meta=(ClampMin="1", ClampMax="4"))
    float MovingSpreadMultiplier = 1.65f;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Weapon|Accuracy", meta=(ClampMin="0", ClampMax="3"))
    float SpreadBloomPerShot = .4f;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Weapon|Accuracy", meta=(ClampMin="0.01", ClampMax="2"))
    float SpreadRecoverySeconds = .22f;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Weapon", meta=(ClampMin="1", ClampMax="32")) int32 Pellets = 1;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Weapon", meta=(ClampMin="1")) int32 MagazineSize = 12;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Weapon", meta=(ClampMin="0")) int32 StartingReserve = 72;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Weapon") float RecoilPitch = 0.3f;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Animation") TObjectPtr<UAnimSequence> IdleAnimation;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Animation") TObjectPtr<UAnimSequence> AimAnimation;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Animation") TObjectPtr<UAnimSequence> MovingAnimation;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Animation") bool bRelaxedCarry = false;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Animation") TObjectPtr<UAnimSequence> EquipAnimation;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Animation") TObjectPtr<UAnimSequence> FireAnimation;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Animation") TObjectPtr<UAnimSequence> ReloadAnimation;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Visual") TObjectPtr<USkeletalMesh> WeaponMesh;
    // Police-only nonlethal loadout. Uses the two-hand stance, never the firearm damage path.
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Police") TObjectPtr<UStaticMesh> TaserModel;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Police") TObjectPtr<UMaterialInterface> WireMaterial;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Police") TObjectPtr<USoundWave> DischargeSound;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Visual") TObjectPtr<UTexture2D> HUDIcon;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Visual") FName HandBone = TEXT("hand_r");
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Visual") FTransform GripTransform = FTransform::Identity;
};
