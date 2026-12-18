#include "Player/SDBPlayerController.h"
#include "World/SDBStreetEvents.h"
#include "Player/SDBNavigationComponent.h"
#include "Player/SDBFreeRoam.h"
#include "Player/SDBCitySound.h"
#include "World/SDBHanbitStreamingSubsystem.h"
#include "WorldPartition/WorldPartitionSubsystem.h"
#include "Engine/World.h"
#include "Missions/SDBMissionComponent.h"
#include "AI/SDBEnemyComponent.h"
#include "AI/SDBCityAI.h"
#include "AI/SDBWantedComponent.h"
#include "Camera/CameraShakeBase.h"
#include "Camera/PlayerCameraManager.h"
#include "Combat/SDBHealthComponent.h"
#include "Combat/SDBFightComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Player/SDBDualSenseRumble.h"
#include "Player/SDBRagdollCamera.h"
#include "Player/SDBShoulderCamera.h"
#include "Player/SDBVehicleAimCamera.h"
#include "Vehicles/SDBVehicleDriverComponent.h"
#include "Vehicles/SDBVehicleImpactRecoveryComponent.h"
#include "Weapons/SDBWeaponComponent.h"
#include "Components/InputComponent.h"
#include "DefaultMovementSet/CharacterMoverComponent.h"
#include "MovementMode.h"
#include "Engine/LocalPlayer.h"
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "UI/SDBSettings.h"
#include "Benchmark/SDBBenchmark.h"
#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "EnhancedPlayerInput.h"
#include "GameFramework/PlayerInput.h"
#include "InputAction.h"
#include "InputActionValue.h"
#include "InputCoreTypes.h"
#include "InputMappingContext.h"
#include "TimerManager.h"
#include "UObject/ConstructorHelpers.h"
#include "UObject/Package.h"
#include "UObject/UnrealType.h"

namespace
{
// GASP's smooth walking mode retains an intermediate velocity. Change its
// gait transition rate instead of fighting the spring with velocity impulses.
void SetAimBraking(APawn& Pawn, bool bAiming)
{
    const auto* Mover = Pawn.FindComponentByClass<UCharacterMoverComponent>();
    UBaseMovementMode* Mode = Mover ? Mover->FindMovementModeByName(DefaultModeNames::Walking) : nullptr;
    if (!Mode || Mode->IsTemplate()) return;
    static const FName RateName(TEXT("GaitChangeDeceleration"));
    const auto* DecelerationProperty = FindFProperty<FFloatProperty>(Mode->GetClass(), RateName);
    if (!DecelerationProperty) return;

    constexpr float AimRate = 2200.f;
    const float Current = DecelerationProperty->GetPropertyValue_InContainer(Mode);
    if (bAiming && Current < AimRate)
        DecelerationProperty->SetPropertyValue_InContainer(Mode, AimRate);
    else if (!bAiming && Current == AimRate)
        DecelerationProperty->SetPropertyValue_InContainer(Mode, DecelerationProperty->GetPropertyValue_InContainer(Mode->GetArchetype()));
}

// Remove the sample's delegates on the local player only. The same physical
// buttons must still reach SDB, and other maps can keep using IMC_Sandbox.
void RemoveSandboxActions(UInputComponent* Component)
{
    auto* Enhanced = Cast<UEnhancedInputComponent>(Component);
    if (!Enhanced) return;
    static const TSet<FName> SampleActions = {
        TEXT("/Game/Input/IA_NextPawn"), TEXT("/Game/Input/IA_NextVisualOverride"),
        TEXT("/Game/Input/IA_TeleportToTarget"), TEXT("/Game/Input/IA_Strafe"),
        TEXT("/Game/Input/IA_Walk"), TEXT("/Game/Input/IA_Sprint"),
        TEXT("/Game/Input/IA_Interact"), TEXT("/Game/Input/IA_TriggerRagdoll"),
        TEXT("/Game/Input/IA_Takedown")
    };
    const auto& Events = Enhanced->GetActionEventBindings();
    for (int32 Index = Events.Num() - 1; Index >= 0; --Index)
    {
        const UInputAction* Action = Events[Index]->GetAction();
        if (Action && SampleActions.Contains(Action->GetPackage()->GetFName()))
            Enhanced->RemoveActionEventBinding(Index);
    }
}

void RemoveSandboxPawnShortcuts(UInputComponent* Component)
{
    if (!Component) return;
    RemoveSandboxActions(Component);
    // The camera and flight shortcuts bypass Enhanced Input's mapping priorities.
    Component->KeyBindings.RemoveAll([](const FInputKeyBinding& Binding)
    {
        const FKey& Key = Binding.Chord.Key;
        return Key == EKeys::MouseScrollUp || Key == EKeys::MouseScrollDown ||
               Key == EKeys::Gamepad_DPad_Up || Key == EKeys::Gamepad_DPad_Down ||
               Key == EKeys::Gamepad_LeftThumbstick || Key == EKeys::Z;
    });
    if (auto* Enhanced = Cast<UEnhancedInputComponent>(Component))
    {
        const auto& DebugKeys = Enhanced->GetDebugKeyBindings();
        for (int32 Index = DebugKeys.Num() - 1; Index >= 0; --Index)
            if (DebugKeys[Index]->Chord.Key == EKeys::Z) Enhanced->RemoveDebugKeyBinding(Index);
    }
}
}

