#pragma once

#include "CoreMinimal.h"
#include "Math/RandomStream.h"
#include "Subsystems/WorldSubsystem.h"
#include "Weapons/SDBWeaponDefinition.h"
#include "SDBWeaponEffectsSubsystem.generated.h"

class UAudioComponent;
class UDecalComponent;
class UFXSystemAsset;
class UMaterialInstanceDynamic;
class UMaterialInterface;
class UNiagaraSystem;
class UParticleSystem;
class USceneComponent;
class USoundAttenuation;
class USoundBase;
class UStaticMesh;
class UStaticMeshComponent;
struct FHitResult;

USTRUCT()
struct FSDBReloadSound
{
    GENERATED_BODY()

    UPROPERTY() float Progress = 0.f;
    UPROPERTY() TObjectPtr<USoundBase> Sound;
};

USTRUCT()
struct FSDBWeaponSounds
{
    GENERATED_BODY()

    UPROPERTY() TArray<TObjectPtr<USoundBase>> Shots;
    UPROPERTY() TArray<FSDBReloadSound> Reload;
};

UCLASS()
class USDBWeaponEffectsSubsystem : public UTickableWorldSubsystem
{
    GENERATED_BODY()

public:
    USDBWeaponEffectsSubsystem();
    static void PrepareEffect(UFXSystemAsset* Effect);
    void PlayMuzzleFlash(USceneComponent& Muzzle, ESDBWeaponType WeaponType) const;
    DECLARE_MULTICAST_DELEGATE_OneParam(FGunshotNoise, const FVector&);
    FGunshotNoise OnGunshotNoise;
    void PlayGunshot(ESDBWeaponType WeaponType, const FVector& Location);
    void PlayDryFire(const FVector& Location) const;
    void EjectShotgunShell(const FTransform& Port, const FVector& HolderVelocity);
    UAudioComponent* PlayReloadSound(ESDBWeaponType WeaponType, const FVector& Location, float Progress, int32& NextSound) const;
    void PlayTracer(const FVector& Start, const FVector& End, bool bEnemyShot = false);
    void PlaySurfaceHit(const FHitResult& Hit, const FVector& Direction, bool bSpawnParticles);
    void PlayFleshHit(const FHitResult& Hit, const FVector& Direction) const;
    void ReprojectVehicleDecals(UStaticMeshComponent& Panel, const FVector& LocalCompressionDirection);

    void Tick(float DeltaTime) override;
    bool IsTickable() const override { return !Tracers.IsEmpty(); }
    TStatId GetStatId() const override;
    void OnWorldBeginPlay(UWorld& InWorld) override;
    void Deinitialize() override;

private:
    struct FTracer
    {
        TWeakObjectPtr<UStaticMeshComponent> Mesh;
        TWeakObjectPtr<UMaterialInstanceDynamic> Material;
        FVector Start;
        FVector Direction;
        double Distance = 0.0;
        double TravelSeconds = 0.0;
        bool bEnemyShot = false;
        double Age = 0.0;

        void UpdateVisual() const;
    };

    struct FBulletHole
    {
        TWeakObjectPtr<UDecalComponent> Decal;
        double LastImpactTime = 0.0;
        FVector PanelPoint = FVector::ZeroVector;
        FQuat PanelRotation = FQuat::Identity;
        FVector PanelShotDirection = FVector::ForwardVector;
    };

    int32 FindOffscreenBulletHole(double Now) const;
    void PlayMetalImpact(const FVector& Location);

    UPROPERTY() TMap<ESDBWeaponType, FSDBWeaponSounds> WeaponSounds;
    UPROPERTY() TArray<TObjectPtr<USoundBase>> MetalImpactSounds;
    UPROPERTY() TObjectPtr<USoundBase> DryFireSound;
    UPROPERTY() TObjectPtr<USoundAttenuation> GunshotAttenuation;
    UPROPERTY() TObjectPtr<USoundAttenuation> CloseSoundAttenuation;
    FRandomStream SoundRandom;
    double LastMetalImpactTime = -1.0;
    UPROPERTY() TObjectPtr<UNiagaraSystem> MuzzleFlash;
    UPROPERTY() TObjectPtr<UNiagaraSystem> ConcreteImpact;
    UPROPERTY() TObjectPtr<UNiagaraSystem> MetalImpact;
    UPROPERTY() TObjectPtr<UNiagaraSystem> WoodImpact;
    UPROPERTY() TObjectPtr<UNiagaraSystem> GlassImpact;
    UPROPERTY() TObjectPtr<UParticleSystem> FleshImpact;
    UPROPERTY() TObjectPtr<UMaterialInterface> BulletHole;
    UPROPERTY() TObjectPtr<UMaterialInterface> GlassHole;
    UPROPERTY() TObjectPtr<UMaterialInterface> TracerMaterial;
    UPROPERTY() TObjectPtr<UStaticMesh> TracerMesh;
    UPROPERTY() TObjectPtr<UStaticMesh> ShotgunShellMesh;
    UPROPERTY(Transient) TArray<TObjectPtr<UStaticMeshComponent>> TracerComponents;
    TArray<FTracer> Tracers;
    TArray<FBulletHole> BulletHoles;
};
