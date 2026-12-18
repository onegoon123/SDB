#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "Engine/TimerHandle.h"
#include "SDBHealthComponent.generated.h"

class ASDBWeaponActor;
class USDBWeaponComponent;
class USDBWeaponOverlayAnimInstance;
class USkeletalMeshComponent;
class UAnimInstance;
struct FBodyInstance;

DECLARE_MULTICAST_DELEGATE_OneParam(FSDBHealthChanged, float);

UCLASS(ClassGroup=(SDB), meta=(BlueprintSpawnableComponent))
class SDB_API USDBHealthComponent : public UActorComponent
{
    GENERATED_BODY()

public:
    static USDBHealthComponent* FindOrAdd(AActor& Owner);
    void ConfigureNpcHitDetection();
    void ConfigureHitReaction(TSubclassOf<USDBWeaponOverlayAnimInstance> OverlayClass);
    void SetWeaponSource(USDBWeaponComponent* Weapon);
    bool RetainHitReactionLayer(const USkeletalMeshComponent* Mesh);
    void RequestReactionLayer(float Seconds);
    void RefineBulletHit(FHitResult& Hit, const FVector& Direction) const;
    enum class EHitZone : uint8 { Torso, Head, RightArm, LeftArm, RightLeg, LeftLeg };
    EHitZone GetHitZone() const { return HitZone; }
    FVector GetBulletHitReaction() const;

    UFUNCTION(BlueprintPure, Category="Health") float GetBulletDamage(float BaseDamage, FName HitBone) const;
    UFUNCTION(BlueprintPure, Category="Health") float GetHealth() const { return Health; }
    UFUNCTION(BlueprintPure, Category="Health") float GetMaxHealth() const { return MaxHealth; }
    UFUNCTION(BlueprintPure, Category="Health") bool IsAlive() const { return Health > 0.0f; }
    UFUNCTION(BlueprintPure, Category="Health") bool IsSeatedDeath() const { return bSeatedDeath; }
    bool IsSeatReactionPlaying() const;
    void ReleaseSeatBody();
    FSDBHealthChanged OnHealthChanged;
    float GetArmor() const { return Armor; }
    static constexpr float MaxArmor = 75.f;
    bool RefillArmor();
    void ApplyPlayerVitals();
    bool RestoreHealth();

protected:
    void BeginPlay() override;
    void EndPlay(const EEndPlayReason::Type Reason) override;

private:
    UPROPERTY(EditDefaultsOnly, Category="Health", meta=(ClampMin="1")) float MaxHealth = 100.0f;
    float Health = 100.0f;
    float Armor = 0.f;
    FTimerHandle RegenerationTimer;
    double RegenerationStartTime = 0.0;
    float HealthAfterDamage = 0.0f;
    bool CanRegenerate() const;
    void UpdateRegeneration();

    bool bNpcHitZones = false;
    TWeakObjectPtr<USkeletalMeshComponent> HitReactionMesh;
    TWeakObjectPtr<USDBWeaponComponent> WeaponSource;
    void SettleBody();
    TWeakObjectPtr<USkeletalMeshComponent> SettlingMesh;
    FTimerHandle SettleTimer;
    int32 RestSamples = 0;
    TWeakObjectPtr<ASDBWeaponActor> DroppedWeapon;
    UPROPERTY(Transient) TSubclassOf<USDBWeaponOverlayAnimInstance> HitReactionOverlayClass;
    UPROPERTY(Transient) TSubclassOf<UAnimInstance> PreviousPostProcessClass;
    FTimerHandle HitReactionTimer;
    FTimerHandle DeathTimer;
    FTimerHandle CorpseCleanupTimer;
    bool bTemporaryHitReactionLayer = false;
    EHitZone HitZone = EHitZone::Torso;
    FVector PreviousHitReaction = FVector::ZeroVector;
    FVector HitImpulse = FVector::ZeroVector;
    double LastBulletHitTime = -100.0;
    struct FDeathPointHit
    {
        FVector Direction = FVector::ZeroVector;
        FName Bone = NAME_None;
        TOptional<FVector> ImpactPoint;
    };

    struct FDeathDrive
    {
        int32 ConstraintIndex;
        float Duration;
        float Strength;
        bool bSlerp;
    };

    TOptional<FDeathPointHit> DeathPointHit;
    FVector DeathVelocity = FVector::ZeroVector;
    FVector DeathFallbackDirection = FVector::ZeroVector;
    bool bSeatedDeath = false;
    double SeatReactionEnd = 0.;
    double DeathPresentationDeadline = 0.0;
    TWeakObjectPtr<USkeletalMeshComponent> DeathDriveMesh;
    TArray<FDeathDrive> DeathDrives;
    FTimerHandle DeathDriveTimer;
    double DeathDriveStartTime = 0.0;

    UFUNCTION()
    void HandleDamage(AActor* DamagedActor, float Amount, const UDamageType* Type, AController* Instigator, AActor* Causer);
    UFUNCTION()
    void HandlePointDamage(AActor* DamagedActor, float Amount, AController* Instigator, FVector HitLocation,
        UPrimitiveComponent* HitComponent, FName Bone, FVector ShotDirection, const UDamageType* Type, AActor* Causer);
    void EndHitReaction();
    void StartDeathRagdoll();
    void CleanupDistantCorpse();
    void StartDeathDrives(USkeletalMeshComponent& Mesh, const FBodyInstance* ImpactBody);
    void UpdateDeathDrives();
};