ASDBPlayerController::ASDBPlayerController()
{
    CreateDefaultSubobject<USDBStreetEvents>(TEXT("StreetEvents"));
    Weapons = CreateDefaultSubobject<USDBWeaponComponent>(TEXT("Weapons"));
    VehicleDriver = CreateDefaultSubobject<USDBVehicleDriverComponent>(TEXT("VehicleDriver"));
    Wanted = CreateDefaultSubobject<USDBWantedComponent>(TEXT("Wanted"));
    CityMap = CreateDefaultSubobject<USDBNavigationComponent>(TEXT("CityMap"));
    Mission = CreateDefaultSubobject<USDBMissionComponent>(TEXT("Mission"));

    static ConstructorHelpers::FClassFinder<UCameraShakeBase> ExplosionShake(
        TEXT("/Game/VFX/NiagaraExamples/FX_Explosions/CameraShake/CS_Explosion_01"));
    VehicleExplosionShake = ExplosionShake.Class;

    static ConstructorHelpers::FObjectFinder<UInputAction> Move(TEXT("/Game/Input/IA_Move.IA_Move"));
    MoveAction = Move.Object;
}

void ASDBPlayerController::StrikeFeedback(float Damage, bool bGuarded)
{
    StrikeAt = GetWorld()->GetTimeSeconds();
    HitStrength = bGuarded ? .24f : FMath::Clamp(Damage / 40.f,.45f,1.f);
    if (CitySound) CitySound->Play(*this,bGuarded ? FSDBCitySound::ECue::Block :
        Damage >= 30.f ? FSDBCitySound::ECue::Heavy : FSDBCitySound::ECue::Hit);
}

float ASDBPlayerController::StrikeKick() const
{
    const float T = (GetWorld()->GetTimeSeconds() - StrikeAt) / .16;
    return T >= 0.f && T < 1.f ? HitStrength * FMath::Sin(2.f*UE_PI*T) * (1.f-T) : 0.f;
}

void ASDBPlayerController::PlayVehicleExplosionFeedback(const FVector& Origin, float Radius)
{
    const APawn* ControlledPawn = GetPawn();
    if (!IsLocalController() || !ControlledPawn || Radius <= 0.0f) return;

    // Measure from the controlled character so camera offset and view mode do not change the cutoff.
    const double Distance = FVector::Dist(Origin, ControlledPawn->GetActorLocation());
    if (Distance >= Radius) return;
    const float Strength = FMath::SmoothStep(0.0, 1.0, 1.0 - Distance / Radius);

    if (PlayerCameraManager && VehicleExplosionShake)
        PlayerCameraManager->StartCameraShake(VehicleExplosionShake, Strength);
    if (bForceFeedbackEnabled)
        PlayDynamicForceFeedback(0.85f * Strength, 0.38f, true, false, true, true);
}

void ASDBPlayerController::StartRagdollCamera(USkeletalMeshComponent& Mesh)
{
    APawn* ControlledPawn = GetPawn();
    if (!IsLocalController() || !ControlledPawn || Mesh.GetOwner() != ControlledPawn || !PlayerCameraManager) return;
    auto* Modifier = Cast<USDBRagdollCamera>(
        PlayerCameraManager->FindCameraModifierByClass(USDBRagdollCamera::StaticClass()));
    if (!Modifier)
        Modifier = Cast<USDBRagdollCamera>(PlayerCameraManager->AddNewCameraModifier(USDBRagdollCamera::StaticClass()));
    if (Modifier) Modifier->Follow(*ControlledPawn, Mesh);
}

void ASDBPlayerController::StopRagdollCamera(const USkeletalMeshComponent& Mesh)
{
    if (!PlayerCameraManager) return;
    if (auto* Modifier = Cast<USDBRagdollCamera>(
            PlayerCameraManager->FindCameraModifierByClass(USDBRagdollCamera::StaticClass())))
        Modifier->StopFollowing(Mesh);
}

void ASDBPlayerController::BeginPlay()
{
    Super::BeginPlay();
    GetGameInstance()->GetSubsystem<USDBSettings>()->Start(*this);
    GetGameInstance()->GetSubsystem<USDBBenchmark>()->Attach(*this);
    AddGamepadMappings();
    if (IsLocalController() && PlayerCameraManager)
    {
        PlayerCameraManager->AddNewCameraModifier(USDBShoulderCamera::StaticClass());
        PlayerCameraManager->AddNewCameraModifier(USDBVehicleAimCamera::StaticClass());
    }
}

