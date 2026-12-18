#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "SDBVehicleDamageComponent.generated.h"

class ASDBDrivableVehicle;
class UNiagaraComponent;
class UNiagaraSystem;
class UMaterialInterface;
class UParticleSystem;
class UParticleSystemComponent;
class USkeletalMeshComponent;
class UStaticMesh;
class UStaticMeshComponent;

UENUM(BlueprintType)
enum class ESDBVehicleDamageRegion : uint8
{
    Front,
    Rear,
    DriverSide,
    PassengerSide,
    Count UMETA(Hidden)
};

USTRUCT(BlueprintType)
struct FSDBVehicleDamageVisual
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Damage")
    ESDBVehicleDamageRegion Region = ESDBVehicleDamageRegion::Front;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Damage")
    FName MeshComponent;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Damage")
    TObjectPtr<UStaticMesh> DentedMesh;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Damage")
    TObjectPtr<UStaticMesh> CrushedMesh;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Damage")
    TObjectPtr<UStaticMesh> WreckMesh;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Damage")
    TObjectPtr<UStaticMesh> TireHitMesh;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Damage")
    TArray<int32> ScorchMaterialSlots;
};

USTRUCT(BlueprintType)
struct FSDBVehicleWindowPane
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Damage")
    FName ParentComponent;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Damage")
    TObjectPtr<UStaticMesh> Mesh;
};

UCLASS(ClassGroup=(SDB), meta=(BlueprintSpawnableComponent))
class SDB_API USDBVehicleDamageComponent : public UActorComponent
{
    GENERATED_BODY()

public:
    UFUNCTION(BlueprintCallable, Category="Vehicle|Damage", meta=(WorldContext="WorldContextObject"))
    static FHitResult TraceWeapon(const UObject* WorldContextObject, FVector Start, FVector End,
                                  const AActor* IgnoredActor, const AActor* SecondIgnoredActor);
    bool UsesCustomWeaponImpact(UPrimitiveComponent* HitComponent) const;
    FBox SetPassengerWindowOpen(bool bOpen);
    void BreakWindowFromInside(const FVector& Start, const FVector& End);
    void GetWeaponDecalPanels(TArray<UStaticMeshComponent*>& OutPanels) const;

    UFUNCTION(BlueprintPure, Category="Vehicle|Damage")
    bool IsDriveDisabled() const { return bDriveDisabled; }
    bool IsUndamagedForTraffic() const
    {
        return TotalDamage == 0.f && LastCrashByActor.IsEmpty() && PuncturedWheels.IsEmpty() &&
            SeparatedWindowSources.IsEmpty() && !bDriveDisabled && !bEngineBurning && !bExploded && !bChainReceiver;
    }

    UFUNCTION(BlueprintPure, Category="Vehicle|Damage")
    bool IsEngineBurning() const { return bEngineBurning; }

    UFUNCTION(BlueprintPure, Category="Vehicle|Damage")
    bool HasExploded() const { return bExploded; }

    UFUNCTION(BlueprintPure, Category="Vehicle|Damage")
    float GetRegionDamage(ESDBVehicleDamageRegion Region) const;

    UFUNCTION(BlueprintPure, Category="Vehicle|Damage")
    float GetEngineShotDamageMultiplier() const { return ShotDamageMultiplier * 0.5f; }

    UFUNCTION(BlueprintPure, Category="Vehicle|Damage")
    double GetExplosionWorldTime() const { return ExplosionWorldTime; }

    UFUNCTION(BlueprintPure, Category="Vehicle|Damage")
    bool IsTirePunctured(int32 WheelIndex) const { return PuncturedWheels.Contains(WheelIndex); }

    void ConfigureChainReceiver(const USDBVehicleDamageComponent& Source);
    void ApplyPuncturedTireDrag();
    bool Repair();

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Vehicle|Damage")
    TArray<FSDBVehicleDamageVisual> Visuals;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Vehicle|Damage|Windows")
    TArray<FSDBVehicleWindowPane> WindowPanes;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Vehicle|Damage|Windows")
    TMap<FName, TObjectPtr<UStaticMesh>> WindowOccluders;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Vehicle|Damage|Windows")
    TSet<TObjectPtr<UMaterialInterface>> CombinedWindowMaterials;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Vehicle|Damage|Windows")
    TObjectPtr<UMaterialInterface> HiddenWindowMaterial;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Vehicle|Damage|Windows")
    TObjectPtr<UNiagaraSystem> WindowBreakEffect;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Vehicle|Damage")
    TObjectPtr<UNiagaraSystem> WarningEffect;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Vehicle|Damage")
    TObjectPtr<UParticleSystem> EngineFlameEffect;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Vehicle|Damage")
    TObjectPtr<UNiagaraSystem> ExplosionEffect;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Vehicle|Damage", meta=(ClampMin="0.1"))
    float ExplosionVisualScale = 1.0f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Vehicle|Damage")
    TObjectPtr<UNiagaraSystem> WreckEmberEffect;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Vehicle|Damage")
    TObjectPtr<UNiagaraSystem> WreckSmokeEffect;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Vehicle|Damage", meta=(ClampMin="0.0", Units="s"))
    float WreckEffectsDuration = 24.0f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Vehicle|Damage")
    TObjectPtr<UMaterialInterface> ScorchedPaint;

    UPROPERTY(EditAnywhere, Category="Vehicle|Damage", meta=(ClampMin="1"))
    float DisableDriveDamage = 100.0f;

