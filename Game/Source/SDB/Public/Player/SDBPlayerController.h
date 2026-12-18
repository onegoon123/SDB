#pragma once

#include "CoreMinimal.h"
#include "GameFramework/PlayerController.h"
#include "InputKeyEventArgs.h"
#include "UObject/WeakFieldPtr.h"
#include "SDBPlayerController.generated.h"

class USDBWeaponComponent;
class USDBFightComponent;
class USDBWeaponDefinition;
class USDBWeaponOverlayAnimInstance;
class USDBVehicleDriverComponent;
class USDBWantedComponent;
class USDBNavigationComponent;
class USDBMissionComponent;
class UCameraShakeBase;
class UInputAction;
class UInputMappingContext;
class USkeletalMeshComponent;
class FBoolProperty;
class FStructProperty;
class FSDBDualSenseRumble;
enum class ESDBWeaponType : uint8;

/** Native extension point for project gameplay, with GASP presentation above it. */
UCLASS(Blueprintable)
class SDB_API ASDBPlayerController : public APlayerController
{
    GENERATED_BODY()

public:
    ASDBPlayerController();
    UPROPERTY(Transient, BlueprintReadOnly, Category="Fight") TObjectPtr<USDBFightComponent> Fight;
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Weapons") TObjectPtr<USDBWeaponComponent> Weapons;
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Vehicle") TObjectPtr<USDBVehicleDriverComponent> VehicleDriver;
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Police") TObjectPtr<USDBWantedComponent> Wanted;
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Map") TObjectPtr<USDBNavigationComponent> CityMap;
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Mission") TObjectPtr<USDBMissionComponent> Mission;
    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Weapons") TArray<TObjectPtr<USDBWeaponDefinition>> WeaponDefinitions;
    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Weapons") TSubclassOf<USDBWeaponOverlayAnimInstance> WeaponOverlayClass;

    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category="Vehicle|Feedback")
    TSubclassOf<UCameraShakeBase> VehicleExplosionShake;

    void PlayVehicleExplosionFeedback(const FVector& Origin, float Radius);
    void PlayWeaponFireFeedback(ESDBWeaponType Type);
    bool IsUsingGamepad() const { return bUsingGamepad; }
    bool IsUsingDualSense() const;
    void StartRagdollCamera(USkeletalMeshComponent& Mesh);
    void StopRagdollCamera(const USkeletalMeshComponent& Mesh);
    bool IsFreeRoaming() const;
    void StrikeFeedback(float Damage, bool bGuarded);
    float StrikeKick() const;
    bool RadioEnabled() const { return bRadio; }
    double RadioChangedAt = -100.;
    int32 ArrestFine() const { return LastFine; }
    bool IsDefeated() const { return bDefeated; }
    bool CanUseOnFootActions() const;
    UFUNCTION(BlueprintPure, Category="Police") bool IsArrested() const { return bArrested; }
    void Arrest(bool bSubduedIn);
    bool WasSubdued() const { return bSubdued; }
    virtual bool InputKey(const FInputKeyEventArgs& Params) override;
    virtual void FlushPressedKeys() override;
    virtual void AddYawInput(float Value) override;
    virtual void AddPitchInput(float Value) override;
    void ApplyPreferences(int32 Mouse, int32 Stick, bool bInvert, bool bVibration, bool bMap);
    bool ShowsMinimap() const { return bShowMinimap; }

protected:
    virtual void BeginPlay() override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;
    virtual void OnPossess(APawn* InPawn) override;
    virtual void OnUnPossess() override;
    virtual void SetupInputComponent() override;
    virtual void ProcessPlayerInput(float DeltaTime, bool bGamePaused) override;
    virtual void PostProcessInput(float DeltaTime, bool bGamePaused) override;
    virtual void UpdateRotation(float DeltaTime) override;
    virtual void TickActor(float DeltaTime, ELevelTick TickType, FActorTickFunction& TickFunction) override;
private:
    void CloseSettings();
    TSharedPtr<class SWidget> SettingsMenu;
    float MouseSensitivity = 1.f;
    float StickSensitivity = 1.f;
    bool bInvertPitch = false;
    bool bShowMinimap = true;
    UPROPERTY(Transient) TObjectPtr<UInputMappingContext> GamepadContext;
    UPROPERTY() TObjectPtr<UInputAction> MoveAction;
    UPROPERTY(EditDefaultsOnly, Category="Movement", meta=(ClampMin="0.05", Units="s"))
    float SprintHoldSeconds = 0.25f;

    enum class EFootGait : uint8 { Walk, Jog, Sprint };
    EFootGait SelectedGait = EFootGait::Walk;
    double ShiftPressedAt = -1.0;
    TWeakFieldPtr<FStructProperty> GaitInputState;
    TWeakFieldPtr<FBoolProperty> WantsWalk;
    TWeakFieldPtr<FBoolProperty> WantsSprint;
    TWeakFieldPtr<FBoolProperty> WantsCrouch;
    void BindFootGait(APawn* ControlledPawn);
    void ApplyFootGait(EFootGait Gait, bool bAimWalk = false);
    void ResetFootGait();

    TArray<FInputKeyEventArgs> PendingJumpEvents;
    TArray<FKey, TInlineAllocator<2>> ConsumedJumpKeys;
    bool bMeleePressed = false;
    void ResetJumpInput();

    bool bUsingGamepad = false;
#if PLATFORM_WINDOWS
    struct FDualSenseRumbleDeleter
    {
        void operator()(FSDBDualSenseRumble* Rumble) const;
    };
    FInputDeviceId LastGamepadDevice = INPUTDEVICEID_NONE;
    TUniquePtr<FSDBDualSenseRumble, FDualSenseRumbleDeleter> DualSenseRumble;
#endif
    bool bDefeated = false;
    bool bArrested = false;
    bool bSubdued = false;
    bool bEnemyEncounterSpawned = false;
    float LastPlayerHealth = 0.0f;
    FDynamicForceFeedbackHandle WeaponFeedback = 0;
    FDynamicForceFeedbackHandle DamageFeedback = 0;
    FTimerHandle DefeatRestartTimer;
    void HandlePlayerHealthChanged(float Health);
    void BeginRestart();
    void ReturnToCity();
    TSharedPtr<struct FSDBCitySound> CitySound;
    double StrikeAt = -1.;
    float HitStrength = 0.f;
    bool bRadio = false;
    int32 LastFine = 0;
    double RestartAt = 0.;
    bool OpenPause(bool bShop);
    void ShowSettings();
    void ShowMenu(TSharedRef<SWidget> Menu);
    void AddGamepadMappings();
    void ApplyGamepadAimAssist(float DeltaTime);
    void Interact();
    void SelectPistol();
    void SelectRifle();
    void SelectShotgun();
    void FirePressed();
    void MouseFireReleased();
    void GamepadActionPressed();
    void GamepadActionReleased();
    void DodgePressed();
    void FireOnFootPressed();
    void FireDrivingPressed();
    void FireReleased();
    void ToggleWeapon();
    void CycleWeapon();
    void PreviousWeapon();
    void ReloadWeapon();
};