void ASDBPlayerController::EndPlay(const EEndPlayReason::Type Reason)
{
    if (auto* Instance = GetGameInstance())
        if (auto* Run = Instance->GetSubsystem<USDBBenchmark>()) Run->Detach(*this);
    if (SettingsMenu)
    {
        if (auto* View = GetWorld()->GetGameViewport()) View->RemoveViewportWidgetContent(SettingsMenu.ToSharedRef());
        SettingsMenu.Reset();
    }
#if PLATFORM_WINDOWS
    DualSenseRumble.Reset();
#endif
    GetWorldTimerManager().ClearTimer(DefeatRestartTimer);
    if (auto* Input = ULocalPlayer::GetSubsystem<UEnhancedInputLocalPlayerSubsystem>(GetLocalPlayer()); Input && GamepadContext)
        Input->RemoveMappingContext(GamepadContext);
    Super::EndPlay(Reason);
}

void ASDBPlayerController::AddGamepadMappings()
{
    if (!GamepadContext) return;
    if (auto* Input = ULocalPlayer::GetSubsystem<UEnhancedInputLocalPlayerSubsystem>(GetLocalPlayer());
        Input && !Input->HasMappingContext(GamepadContext))
        Input->AddMappingContext(GamepadContext, 10);
}

void ASDBPlayerController::OnPossess(APawn* InPawn)
{
    Super::OnPossess(InPawn);
    BindFootGait(GetPawn());
    if (GetPawn() && IsLocalController())
        RemoveSandboxPawnShortcuts(GetPawn()->InputComponent);
    Weapons->WeaponDefinitions = WeaponDefinitions;
    Weapons->OverlayClass = WeaponOverlayClass;
    Weapons->SetPawn(InPawn);
    AddGamepadMappings();
    if (IsValid(InPawn))
    {
        USDBHealthComponent* Health = USDBHealthComponent::FindOrAdd(*InPawn);
        Health->ApplyPlayerVitals();
        LastPlayerHealth = Health->GetHealth();
        Health->ConfigureHitReaction(WeaponOverlayClass);
        Fight = USDBFightComponent::FindOrAdd(*InPawn);
        Fight->BindPlayer(this);
        Health->OnHealthChanged.RemoveAll(this);
        Health->OnHealthChanged.AddUObject(this, &ThisClass::HandlePlayerHealthChanged);
        if (!bEnemyEncounterSpawned && GetNetMode() == NM_Standalone)
        {
            bEnemyEncounterSpawned = true;
            USDBEnemyComponent::SpawnFromMarkers(*InPawn, *Weapons);
        }
    }
    UE_LOG(LogTemp, Display, TEXT("SDB native player controller possessed %s"), *GetNameSafe(InPawn));
}

void ASDBPlayerController::OnUnPossess()
{
    ResetJumpInput();
    if (Fight) Fight->BindPlayer(nullptr);
    Fight = nullptr;
    CityMap->CloseMap();
    Wanted->ClearWanted();
    ResetFootGait();
    BindFootGait(nullptr);
    VehicleDriver->ReleaseDriver();
    if (APawn* DepartingCharacter = GetPawn())
        if (USDBHealthComponent* Health = DepartingCharacter->FindComponentByClass<USDBHealthComponent>())
            Health->OnHealthChanged.RemoveAll(this);
    Weapons->SetPawn(nullptr);
    Super::OnUnPossess();
}

void ASDBPlayerController::HandlePlayerHealthChanged(float Health)
{
    const float Damage = LastPlayerHealth - Health;
    LastPlayerHealth = Health;
    if (Damage > 0.0f && bUsingGamepad && IsLocalController() && bForceFeedbackEnabled)
    {
        const float Strength = FMath::Clamp(.22f + Damage * .012f, .22f, .9f);
        DamageFeedback = PlayDynamicForceFeedback(Strength, Health > 0.0f ? .18f : .32f,
            true, false, true, true, EDynamicForceFeedbackAction::Start, DamageFeedback);
    }
    if (Health <= 0.0f && !bDefeated) BeginRestart();
}

void ASDBPlayerController::Arrest(bool bSubduedIn)
{
    if (bDefeated || !GetPawn()) return;
    bArrested = true;
    bSubdued = bSubduedIn;
    GetPawn()->SetCanBeDamaged(false);
    BeginRestart();
}

void ASDBPlayerController::BeginRestart()
{
    if (Mission) Mission->SaveRestart();
    bDefeated = true;
    ResetFootGait();
    SetIgnoreMoveInput(true);
    if (!USDBVehicleImpactRecoveryComponent::IsRecovering(GetPawn())) SetIgnoreLookInput(true);
    if (PlayerInput) PlayerInput->FlushPressedKeys();
    if (!IsFreeRoaming())
    {
        GetWorldTimerManager().SetTimer(DefeatRestartTimer, this, &ThisClass::RestartLevel, 3.f);
        return;
    }
    auto& Wallet = SDBRoam::Wallet(*this);
    LastFine = bArrested ? int32(FMath::Min<int64>(SDBRoam::Fine, Wallet.Cash)) : 0;
    Wallet.Cash -= LastFine;
    RestartAt = GetWorld()->GetTimeSeconds();
    const auto Fade = [this]()
    {
        if (PlayerCameraManager && bDefeated)
            PlayerCameraManager->StartCameraFade(0.f, 1.f, bArrested ? 1.05f : 1.65f, FLinearColor::Black, false, true);
    };
    if (bArrested)
    {
        FTimerHandle Delay;
        GetWorldTimerManager().SetTimer(Delay, FTimerDelegate::CreateWeakLambda(this, Fade), .85f, false);
    }
    else Fade();
    GetWorldTimerManager().SetTimer(DefeatRestartTimer, this, &ThisClass::ReturnToCity, .15f, true, 2.1f);
}