    UPROPERTY(EditAnywhere, Category="Vehicle|Damage", meta=(ClampMin="0"))
    float MinimumCrashDeltaKmh = 8.0f;

    UPROPERTY(EditAnywhere, Category="Vehicle|Damage", meta=(ClampMin="0"))
    float CrashDamagePerKmh = 1.7f;

    UPROPERTY(EditAnywhere, Category="Vehicle|Damage", meta=(ClampMin="0"))
    float ShotDamageMultiplier = 0.25f;

    // Short fuses cap the smoke stage so there is still time for visible fire.
    UPROPERTY(EditAnywhere, Category="Vehicle|Damage", meta=(ClampMin="0.05", Units="s"))
    float EngineSmokeDuration = 2.0f;

    // Total fuse time from drive failure to detonation, including the smoke stage.
    UPROPERTY(EditAnywhere, Category="Vehicle|Damage", meta=(ClampMin="0.1", Units="s"))
    float ExplosionDelay = 6.0f;

    UPROPERTY(EditAnywhere, Category="Vehicle|Damage", meta=(ClampMin="1", Units="cm"))
    float BlastRadius = 850.0f;

    UPROPERTY(EditAnywhere, Category="Vehicle|Damage", meta=(ClampMin="0"))
    float BlastDamage = 145.0f;

    UPROPERTY(EditAnywhere, Category="Vehicle|Damage", meta=(ClampMin="0", Units="cm"))
    float VehicleChainRadius = 780.0f;

    UPROPERTY(EditAnywhere, Category="Vehicle|Damage", meta=(ClampMin="0"))
    float VehicleBlastDamage = 215.0f;

    UPROPERTY(EditAnywhere, Category="Vehicle|Damage", meta=(ClampMin="0"))
    float OccupantBlastDamage = 100.0f;

    UPROPERTY(EditAnywhere, Category="Vehicle|Damage")
    FVector EffectOffset = FVector(165.0, 0.0, 80.0);

protected:
    virtual void BeginPlay() override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
    UFUNCTION()
    void OnChassisHit(UPrimitiveComponent* Component, AActor* OtherActor, UPrimitiveComponent* OtherComponent,
                      FVector NormalImpulse, const FHitResult& Hit);

    UFUNCTION()
    void OnPointDamage(AActor* DamagedActor, float Damage, AController* Instigator, FVector HitLocation,
                       UPrimitiveComponent* HitComponent, FName BoneName, FVector ShotDirection,
                       const UDamageType* DamageType, AActor* Causer);

    void AddDamage(float Damage, const FVector& WorldImpact, float FuseDelay);
    void AddDriveDamage(float Damage, float FuseDelay);
    void AddTireHitComponents();
    void PunctureTire(const UStaticMeshComponent& HitMesh, const FSDBVehicleDamageVisual& Visual);
    void AddWindowPanes();
    void AddWindowOccluders();
    UStaticMeshComponent* NewQueryMesh(FName Name = NAME_None);
    UStaticMeshComponent* AddWindowQueryMesh(FName ParentName, UStaticMesh* Mesh, bool bBlockVisibility);
    void RefineWindowTrace(FHitResult& Hit, const FVector& Start, const FVector& End, FCollisionQueryParams& Query);
    void BreakWindow(UStaticMeshComponent& Pane, const FVector& Location, const FVector& ShotDirection);
    void MaskCombinedWindows(UStaticMeshComponent& Mesh);
    void ClearWindowMask(UStaticMeshComponent& Mesh);
    void RefreshVisual(ESDBVehicleDamageRegion Region);
    void ArmExplosion(float Delay);
    void IgniteEngine();
    void Explode();
    void ApplyWreckAppearance();
    void StartWreckEffects(USkeletalMeshComponent& Chassis);
    void StopWreckEffects();
    void ApplyBlastDamage(const FVector& Origin);

    TWeakObjectPtr<ASDBDrivableVehicle> Car;
    TMap<FName, TWeakObjectPtr<UStaticMeshComponent>> Meshes;
    UPROPERTY(Transient) TMap<FName, TObjectPtr<UStaticMesh>> OriginalPanels;
    FBox EngineShotBounds{ForceInit};
    TMap<TWeakObjectPtr<UStaticMeshComponent>, FName> TireHitComponents;
    TMap<TWeakObjectPtr<UStaticMeshComponent>, FName> WindowComponents;
    TArray<TWeakObjectPtr<UStaticMeshComponent>> WindowOccluderComponents;
    bool bLeanTrafficParts = false;
    bool bOccludersPending = false;
    TSet<FName> SeparatedWindowSources;
    bool bPassengerWindowOpen = false;
    TSet<int32> PuncturedWheels;
    TMap<TWeakObjectPtr<AActor>, double> LastCrashByActor;
    FTimerHandle EngineFireTimer;
    FTimerHandle ExplosionTimer;
    FTimerHandle WreckEffectsTimer;
    UPROPERTY(Transient) TObjectPtr<UNiagaraComponent> ActiveWarning;
    UPROPERTY(Transient) TObjectPtr<UParticleSystemComponent> ActiveEngineFire;
    UPROPERTY(Transient) TArray<TObjectPtr<UNiagaraComponent>> ActiveWreckEffects;
    float RegionDamage[static_cast<int32>(ESDBVehicleDamageRegion::Count)] = {};
    float TotalDamage = 0.0f;
    double ExplosionWorldTime = -1.0;
    bool bDriveDisabled = false;
    bool bEngineBurning = false;
    bool bExploded = false;
    bool bChainReceiver = false;
};
