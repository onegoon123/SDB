#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "SDBWeaponActor.generated.h"

class USDBWeaponDefinition;
class USceneComponent;
class USkeletalMeshComponent;
class UStaticMeshComponent;
class UPointLightComponent;
enum class ESDBWeaponType : uint8;

UCLASS()
class SDB_API ASDBWeaponActor : public AActor
{
    GENERATED_BODY()
public:
    ASDBWeaponActor();
    void Configure(const USDBWeaponDefinition* Definition);
    FVector GetGripOffset() const { return GripOffset; }
    void Drop(const FVector& InheritedVelocity, bool bLootable);
    FVector GetMuzzleLocation() const;
    void Flash();
    void Discharge(const USDBWeaponDefinition& Definition, USkeletalMeshComponent& Target);
private:
    UPROPERTY() TObjectPtr<USceneComponent> Root;
    UPROPERTY() TObjectPtr<USkeletalMeshComponent> Mesh;
    UPROPERTY() TObjectPtr<UStaticMeshComponent> Body;
    UPROPERTY() TObjectPtr<UStaticMeshComponent> Barrel;
    UPROPERTY() TObjectPtr<UStaticMeshComponent> Grip;
    UPROPERTY() TObjectPtr<USceneComponent> Muzzle;
    UPROPERTY() TObjectPtr<UPointLightComponent> MuzzleLight;
    ESDBWeaponType WeaponType{};
    FVector GripOffset = FVector::ZeroVector;
    void CheckPickup();
    FTimerHandle PickupTimer;
    FTimerHandle FlashTimer;
    UPROPERTY(Transient) TArray<TObjectPtr<UStaticMeshComponent>> Wires;
    TWeakObjectPtr<USkeletalMeshComponent> ShockTarget;
    double PulseStart = 0.;
    void UpdateWires();
};