void ASDBPlayerController::ReturnToCity()
{
    UWorld* World = GetWorld();
    const auto& Stop = SDBRoam::ReturnStop(bArrested);
    auto* Partition = World->GetSubsystem<UWorldPartitionSubsystem>();
    auto* Stream = World->GetSubsystem<USDBHanbitStreamingSubsystem>();
    APawn* DefeatedPawn = GetPawn();
    // A missing cell or an invalid pawn must not strand the player behind the fade.
    if (!DefeatedPawn || World->GetTimeSeconds() - RestartAt > 15.)
    {
        GetWorldTimerManager().ClearTimer(DefeatRestartTimer);
        UE_LOG(LogTemp, Warning, TEXT("Hanbit return fallback to level restart"));
        RestartLevel();
        return;
    }
    if (Partition && Stream && !Partition->IsStreamingCompleted(Stream)) return;
    FHitResult Floor;
    if (!World->LineTraceSingleByObjectType(Floor, Stop.Location + FVector(0,0,75),
        Stop.Location - FVector(0,0,150), FCollisionObjectQueryParams(ECC_WorldStatic))) return;
    const FRotator Facing(0,Stop.Yaw,0);
    FActorSpawnParameters Spawn;
    Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AdjustIfPossibleButDontSpawnIfColliding;
    APawn* Fresh = World->SpawnActor<APawn>(DefeatedPawn->GetClass(), Floor.ImpactPoint + FVector(0,0,108), Facing, Spawn);
    if (!Fresh) return;
    GetWorldTimerManager().ClearTimer(DefeatRestartTimer);
    VehicleDriver->ReleaseDriver();
    UnPossess();
    DefeatedPawn->Destroy();
    bDefeated = bArrested = bSubdued = false;
    ResetIgnoreMoveInput();
    ResetIgnoreLookInput();
    FlushPressedKeys();
    Possess(Fresh);
    SetControlRotation(Facing);
    SetViewTarget(Fresh);
    if (PlayerCameraManager)
        PlayerCameraManager->StartCameraFade(1.f, 0.f, .65f, FLinearColor::Black);
    UE_LOG(LogTemp, Display, TEXT("Hanbit return: %s, %.2fs"), Stop.Name, World->GetTimeSeconds() - RestartAt);
}

void ASDBPlayerController::SetupInputComponent()
{
    Super::SetupInputComponent();
    check(InputComponent);
    RemoveSandboxActions(InputComponent);
    if (UEnhancedInputComponent* Enhanced = Cast<UEnhancedInputComponent>(InputComponent))
    {
        GamepadContext = NewObject<UInputMappingContext>(this);
        const auto BindButton = [this, Enhanced](FKey Key, void (ThisClass::*Pressed)(), void (ThisClass::*Released)() = nullptr)
        {
            UInputAction* Action = NewObject<UInputAction>(GamepadContext);
            GamepadContext->MapKey(Action, Key);
            Enhanced->BindAction(Action, ETriggerEvent::Started, this, Pressed);
            if (Released)
            {
                Enhanced->BindAction(Action, ETriggerEvent::Completed, this, Released);
                Enhanced->BindAction(Action, ETriggerEvent::Canceled, this, Released);
            }
        };

        // A and B already feed Jump/Traverse and Crouch in the sample context.
        BindButton(EKeys::Gamepad_DPad_Left, &ThisClass::PreviousWeapon);
        BindButton(EKeys::Gamepad_DPad_Right, &ThisClass::CycleWeapon);
        BindButton(EKeys::Gamepad_DPad_Up, &ThisClass::CycleWeapon);
        BindButton(EKeys::Gamepad_DPad_Down, &ThisClass::ToggleWeapon);
        BindButton(EKeys::Gamepad_FaceButton_Left, &ThisClass::GamepadActionPressed, &ThisClass::GamepadActionReleased);
        BindButton(EKeys::Gamepad_FaceButton_Top, &ThisClass::Interact);
        BindButton(EKeys::Gamepad_RightTrigger, &ThisClass::FireOnFootPressed, &ThisClass::FireReleased);
        AddGamepadMappings();
    }
    InputComponent->BindKey(EKeys::One, IE_Pressed, this, &ASDBPlayerController::SelectPistol);
    InputComponent->BindKey(EKeys::Two, IE_Pressed, this, &ASDBPlayerController::SelectRifle);
    InputComponent->BindKey(EKeys::Three, IE_Pressed, this, &ASDBPlayerController::SelectShotgun);
    InputComponent->BindKey(EKeys::Q, IE_Pressed, this, &ASDBPlayerController::ToggleWeapon);
    InputComponent->BindKey(EKeys::R, IE_Pressed, this, &ASDBPlayerController::ReloadWeapon);
    InputComponent->BindKey(EKeys::E, IE_Pressed, this, &ASDBPlayerController::DodgePressed);
    InputComponent->BindKey(EKeys::F, IE_Pressed, this, &ASDBPlayerController::Interact);
    InputComponent->BindKey(EKeys::LeftMouseButton, IE_Pressed, this, &ASDBPlayerController::FirePressed);
    InputComponent->BindKey(EKeys::LeftMouseButton, IE_Released, this, &ASDBPlayerController::MouseFireReleased);
    InputComponent->BindKey(EKeys::Gamepad_RightShoulder, IE_Pressed, this, &ASDBPlayerController::FireDrivingPressed);
    InputComponent->BindKey(EKeys::Gamepad_RightShoulder, IE_Released, this, &ASDBPlayerController::FireReleased);
}

void ASDBPlayerController::ApplyPreferences(int32 Mouse, int32 Stick, bool bInvert, bool bVibration, bool bMap)
{
    MouseSensitivity = Mouse * .01f;
    StickSensitivity = Stick * .01f;
    bInvertPitch = bInvert;
    bForceFeedbackEnabled = bVibration;
    bShowMinimap = bMap;
}

void ASDBPlayerController::AddYawInput(float Value)
{
    Super::AddYawInput(Value * (bUsingGamepad ? StickSensitivity : MouseSensitivity));
}

void ASDBPlayerController::AddPitchInput(float Value)
{
    Super::AddPitchInput(Value * (bUsingGamepad ? StickSensitivity : MouseSensitivity) * (bInvertPitch ? -1.f : 1.f));
}

void ASDBPlayerController::ShowMenu(TSharedRef<SWidget> Menu)
{
    auto* View = GetWorld()->GetGameViewport();
    if (SettingsMenu) View->RemoveViewportWidgetContent(SettingsMenu.ToSharedRef());
    SettingsMenu = Menu;
    View->AddViewportWidgetContent(Menu, 10001);
    SetShowMouseCursor(true);
    SetInputMode(FInputModeUIOnly().SetWidgetToFocus(Menu).SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock));
}

void ASDBPlayerController::ShowSettings()
{
    ShowMenu(SDBOptions::MakeMenu(*this, FSimpleDelegate::CreateUObject(this, &ThisClass::CloseSettings)));
}

bool ASDBPlayerController::OpenPause(bool bShop)
{
    auto* View = GetWorld()->GetGameViewport();
    if (!View || View->IgnoreInput() || IsPaused() || IsDefeated() || !SetPause(true)) return false;
    FlushPressedKeys();
    ShowMenu(SDBRoam::MakePauseMenu(*this, FSimpleDelegate::CreateUObject(this, &ThisClass::CloseSettings),
        FSimpleDelegate::CreateUObject(this, &ThisClass::ShowSettings), bShop));
    return true;
}

void ASDBPlayerController::CloseSettings()
{
    GetWorld()->GetGameViewport()->RemoveViewportWidgetContent(SettingsMenu.ToSharedRef());
    SettingsMenu.Reset();
    SetShowMouseCursor(false);
    SetInputMode(FInputModeGameOnly());
    FlushPressedKeys();
    SetPause(false);
}

bool ASDBPlayerController::InputKey(const FInputKeyEventArgs& Params)
{
    if (SettingsMenu) return true;
    if (Mission && Mission->Input(Params)) return true;
    const bool bMapInput = CityMap && CityMap->HandleInput(Params);
    const bool bGamepad = Params.Key.IsGamepadKey();
    const float AxisThreshold = bGamepad ? .22f : .001f;
    if (Params.Event == IE_Pressed || Params.Event == IE_DoubleClick ||
        (Params.Event == IE_Axis && (FMath::Abs(Params.AmountDepressed) > AxisThreshold ||
                                    Params.AmountDepressed2D.SizeSquared() > FMath::Square(AxisThreshold))))
    {
        bUsingGamepad = bGamepad;
#if PLATFORM_WINDOWS
        LastGamepadDevice = bGamepad ? Params.InputDevice : INPUTDEVICEID_NONE;
#endif
    }

    if (bMapInput) return true;
    if (VehicleDriver->IsSeated() && IsFreeRoaming() && !IsPaused() && !IsDefeated())
    {
        if (Params.Event==IE_Pressed && VehicleDriver->State==ESDBVehicleDriverState::Driving)
        {
            const FKey Key=Params.Key;
            const int32 Mode=Key==EKeys::Z || Key==EKeys::Gamepad_DPad_Left ? -1 :
                Key==EKeys::C || Key==EKeys::Gamepad_DPad_Right ? 1 :
                Key==EKeys::X || Key==EKeys::Gamepad_DPad_Down ? 2 : 0;
            if (Mode && VehicleDriver->Vehicle.IsValid())
            {
                if (auto* Events=USDBStreetEvents::Find(*this))
                    Events->Signal(*VehicleDriver->Vehicle.Get(),Mode,Mode==2 ? 120. : 7.,true);
                return true;
            }
        }
        const bool Horn = Params.Key == EKeys::H || Params.Key == EKeys::Gamepad_LeftThumbstick;
        const bool Radio = Params.Key == EKeys::T || Params.Key == EKeys::Gamepad_RightThumbstick;
        if ((Horn || Radio) && Params.Event == IE_Pressed)
        {
            if (Radio)
            {
                bRadio = !bRadio;
                RadioChangedAt = GetWorld()->GetTimeSeconds();
            }
            else if (CitySound) CitySound->Play(*this, FSDBCitySound::ECue::Horn);
            return true;
        }
    }
    if (VehicleDriver->BlocksOnFootActions())
    {
        // A key held through boarding may be released while it controls the handbrake.
        if (Params.Event == IE_Released) ConsumedJumpKeys.RemoveSingleSwap(Params.Key);
    }
    else if (Fight)
    {
        if (Params.Key == EKeys::SpaceBar || Params.Key == EKeys::Gamepad_FaceButton_Bottom)
        {
            // A repeat can be promoted to a fresh press by PlayerInput after a flush.
            if (Params.Event == IE_Pressed || Params.Event == IE_DoubleClick || Params.Event == IE_Released)
                PendingJumpEvents.Add(Params);
            return true;
        }
        if ((Params.Event == IE_Pressed || Params.Event == IE_DoubleClick) &&
            (Params.Key == EKeys::LeftMouseButton || Params.Key == EKeys::Gamepad_FaceButton_Left ||
             Params.Key == EKeys::RightMouseButton || Params.Key == EKeys::Gamepad_LeftTrigger ||
             Params.Key == EKeys::E || Params.Key == EKeys::Gamepad_RightShoulder))
            bMeleePressed = true;
    }
    if (Params.Event == IE_Pressed && (Params.Key == EKeys::Escape || Params.Key == EKeys::F10 ||
        Params.Key == EKeys::Gamepad_Special_Right) && IsLocalController() && !IsPaused() && !IsDefeated())
    {
        if (IsFreeRoaming() && Params.Key != EKeys::F10) return OpenPause(false);
        if (auto* View = GetWorld()->GetGameViewport(); View && !View->IgnoreInput() && SetPause(true))
        {
            FlushPressedKeys();
            ShowSettings();
            return true;
        }
    }

#if WITH_EDITOR || UE_BUILD_DEVELOPMENT
    if (Params.Key == EKeys::NumPadOne || Params.Key == EKeys::NumPadTwo)
    {
        if (Params.Event == IE_Pressed && GetPawn() && !IsPaused() && !IsMoveInputIgnored() && CanUseOnFootActions())
        {
            if (Params.Key == EKeys::NumPadOne)
            {
                if (auto* Mover = GetPawn()->FindComponentByClass<UCharacterMoverComponent>())
                {
                    static const FName Flying(TEXT("Flying"));
                    static const FName Falling(TEXT("Falling"));
                    Mover->QueueNextMode(Mover->GetMovementModeName() == Flying ? Falling : Flying);
                }
            }
            else
            {
                // Reuse BP_SDBPlayerController's existing view trace and teleport distance.
                static const FName TeleportName(TEXT("TeleportToTarget"));
                if (UFunction* Teleport = FindFunction(TeleportName); Teleport && Teleport->NumParms == 0)
                    ProcessEvent(Teleport, nullptr);
            }
        }
        return true;
    }
#endif

    if (Params.Key == EKeys::MiddleMouseButton || Params.Key == EKeys::Gamepad_RightThumbstick)
    {
        if ((Params.Event == IE_Pressed || Params.Event == IE_DoubleClick) && IsLocalController() &&
            GetPawn() && PlayerCameraManager && GetViewTarget() == GetPawn() && !IsPaused() &&
            !IsLookInputIgnored() && CanUseOnFootActions())
        {
            auto* Camera = Cast<USDBShoulderCamera>(
                PlayerCameraManager->FindCameraModifierByClass(USDBShoulderCamera::StaticClass()));
            if (Camera) Camera->ToggleShoulder();
        }
        return true;
    }

    // SDB owns tap/hold timing and left-stick clicks.
    const bool bStickClick = Params.Key == EKeys::Gamepad_LeftThumbstick;
    if (bStickClick || Params.Key == EKeys::LeftShift)
    {
        if (!GetPawn() || IsPaused() || IsMoveInputIgnored() || !CanUseOnFootActions())
        {
            ResetFootGait();
            return true;
        }
        // Guard shares the aim key. InputKey can still see it down in the frame
        // that the player releases guard and presses sprint together.
        if (Weapons->WeaponState != ESDBWeaponState::Holstered && Weapons->IsAiming())
        {
            if (!bStickClick && Params.Event == IE_Released) ShiftPressedAt = -1.0;
            return true;
        }
        const double Now = FPlatformTime::Seconds();
        if (Params.Event == IE_Pressed || Params.Event == IE_DoubleClick)
        {
            if (bStickClick)
            {
                ShiftPressedAt = -1.0;
                if (Fight && Fight->IsInStance()) SelectedGait = EFootGait::Sprint;
                else switch (SelectedGait)
                {
                case EFootGait::Walk:   SelectedGait = EFootGait::Jog;    break;
                case EFootGait::Jog:    SelectedGait = EFootGait::Sprint; break;
                case EFootGait::Sprint: SelectedGait = EFootGait::Walk;   break;
                }
            }
            else if (ShiftPressedAt < 0.0)
            {
                ShiftPressedAt = Now;
                if (Fight && Fight->IsInStance()) Fight->RunAway();
            }
        }
        else if (!bStickClick && Params.Event == IE_Released && ShiftPressedAt >= 0.0)
        {
            if (Now - ShiftPressedAt < SprintHoldSeconds)
                SelectedGait = SelectedGait == EFootGait::Jog ? EFootGait::Walk : EFootGait::Jog;
            ShiftPressedAt = -1.0;
        }
        return true;
    }

    return Super::InputKey(Params);
}

void ASDBPlayerController::ProcessPlayerInput(float DeltaTime, bool bGamePaused)
{
    // Resolve the whole input batch before GASP's IA_Jump can start a jump or traversal.
    // A guard/attack and jump can arrive in either order in the same frame.
    bool bDodge = false;
    for (const FInputKeyEventArgs& Event : PendingJumpEvents)
    {
        if (Event.Event == IE_Released)
        {
            if (ConsumedJumpKeys.RemoveSingleSwap(Event.Key) == 0) Super::InputKey(Event);
            continue;
        }
        if (ConsumedJumpKeys.Contains(Event.Key)) continue;
        if (!bGamePaused && Fight && bMeleePressed) Fight->EnterStance();
        if (bGamePaused || (Fight && Fight->BlocksJump()))
        {
            ConsumedJumpKeys.Add(Event.Key);
            bDodge |= !bGamePaused && Fight && Fight->IsInStance();
        }
        else Super::InputKey(Event);
    }
    PendingJumpEvents.Reset();
    bMeleePressed = false;
    Super::ProcessPlayerInput(DeltaTime, bGamePaused);
    if (bDodge) DodgePressed();
}

void ASDBPlayerController::ResetJumpInput()
{
    PendingJumpEvents.Reset();
    ConsumedJumpKeys.Reset();
    bMeleePressed = false;
}

void ASDBPlayerController::FlushPressedKeys()
{
    ResetJumpInput();
    if (Fight) Fight->CancelAttackInput();
#if PLATFORM_WINDOWS
    LastGamepadDevice = INPUTDEVICEID_NONE;
    DualSenseRumble.Reset();
#endif
    ResetFootGait();
    Super::FlushPressedKeys();
}

bool ASDBPlayerController::CanUseOnFootActions() const
{
    return !bDefeated && !Wanted->IsStunned() && !VehicleDriver->BlocksOnFootActions() &&
           !USDBVehicleImpactRecoveryComponent::IsRecovering(GetPawn());
}

void ASDBPlayerController::BindFootGait(APawn* ControlledPawn)
{
    GaitInputState.Reset();
    WantsWalk.Reset();
    WantsSprint.Reset();
    WantsCrouch.Reset();
    if (!ControlledPawn) return;

    // Resolve the Blueprint struct's generated field names once per possession.
    auto* State = FindFProperty<FStructProperty>(ControlledPawn->GetClass(), TEXT("PlayerInputState"));
    if (!State) State = FindFProperty<FStructProperty>(ControlledPawn->GetClass(), TEXT("CharacterInputState"));
    if (!State || State->Struct->GetFName() != FName(TEXT("S_PlayerInputState"))) return;
    GaitInputState = State;
    for (TFieldIterator<FBoolProperty> It(State->Struct); It; ++It)
    {
        const FString Name = It->GetName();
        if (Name.StartsWith(TEXT("WantsToWalk_"))) WantsWalk = *It;
        else if (Name.StartsWith(TEXT("WantsToSprint_"))) WantsSprint = *It;
        else if (Name.StartsWith(TEXT("WantsToCrouch_"))) WantsCrouch = *It;
    }
    ResetFootGait();
}

void ASDBPlayerController::ApplyFootGait(EFootGait Gait, bool bAimWalk)
{
    APawn* ControlledPawn = GetPawn();
    auto* State = GaitInputState.Get();
    auto* Walk = WantsWalk.Get();
    auto* Sprint = WantsSprint.Get();
    if (!ControlledPawn || !State || !Walk || !Sprint) return;
    void* Inputs = State->ContainerPtrToValuePtr<void>(ControlledPawn);
    // Match GASP's uncrouch on sprint entry, leaving later crouch/slide input alone.
    if (Gait == EFootGait::Sprint && !Sprint->GetPropertyValue_InContainer(Inputs))
    {
        const auto* Mover = ControlledPawn->FindComponentByClass<UCharacterMoverComponent>();
        if (auto* Crouch = WantsCrouch.Get(); Crouch && Mover && Mover->IsCrouching())
            Crouch->SetPropertyValue_InContainer(Inputs, false);
    }
    Walk->SetPropertyValue_InContainer(Inputs, Gait == EFootGait::Walk);
    Sprint->SetPropertyValue_InContainer(Inputs, Gait == EFootGait::Sprint);
    SetAimBraking(*ControlledPawn, bAimWalk);
}

void ASDBPlayerController::ResetFootGait()
{
    SelectedGait = EFootGait::Walk;
    ShiftPressedAt = -1.0;
    ApplyFootGait(EFootGait::Walk);
}

void ASDBPlayerController::PostProcessInput(float DeltaTime, bool bGamePaused)
{
    Super::PostProcessInput(DeltaTime, bGamePaused);
    const auto* Input = Cast<UEnhancedPlayerInput>(PlayerInput);
    // Use the combined WASD/stick action after dead zones, before Mover simulates.
    if (bGamePaused || !Input || !MoveAction || !Input->GetActionValue(MoveAction).IsNonZero() ||
        !GetPawn() || IsMoveInputIgnored() || !CanUseOnFootActions())
    {
        ResetFootGait();
        return;
    }
    // Hip-fire borrows the aim pose, but only deliberate aim overrides the selected gait.
    if (Weapons->WeaponState != ESDBWeaponState::Holstered && Weapons->IsAiming())
    {
        ApplyFootGait(EFootGait::Walk, true);
        return;
    }
    const bool bHeld = ShiftPressedAt >= 0.0 && FPlatformTime::Seconds() - ShiftPressedAt >= SprintHoldSeconds;
    const auto Gait = bHeld ? EFootGait::Sprint : SelectedGait;
    if (Fight && Gait == EFootGait::Sprint) Fight->RunAway();
    ApplyFootGait(Gait);
}

void ASDBPlayerController::Interact()
{
    if (IsPaused() || IsDefeated()) return;
    if (auto* Events=USDBStreetEvents::Find(*this); Events && Events->Interact()) return;
    if (const auto* Stop = SDBRoam::Nearby(*this); Stop && Stop->Service != SDBRoam::EService::Precinct)
    {
        bool bRight = false;
        const auto* Car = VehicleDriver->FindBoardableVehicle(*GetPawn(), bRight);
        if (Car && SDBRoam::PreferDoor(*this,*Stop,*Car,bRight)) VehicleDriver->Interact();
        else OpenPause(true);
        return;
    }
    if (GetPawn())
    {
        auto* Site = GetWorld()->GetSubsystem<USDBPursuitSubsystem>()->NearestHideout(GetPawn()->GetActorLocation());
        if (Site && Site->TryLoot(*this)) return;
    }
    if (!Wanted->IsStunned() && !USDBVehicleImpactRecoveryComponent::IsRecovering(GetPawn())) VehicleDriver->Interact();
}
void ASDBPlayerController::SelectPistol()
{
    if (CanUseOnFootActions()) Weapons->EquipWeapon(0);
    else if (Weapons->IsDrivingWeaponMode()) Weapons->EquipDrivingPistol();
}
void ASDBPlayerController::SelectRifle()
{
    if (CanUseOnFootActions() || Weapons->IsDrivingWeaponMode()) Weapons->EquipWeapon(1);
}
void ASDBPlayerController::SelectShotgun() { if (CanUseOnFootActions()) Weapons->EquipWeapon(2); }
void ASDBPlayerController::FirePressed()
{
    if (Weapons->IsDrivingWeaponMode()) Weapons->StartFire();
    else if (Fight && Weapons->WeaponState == ESDBWeaponState::Holstered) Fight->PressAttack(EKeys::LeftMouseButton);
    else FireOnFootPressed();
}
void ASDBPlayerController::MouseFireReleased()
{
    if (Fight) Fight->ReleaseAttack(EKeys::LeftMouseButton);
    FireReleased();
}
void ASDBPlayerController::GamepadActionPressed()
{
    if (Fight && !Weapons->IsDrivingWeaponMode() && Weapons->WeaponState == ESDBWeaponState::Holstered)
        Fight->PressAttack(EKeys::Gamepad_FaceButton_Left);
    else ReloadWeapon();
}
void ASDBPlayerController::GamepadActionReleased()
{
    if (Fight) Fight->ReleaseAttack(EKeys::Gamepad_FaceButton_Left);
}
void ASDBPlayerController::FireOnFootPressed()
{
    if (CanUseOnFootActions() && Weapons->WeaponState != ESDBWeaponState::Holstered) Weapons->StartFire();
}
void ASDBPlayerController::DodgePressed()
{
    if (Fight) Fight->Request(ESDBFightMove::Dodge);
}
void ASDBPlayerController::FireDrivingPressed()
{
    if (Weapons->IsDrivingWeaponMode()) Weapons->StartFire();
    else DodgePressed();
}
void ASDBPlayerController::FireReleased() { Weapons->StopFire(); }
void ASDBPlayerController::ToggleWeapon()
{
    if (CanUseOnFootActions() || Weapons->IsDrivingWeaponMode()) Weapons->ToggleWeapon();
}
void ASDBPlayerController::CycleWeapon()
{
    if (CanUseOnFootActions() || Weapons->IsDrivingWeaponMode()) Weapons->CycleWeapon();
}
void ASDBPlayerController::PreviousWeapon()
{
    if (CanUseOnFootActions() || Weapons->IsDrivingWeaponMode()) Weapons->StepWeapon(-1);
}
void ASDBPlayerController::ReloadWeapon()
{
    if (Weapons->IsDrivingWeaponMode() || (CanUseOnFootActions() && Weapons->WeaponState != ESDBWeaponState::Holstered))
        Weapons->Reload();
}
