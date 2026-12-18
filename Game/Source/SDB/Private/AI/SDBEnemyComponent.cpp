#include "AI/SDBEnemyComponent.h"

#include "SDBPawnNavigation.h"
#include "AI/SDBWantedComponent.h"
#include "AI/SDBNPCComponent.h"
#include "DefaultMovementSet/NavMoverComponent.h"
#include "AIController.h"
#include "Camera/CameraComponent.h"
#include "Combat/SDBHealthComponent.h"
#include "Combat/SDBFightComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/TargetPoint.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/SpringArmComponent.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Navigation/PathFollowingComponent.h"
#include "NavigationSystem.h"
#include "MoverComponent.h"
#include "MoverDataModelTypes.h"
#include "MoveLibrary/BasedMovementUtils.h"
#include "Player/SDBPlayerController.h"
#include "TimerManager.h"
#include "UObject/UnrealType.h"
#include "Vehicles/SDBVehicleDamageComponent.h"
#include "Vehicles/SDBVehicleImpactRecoveryComponent.h"
#include "Weapons/SDBWeaponComponent.h"
#include "Weapons/SDBWeaponOverlayAnimInstance.h"

namespace
{
const FName EnemyStartTag(TEXT("SDB.EnemyStart"));
const FName RifleEnemyStartTag(TEXT("SDB.RifleEnemyStart"));
const FName PistolEnemyStartTag(TEXT("SDB.PistolEnemyStart"));
const FName EnemyColorParameter(TEXT("Color"));
const FLinearColor EnemyTint(0.8f, 0.10f, 0.17f);
const FLinearColor RifleEnemyTint(0.63f, 0.25f, 0.95f);
const FLinearColor PistolEnemyTint(0.08f, 0.63f, 0.52f);
const FLinearColor WindupTint(1.0f, 0.43f, 0.04f);
constexpr float DetectionRange = 1400.0f;
constexpr float MeleeAttackRange = 165.0f;
constexpr float ReturnRadius = 100.0f;
constexpr float AttackDamage = 20.0f;
constexpr double WindupTime = 0.55;
constexpr double RecoveryTime = 1.1;
constexpr double MemoryTime = 3.0;
constexpr double RangedAttackTimeout = 2.0;
constexpr double CoverFireDuration = 2.1;
constexpr double CoverFireDelay = .2;
constexpr double CoverAimError = 42.0;

struct FRangedEnemySettings
{
    float DetectionRange;
    float AttackRange;
    double WindupSeconds;
    double FollowUpWindupSeconds;
    double RecoverySeconds;
    int32 ShotsPerAttack;
    int32 CoverShots;
    double CoverFireInterval;
    float Damage;
    float FireInterval;
    int32 MagazineSize;
    int32 ReserveAmmo;
    double NearAimError;
    double FarAimError;
};

constexpr FRangedEnemySettings RifleSettings{1800.f, 1200.f, .65, .18, .85, 3, 3, .34, 8.f, .22f, 6, 18, 5.0, 19.0};
constexpr FRangedEnemySettings PistolSettings{1500.f, 750.f, .60, .18, .70, 1, 2, .58, 10.f, .40f, 8, 24, 7.0, 24.0};

constexpr FRangedEnemySettings PoliceSettings{4200.f, 1750.f, .68, .26, .88, 1, 2, .58, 9.f, .40f, 8, 24, 10., 39.};

// Keep scripted training encounters on their original distances and timing.
constexpr FRangedEnemySettings GangLoadout(FRangedEnemySettings Base, bool bPistol)
{
    Base.DetectionRange = bPistol ? 8000.f : 10500.f;
    Base.AttackRange = bPistol ? 5000.f : 8000.f;
    Base.WindupSeconds = bPistol ? .42 : .48;
    Base.FarAimError = bPistol ? 58. : 47.;
    return Base;
}
constexpr auto GangRifle = GangLoadout(RifleSettings, false);
constexpr auto GangPistol = GangLoadout(PistolSettings, true);

const FRangedEnemySettings& GetRangedSettings(bool bPistol, bool bPolice, bool bGang)
{
    if (bPolice) return PoliceSettings;
    if (bGang) return bPistol ? GangPistol : GangRifle;
    return bPistol ? PistolSettings : RifleSettings;
}

constexpr float InvestigationRadius = 60.0f;
constexpr double WatchMinSeconds = 5.0;
constexpr double WatchMaxSeconds = 15.0;
constexpr double InvestigationTimeout = 12.0;
constexpr double SearchMoveTimeout = 5.0;
constexpr double LookAroundSeconds = .85;
const FVector RangedAimHeight(0.0, 0.0, 22.0);
const FVector EyeHeight(0.0, 0.0, 45.0);
const FName RangedTargetBones[] = {TEXT("spine_03"), TEXT("clavicle_l"), TEXT("clavicle_r"), TEXT("head"), TEXT("pelvis")};
const FName GASPModeSliding(TEXT("Sliding"));

USDBWeaponDefinition* FindLoadout(const USDBWeaponComponent& Weapons, ESDBWeaponType Type)
{
    if (!Weapons.OverlayClass) return nullptr;
    for (USDBWeaponDefinition* Definition : Weapons.WeaponDefinitions)
        if (Definition && Definition->WeaponType == Type) return Definition;
    return nullptr;
}

// KH renders its clothing on a child actor. Keep the player's shared materials untouched.
void TintPoliceClothing(USkeletalMeshComponent& Mesh, int32 Slot, const UMaterialInterface& Material)
{
    const FName Name = Material.GetFName();
    const bool bTop = Name == TEXT("MI_WI_OA_Hoodie_M_top_hoodie");
    const bool bCap = Name == TEXT("MI_WI_Custom_Cap_Custom_Cap");
    if (!bTop && !bCap && Name != TEXT("MI_WI_OA_Cargopants_M_btm_cargopants") &&
        Name != TEXT("MI_WI_OA_Runningshoes_M_shs_runningshoes")) return;
    UMaterialInstanceDynamic* Fabric = Mesh.CreateDynamicMaterialInstance(Slot);
    if (!Fabric) return;
    const FLinearColor Color = bTop ? FLinearColor(.025f, .19f, .48f) : FLinearColor(.018f, .03f, .058f);
    if (bCap) Fabric->SetVectorParameterValue(TEXT("Cap_Color"), Color);
    else
    {
        static const FName Channels[] = {TEXT("diffuse_color_1"), TEXT("diffuse_color_2"),
            TEXT("B_diffuse_color_1"), TEXT("C_color")};
        for (FName Channel : Channels) Fabric->SetVectorParameterValue(Channel, Color);
    }
}

bool IsRangedSearchState(ESDBEnemyState State)
{
    return State == ESDBEnemyState::WatchingLastSeen || State == ESDBEnemyState::Investigating ||
        State == ESDBEnemyState::Searching;
}

bool ReachedInvestigationPoint(const FVector& Position, const FVector& Goal)
{
    return FVector::DistSquared2D(Position, Goal) <= FMath::Square(InvestigationRadius + 10.f) &&
        FMath::Abs(Position.Z - Goal.Z) <= 130.0;
}
}

USDBEnemyComponent::USDBEnemyComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.TickInterval = 0.1f;
}

#if !UE_BUILD_SHIPPING
static FAutoConsoleCommandWithWorld GroupFightCommand(
    TEXT("sdb.Fight.Group"), TEXT("Spawn three unarmed sparring opponents around the player."),
    FConsoleCommandWithWorldDelegate::CreateStatic(&USDBEnemyComponent::SpawnSparringGroup));

void USDBEnemyComponent::SpawnSparringGroup(UWorld* World)
{
    if (!World || !World->IsGameWorld()) return;
    auto* PC = Cast<ASDBPlayerController>(World->GetFirstPlayerController());
    if (!PC || !PC->GetPawn() || !PC->Weapons || !PC->CanUseOnFootActions()) return;
    APawn& Pawn = *PC->GetPawn();
    for (double Angle : {180., -60., 60.})
    {
        const FRotator Facing(0., PC->GetControlRotation().Yaw + Angle + 180., 0.);
        const FVector Position = Pawn.GetActorLocation() - Facing.Vector() * 145.;
        SpawnNPC(Pawn, FTransform(Facing, Position), *PC->Weapons, ELoadout::Unarmed, ERole::Enemy);
    }
}
#endif

void USDBEnemyComponent::SpawnFromMarkers(const APawn& TemplatePawn, const USDBWeaponComponent& PlayerWeapons)
{
    UWorld* World = TemplatePawn.GetWorld();
    for (TActorIterator<ATargetPoint> It(World); It; ++It)
    {
        const bool bRifleEnemy = It->ActorHasTag(RifleEnemyStartTag);
        const bool bPistolEnemy = It->ActorHasTag(PistolEnemyStartTag);
        if (!bRifleEnemy && !bPistolEnemy && !It->ActorHasTag(EnemyStartTag)) continue;

        const auto Loadout = bPistolEnemy ? ELoadout::Pistol : (bRifleEnemy ? ELoadout::Rifle : ELoadout::Unarmed);
        if (!SpawnNPC(TemplatePawn, It->GetActorTransform(), PlayerWeapons, Loadout, ERole::Enemy))
            UE_LOG(LogTemp, Warning, TEXT("SDB enemy could not spawn at %s"), *It->GetName());
    }
}

USDBEnemyComponent* USDBEnemyComponent::SpawnOfficer(const APawn& Player, const FTransform& Transform,
    const USDBWeaponComponent& PlayerWeapons, ESDBWantedLevel Level, bool bDriver)
{
    const auto Loadout = Level == ESDBWantedLevel::Lethal ? ELoadout::Pistol : ELoadout::Unarmed;
    return SpawnNPC(Player, Transform, PlayerWeapons, Loadout, ERole::Officer, bDriver);
}

USDBEnemyComponent* USDBEnemyComponent::SpawnRival(const APawn& Player, const FTransform& Transform,
    const USDBWeaponComponent& PlayerWeapons, bool bDriver)
{
    return SpawnNPC(Player, Transform, PlayerWeapons, bDriver ? ELoadout::Unarmed : ELoadout::Pistol, ERole::Enemy, bDriver);
}

USDBEnemyComponent* USDBEnemyComponent::SpawnHideoutGuard(const APawn& Player, const FTransform& Transform,
    const USDBWeaponComponent& PlayerWeapons, bool bHasFirearms, bool bRifle)
{
    const ELoadout Loadout = bRifle ? ELoadout::Rifle : bHasFirearms ? ELoadout::Pistol : ELoadout::Unarmed;
    return SpawnNPC(Player, Transform, PlayerWeapons, Loadout, ERole::Gang);
}

USDBEnemyComponent* USDBEnemyComponent::SpawnNPC(const APawn& TemplatePawn, const FTransform& Transform,
    const USDBWeaponComponent& PlayerWeapons, ELoadout Loadout, ERole Role, bool bDriver)
{
    const bool bOfficer = Role == ERole::Officer;
    USDBWeaponDefinition* Asset = nullptr;
    if (Loadout != ELoadout::Unarmed)
    {
        Asset = FindLoadout(PlayerWeapons, Loadout == ELoadout::Pistol ? ESDBWeaponType::Pistol : ESDBWeaponType::Rifle);
        if (!Asset) return nullptr;
    }
    FActorSpawnParameters Spawn;
    // Keep foot officers at the exact location that passed the camera test.
    Spawn.SpawnCollisionHandlingOverride = bOfficer && !bDriver
        ? ESpawnActorCollisionHandlingMethod::DontSpawnIfColliding
        : ESpawnActorCollisionHandlingMethod::AdjustIfPossibleButDontSpawnIfColliding;
    if (bOfficer && bDriver)
    {
        // Dispatch creates the visible render proxies only when the seat is ready.
        Spawn.CustomPreSpawnInitialization = [](AActor* Rider) { Rider->SetActorHiddenInGame(true); };
    }
    UClass* PawnClass = bOfficer ? USDBNPCComponent::PolicePawnClass(TemplatePawn) : TemplatePawn.GetClass();
    APawn* Pawn = TemplatePawn.GetWorld()->SpawnActor<APawn>(PawnClass, Transform, Spawn);
    if (!Pawn) return nullptr;
    if (bOfficer) Pawn->Tags.AddUnique(TEXT("SDB.Police"));
    USDBEnemyComponent* Component = NewObject<USDBEnemyComponent>(Pawn);
    Component->bPolice = bOfficer;
    Component->bGang = Role == ERole::Gang;
    Component->bPatrolDriver = bDriver;
    if (bDriver)
    {
        Component->SetAutoActivate(false);
        Component->PrimaryComponentTick.bStartWithTickEnabled = false;
    }
    Component->CombatOverlayClass = PlayerWeapons.OverlayClass;
    Component->WeaponDefinition = Asset;
    Pawn->AddInstanceComponent(Component);
    Component->RegisterComponent();
    if (Role == ERole::Gang && IsValid(Pawn))
    {
        USDBNPCComponent::Install(*Pawn, ESDBNPCGroup::Gang, USDBWeaponOverlayAnimInstance::FindCharacterMesh(*Pawn));
        Component->CommandWalk(Component->Home);
    }
    if (bOfficer && IsValid(Pawn))
    {
        auto* Source = USDBWeaponOverlayAnimInstance::FindCharacterMesh(*Pawn);
        if (Source && PawnClass != TemplatePawn.GetClass())
        {
            // Match the original player's hidden driver and outfit shadow settings.
            Source->SetHiddenInGame(true);
            Source->SetCastShadow(false);
        }
        USDBNPCComponent::Install(*Pawn, ESDBNPCGroup::Police, Source, bDriver);
    }
    if (bDriver && IsValid(Pawn)) Component->SetComponentTickEnabled(false);
    return IsValid(Pawn) ? Component : nullptr;
}

void USDBEnemyComponent::ResumeFootPursuit()
{
    if (!bPatrolDriver || State == ESDBEnemyState::Defeated || !IsValid(AI)) return;
    bPatrolDriver = false;
    Home = GetOwner()->GetActorLocation();
    if (IsArmedEnemy() && !RangedWeapon) EquipRangedWeapon(*CastChecked<APawn>(GetOwner()));
    Activate(true);
}

void USDBEnemyComponent::PursueHideout(const FVector& Lead)
{
    if (!HideoutLead)
    {
        WalkCommand.Reset();
        NextDecision = NextMoveAt = 0.;
        DirectVelocity = FVector::ZeroVector;
        if (IsValid(AI)) AI->StopMovement();
    }
    HideoutLead = Lead;
}

void USDBEnemyComponent::CommandWalk(const FVector& Point)
{
    HideoutLead.Reset();
    AdvanceUntil = 0.;
    if (!WalkCommand.IsSet())
    {
        LeaveCover();
        ClearAttackFocus();
        Target.Reset();
        NextMoveAt = 0.;
    }
    WalkCommand = Point;
}

void USDBEnemyComponent::SetVehicleMode(bool Seated)
{
    if (State==ESDBEnemyState::Defeated || !IsValid(AI)) return;
    if (auto* Profile = GetOwner()->FindComponentByClass<USDBNPCComponent>()) Profile->SetSeated(Seated);
    WalkCommand.Reset();
    FlankUntil = NextFlank = 0.;
    LeaveCover();
    DirectVelocity = FVector::ZeroVector;
    AI->StopMovement();
    if (Seated)
    {
        ClearAttackFocus();
        Target.Reset();
        bPatrolDriver = true;
        SetComponentTickEnabled(false);
    }
    else
    {
        ResumeFootPursuit();
        SetComponentTickEnabled(true);
        State = ESDBEnemyState::Idle;
        NextMoveAt = 0.;
    }
}

void USDBEnemyComponent::AuthorizePistol(const USDBWeaponComponent& PlayerWeapons)
{
    if (!bPolice || IsArmedEnemy() || !IsValid(AI) || State == ESDBEnemyState::Defeated) return;
    WeaponDefinition = FindLoadout(PlayerWeapons, ESDBWeaponType::Pistol);
    if (WeaponDefinition) EquipRangedWeapon(*CastChecked<APawn>(GetOwner()));
}

void USDBEnemyComponent::BeginPlay()
{
    Super::BeginPlay();
    APawn* Pawn = CastChecked<APawn>(GetOwner());
    AI = Cast<AAIController>(Pawn->GetController());
    if (!AI)
    {
        AI = GetWorld()->SpawnActor<AAIController>();
        if (AI) AI->Possess(Pawn);
    }
    if (!AI || AI->GetPawn() != Pawn)
    {
        UE_LOG(LogTemp, Warning, TEXT("SDB enemy could not acquire AI for %s"), *Pawn->GetName());
        Pawn->Destroy();
        return;
    }

    Home = Pawn->GetActorLocation();
    if (bPolice)
    {
        // AI officers never use the player's camera rigs. In particular the
        // boom otherwise sweeps for camera obstructions even inside a sedan.
        for (auto* Part : Pawn->GetComponents())
            if (Part && (Part->IsA<UCameraComponent>() || Part->IsA<USpringArmComponent>() ||
                         Part->GetFName() == TEXT("GameplayCamera")))
                Part->SetComponentTickEnabled(false);

        // NavMover consumes direct requests every frame on streets without a navmesh.
        SetComponentTickInterval(0.f);
    }
    if (bGang) SetComponentTickInterval(0.f);
    if (bPolice || bGang || !IsArmedEnemy())
    {
        // Equip snapshots Mover input producers. Install gang jogging first.
        if (UMoverComponent* Mover = Pawn->FindComponentByClass<UMoverComponent>())
        {
            const int32 Index = Mover->InputProducers.IndexOfByKey(Pawn);
            if (Index != INDEX_NONE && !Mover->InputProducers.Contains(this))
            {
                Mover->InputProducers[Index] = this;
                bWrapsPawnInput = true;
            }
        }
    }
    SDBPawnNavigation::ConfigureMover(*Pawn);
    USDBHealthComponent* Health = USDBHealthComponent::FindOrAdd(*Pawn);
    Health->ConfigureNpcHitDetection();
    Health->ConfigureHitReaction(CombatOverlayClass);
    Health->OnHealthChanged.AddUObject(this, &ThisClass::HandleHealthChanged);
    if (IsArmedEnemy() && !bPatrolDriver) EquipRangedWeapon(*Pawn);
    TInlineComponentArray<USkeletalMeshComponent*> Meshes(Pawn, bPolice);
    for (USkeletalMeshComponent* Mesh : Meshes)
    {
        for (int32 Slot = 0; Slot < Mesh->GetNumMaterials(); ++Slot)
        {
            UMaterialInterface* Material = Mesh->GetMaterial(Slot);
            if (bPolice && Mesh->GetOwner() != Pawn)
            {
                if (Material) TintPoliceClothing(*Mesh, Slot, *Material);
                continue;
            }
            FLinearColor Color;
            if (Material && Material->GetVectorParameterValue(FMaterialParameterInfo(EnemyColorParameter), Color))
                if (UMaterialInstanceDynamic* Tint = Mesh->CreateDynamicMaterialInstance(Slot))
                    TintMaterials.Add(Tint);
        }
    }
    SetTint(GetIdleTint());
    const TCHAR* EnemyKind = bPolice ? TEXT("police") :
        (IsPistolEnemy() ? TEXT("pistol enemy") : (IsRifleEnemy() ? TEXT("rifle enemy") : TEXT("enemy")));
    UE_LOG(LogTemp, Display, TEXT("SDB %s initialized: %s"), EnemyKind, *Pawn->GetName());
}

void USDBEnemyComponent::ProduceInput_Implementation(int32 SimTimeMs, FMoverInputCmdContext& InputCmdResult)
{
    AActor* Pawn = GetOwner();
    if (!bWrapsPawnInput || !IsValid(Pawn)) return;

    // GASP normalizes NavMover velocity. Get_Gait instead reads the analog amount
    // from IA_Move, which is zero for AI. Use the sample's run (jog) gait only
    // while producing moving pursuit input, then restore the pawn's own value.
    if ((bPolice || bGang) && !bPatrolDriver && State == ESDBEnemyState::Pursuing && IsValid(AI) &&
        (!DirectVelocity.IsNearlyZero() || AI->GetMoveStatus() == EPathFollowingStatus::Moving))
    {
        if (const auto* Amount = FindFProperty<FDoubleProperty>(Pawn->GetClass(), TEXT("SmoothedAnalogInputAmount")))
        {
            TGuardValue<double> Jog(*Amount->ContainerPtrToValuePtr<double>(Pawn), 1.0);
            if (bPolice && !WalkCommand.IsSet() && Target.IsValid() &&
                FVector::DistSquared2D(Pawn->GetActorLocation(),Target->GetActorLocation()) > FMath::Square(650.))
            {
                auto* StateProperty = FindFProperty<FStructProperty>(Pawn->GetClass(), TEXT("PlayerInputState"));
                if (!StateProperty) StateProperty = FindFProperty<FStructProperty>(Pawn->GetClass(), TEXT("CharacterInputState"));
                if (StateProperty)
                {
                    for (TFieldIterator<FBoolProperty> Field(StateProperty->Struct); Field; ++Field)
                    {
                        if (!Field->GetName().StartsWith(TEXT("WantsToSprint_"))) continue;
                        void* Data = StateProperty->ContainerPtrToValuePtr<void>(Pawn);
                        const bool Original = Field->GetPropertyValue_InContainer(Data);
                        Field->SetPropertyValue_InContainer(Data,true);
                        IMoverInputProducerInterface::Execute_ProduceInput(Pawn, SimTimeMs, InputCmdResult);
                        Field->SetPropertyValue_InContainer(Data, Original);
                        return;
                    }
                }
            }
            IMoverInputProducerInterface::Execute_ProduceInput(Pawn, SimTimeMs, InputCmdResult);
            return;
        }
    }
    IMoverInputProducerInterface::Execute_ProduceInput(Pawn, SimTimeMs, InputCmdResult);
    // Stopped GASP pawns otherwise keep the last navigation heading while waiting to strike.
    if (bPolice || bPatrolDriver || IsArmedEnemy() || !Target.IsValid() || !IsValid(AI) ||
        AI->GetFocusActor() != Target.Get()) return;
    auto* Inputs = InputCmdResult.InputCollection.FindMutableDataByType<FCharacterDefaultInputs>();
    if (!Inputs) return;
    FVector Facing = (Target->GetActorLocation() - Pawn->GetActorLocation()).GetSafeNormal2D();
    if (Inputs->bUsingMovementBase && Inputs->MovementBase)
    {
        FVector Local;
        if (UBasedMovementUtils::TransformWorldDirectionToBased(Inputs->MovementBase, Inputs->MovementBaseBoneName, Facing, Local))
            Facing = Local;
    }
    Inputs->OrientationIntent = Facing;
}

void USDBEnemyComponent::EndPlay(const EEndPlayReason::Type Reason)
{
    GetWorld()->GetTimerManager().ClearTimer(HitFlashTimer);
    if (Reason == EEndPlayReason::Destroyed && IsValid(AI)) AI->Destroy();
    if (bWrapsPawnInput)
    {
        if (UMoverComponent* Mover = GetOwner()->FindComponentByClass<UMoverComponent>())
        {
            const int32 Index = Mover->InputProducers.IndexOfByKey(this);
            if (Index != INDEX_NONE) Mover->InputProducers[Index] = GetOwner();
        }
        bWrapsPawnInput = false;
    }
    Super::EndPlay(Reason);
}

void USDBEnemyComponent::SetTint(const FLinearColor& Color) const
{
    for (UMaterialInstanceDynamic* Material : TintMaterials)
        Material->SetVectorParameterValue(EnemyColorParameter, Color);
}

bool USDBEnemyComponent::IsRifleEnemy() const
{
    return WeaponDefinition && WeaponDefinition->WeaponType == ESDBWeaponType::Rifle;
}

bool USDBEnemyComponent::IsPistolEnemy() const
{
    return WeaponDefinition && WeaponDefinition->WeaponType == ESDBWeaponType::Pistol;
}

FLinearColor USDBEnemyComponent::GetIdleTint() const
{
    if (bPolice) return FLinearColor(.04f, .28f, .95f);
    if (IsPistolEnemy()) return PistolEnemyTint;
    return IsRifleEnemy() ? RifleEnemyTint : EnemyTint;
}

void USDBEnemyComponent::EquipRangedWeapon(APawn& Pawn)
{
    RangedWeapon = NewObject<USDBWeaponComponent>(AI);
    USDBWeaponDefinition* Definition = DuplicateObject(WeaponDefinition.Get(), RangedWeapon);
    const auto& Settings = GetRangedSettings(IsPistolEnemy(), bPolice, bGang);
    Definition->Damage = Settings.Damage;
    Definition->FireInterval = Settings.FireInterval;
    Definition->MagazineSize = Settings.MagazineSize;
    Definition->StartingReserve = Settings.ReserveAmmo;
    RangedWeapon->WeaponDefinitions.Add(Definition);
    RangedWeapon->OverlayClass = CombatOverlayClass;
    AI->AddInstanceComponent(RangedWeapon);
    RangedWeapon->RegisterComponent();
    RangedWeapon->SetPawn(&Pawn);
    RangedWeapon->EquipWeapon(0);
}

bool USDBEnemyComponent::CanUseRangedWeapon() const
{
    return RangedWeapon && (RangedWeapon->GetAmmo() > 0 || RangedWeapon->GetReserveAmmo() > 0);
}

bool USDBEnemyComponent::CanRespond(const APawn& Attacker) const
{
    if (bPolice || IsArmedEnemy() || bPatrolDriver || !IsComponentTickEnabled() || !IsValid(AI) ||
        State == ESDBEnemyState::Defeated || State == ESDBEnemyState::Windup ||
        State == ESDBEnemyState::Countering || State == ESDBEnemyState::Guarding ||
        GetWorld()->GetTimeSeconds() < ResponseAfter || GetOwner()->GetAttachParentActor() ||
        USDBVehicleImpactRecoveryComponent::IsRecovering(Cast<APawn>(GetOwner()))) return false;
    const FVector Delta = Attacker.GetActorLocation() - GetOwner()->GetActorLocation();
    return Delta.SizeSquared() <= FMath::Square(MeleeAttackRange) &&
        GetOwner()->GetActorForwardVector().Dot(Delta.GetSafeNormal2D()) >= .35 && CanSee(Attacker);
}

void USDBEnemyComponent::AnticipateStrike(APawn& Attacker, bool bKick)
{
    const double Now = GetWorld()->GetTimeSeconds();
    if (Now < NextDefense || (!bKick && Now < GuardAfter) ||
        State == ESDBEnemyState::Evading || !CanRespond(Attacker)) return;
    AI->StopMovement();
    DirectVelocity = FVector::ZeroVector;
    AI->SetFocus(&Attacker);
    Target = &Attacker;
    NextDefense = Now + 1.05;
    State = bKick ? ESDBEnemyState::Evading : ESDBEnemyState::Guarding;
    ActionEndsAt = Now + (bKick ? .60 : .55);
    auto* Fight = USDBFightComponent::FindOrAdd(*CastChecked<APawn>(GetOwner()));
    if (bKick)
    {
        bStepRight = !bStepRight;
        const FVector Facing = (Attacker.GetActorLocation() - GetOwner()->GetActorLocation()).GetSafeNormal2D();
        Fight->PlayEnemyMove(ESDBFightMove::Dodge, Facing.RotateAngleAxis(bStepRight ? 90.f : -90.f, FVector::UpVector) * 42.);
    }
    else Fight->PlayEnemyMove(ESDBFightMove::Guard);
}

float USDBEnemyComponent::DefendStrike(const APawn& Attacker, float Damage) const
{
    const double Now = GetWorld()->GetTimeSeconds();
    if (Target.Get() != &Attacker || Now > ActionEndsAt) return Damage;
    if (State == ESDBEnemyState::Evading && Now >= ActionEndsAt - .54 && Now <= ActionEndsAt - .14) return 0.f;
    const FVector Incoming = (Attacker.GetActorLocation() - GetOwner()->GetActorLocation()).GetSafeNormal2D();
    if (State == ESDBEnemyState::Guarding && Incoming.Dot(GetOwner()->GetActorForwardVector()) >= .35)
        return Damage * .2f;
    return Damage;
}

void USDBEnemyComponent::PunishMiss(APawn& Attacker)
{
    if (CanRespond(Attacker)) BeginMelee(Attacker, true);
}

void USDBEnemyComponent::BeginMelee(APawn& Player, bool bCounter)
{
    AI->StopMovement();
    DirectVelocity = FVector::ZeroVector;
    AI->SetFocus(&Player);
    Target = &Player;
    APawn& Self = *CastChecked<APawn>(GetOwner());
    const double Contact = GetWorld()->GetTimeSeconds() + (bCounter ? .46 * 17 / 32 : WindupTime);
    const auto* PC = Cast<ASDBPlayerController>(Player.GetController());
    if (PC && PC->Fight && !PC->Fight->TryBeginStrike(Self, Contact, bCounter))
    {
        if (!bCounter) USDBFightComponent::FindOrAdd(Self)->HoldEnemyStance();
        return;
    }
    State = bCounter ? ESDBEnemyState::Countering : ESDBEnemyState::Windup;
    ActionEndsAt = Contact;
    USDBFightComponent::FindOrAdd(Self)->PlayEnemyMove(
        bCounter ? ESDBFightMove::Counter : ESDBFightMove::Hook);
    SetTint(WindupTint);
}

void USDBEnemyComponent::ReactToStrike(bool bCounter)
{
    if (State == ESDBEnemyState::Defeated || !IsValid(AI)) return;
    if (!IsArmedEnemy() && !bPolice)
    {
        AI->StopMovement();
        DirectVelocity = FVector::ZeroVector;
        const double Now = GetWorld()->GetTimeSeconds();
        // Leave a gap for quick combinations. A longer kick telegraphs the sidestep sooner.
        ResponseAfter = Now + (bCounter ? .75 : .20);
        GuardAfter = Now + .34;
        FinishAttack(Now, bCounter ? .75 : .48);
    }
    USDBFightComponent::FindOrAdd(*CastChecked<APawn>(GetOwner()))->PlayEnemyMove(ESDBFightMove::Hit);
}

void USDBEnemyComponent::HandleHealthChanged(float NewHealth)
{
    FTimerManager& Timers = GetWorld()->GetTimerManager();
    Timers.ClearTimer(HitFlashTimer);
    if (NewHealth <= 0.0f)
    {
        State = ESDBEnemyState::Defeated;
        CoverActor.Reset();
        Target.Reset();
        if (IsValid(AI))
        {
            AI->StopMovement();
            AI->ClearFocus(EAIFocusPriority::Gameplay);
        }
        if (RangedWeapon) RangedWeapon->SetPawn(nullptr);
        SetComponentTickEnabled(false);
        SetTint(FLinearColor(0.14f, 0.14f, 0.14f));
        return;
    }
    SetTint(FLinearColor::White);
    Timers.SetTimer(HitFlashTimer, FTimerDelegate::CreateWeakLambda(this, [this]
    {
        SetTint(State == ESDBEnemyState::Windup ? WindupTint : GetIdleTint());
    }), 0.12f, false);
}

bool USDBEnemyComponent::CanSee(const APawn& Other) const
{
    FCollisionQueryParams Params(SCENE_QUERY_STAT(SDBEnemySight), false, GetOwner());
    if ((bPolice || bGang) && Other.GetAttachParentActor()) Params.AddIgnoredActor(Other.GetAttachParentActor());
    FHitResult Hit;
    return !GetWorld()->LineTraceSingleByChannel(Hit, GetOwner()->GetActorLocation() + EyeHeight,
        Other.GetActorLocation() + EyeHeight, ECC_Visibility, Params) || Hit.GetActor() == &Other;
}

USDBEnemyComponent::FRangedExposure USDBEnemyComponent::SampleRangedExposure(
    const APawn& Other, const FVector& Origin, bool bSightOnly) const
{
    const auto* Mesh = USDBWeaponOverlayAnimInstance::FindCharacterMesh(Other);
    FRangedExposure Result;
    int32 Samples = 0;
    int32 Visible = 0;
    for (const FName Bone : RangedTargetBones)
    {
        if (!Mesh || Mesh->GetBoneIndex(Bone) == INDEX_NONE) continue;
        ++Samples;
        const FVector Point = Mesh->GetSocketLocation(Bone);
        const FHitResult Hit = USDBVehicleDamageComponent::TraceWeapon(this, Origin, Point, GetOwner(), &Other);
        if (Hit.bBlockingHit) continue;
        if (bSightOnly) return {Point, 1.0};
        if (Visible++ == 0) Result.AimPoint = Point;
    }
    if (Samples == 0)
    {
        const FVector Point = Other.GetActorLocation() + RangedAimHeight;
        if (!USDBVehicleDamageComponent::TraceWeapon(this, Origin, Point, GetOwner(), &Other).bBlockingHit)
            return {Point, 1.0};
        return Result;
    }
    Result.Fraction = static_cast<double>(Visible) / Samples;
    return Result;
}

double USDBEnemyComponent::GetRangedAimError(const APawn& Other, const FRangedExposure& Shot) const
{
    const FVector Origin = RangedWeapon->GetAIMuzzleLocation();
    const FVector SightDirection = (Shot.AimPoint - Origin).GetSafeNormal2D();
    const UMoverComponent* Mover = Other.FindComponentByClass<UMoverComponent>();
    const FVector Velocity = Mover ? Mover->GetVelocity() : Other.GetVelocity();
    const double CrossSpeed = FMath::Abs(FVector::CrossProduct(Velocity, SightDirection).Z);
    const double TrackingSpeed = 0.35 * Velocity.Size2D() + 0.65 * CrossSpeed;
    const double MovementError = 52.0 * FMath::SmoothStep(85.0, 590.0, TrackingSpeed);
    const auto& Settings = GetRangedSettings(IsPistolEnemy(), bPolice, bGang);
    const double DistanceError = FMath::Lerp(Settings.NearAimError, Settings.FarAimError,
        FMath::SmoothStep(200.0, static_cast<double>(Settings.AttackRange), FVector::Dist(Origin, Shot.AimPoint)));
    const double OcclusionError = 72.0 * (1.0 - Shot.Fraction);
    const double SlideError = Mover && Mover->GetMovementModeName() == GASPModeSliding ? 33.0 : 0.0;
    return DistanceError + MovementError + OcclusionError + SlideError;
}

void USDBEnemyComponent::ClearAttackFocus()
{
    AI->ClearFocus(EAIFocusPriority::Gameplay);
    if (RangedWeapon) RangedWeapon->SetAITarget(nullptr);
}

void USDBEnemyComponent::AimAtLocation(const FVector& Location)
{
    AI->SetFocalPoint(Location);
    RangedWeapon->SetAIAimPoint(Location);
}

void USDBEnemyComponent::StartReturning()
{
    LeaveCover();
    Target.Reset();
    BurstShotsRemaining = 0;
    AI->StopMovement();
    ClearAttackFocus();
    SetTint(GetIdleTint());
    State = ESDBEnemyState::Returning;
    NextMoveAt = 0.0;
}

void USDBEnemyComponent::BeginSearch(const FVector& Center, double Now)
{
    const FVector Forward = GetOwner()->GetActorForwardVector().GetSafeNormal2D();
    const FVector Right = FVector::CrossProduct(FVector::UpVector, Forward);
    SearchPoints = {Center + Forward * 270.0, Center + Right * 240.0, Center - Right * 240.0};
    NextSearchPoint = 0;
    State = ESDBEnemyState::Searching;
    AdvanceSearch(Now);
}

void USDBEnemyComponent::AdvanceSearch(double Now)
{
    AI->StopMovement();
    ClearAttackFocus();
    bLookingAround = false;
    const auto* Nav = UNavigationSystemV1::GetCurrent(GetWorld());
    while (Nav && SearchPoints.IsValidIndex(NextSearchPoint))
    {
        const FVector Candidate = SearchPoints[NextSearchPoint++];
        FNavLocation OnNav;
        if (Nav->ProjectPointToNavigation(Candidate, OnNav, FVector(100.0, 100.0, 180.0)) &&
            !ReachedInvestigationPoint(GetOwner()->GetActorLocation(), OnNav.Location) &&
            SDBPawnNavigation::RequestMove(*AI, OnNav.Location, InvestigationRadius))
        {
            InvestigationGoal = OnNav.Location;
            ActionEndsAt = Now + SearchMoveTimeout;
            return;
        }
    }
    StartReturning();
}

void USDBEnemyComponent::UpdateRangedSearch(double Now, bool bLostBehindCover)
{
    const auto& Settings = GetRangedSettings(IsPistolEnemy(), bPolice, bGang);
    const FVector Position = GetOwner()->GetActorLocation();
    if (!IsRangedSearchState(State))
    {
        AI->StopMovement();
        BurstShotsRemaining = 0;
        State = ESDBEnemyState::WatchingLastSeen;
        ActionEndsAt = 0.0;
        CoverShotsRemaining = bLostBehindCover &&
            FVector::DistSquared(Position, LastSeenPosition) <= FMath::Square(Settings.AttackRange) ? Settings.CoverShots : 0;
        NextCoverShotAt = Now + CoverFireDelay;
        CoverFireEndsAt = Now + CoverFireDuration;
        SetTint(GetIdleTint());
        AimAtLocation(LastSeenAimPoint);
    }

    if (State == ESDBEnemyState::WatchingLastSeen)
    {
        if (ActionEndsAt == 0.0 && RangedWeapon->WeaponState == ESDBWeaponState::Ready)
            ActionEndsAt = Now + FMath::FRandRange(WatchMinSeconds, WatchMaxSeconds);
        if (RangedWeapon->WeaponState == ESDBWeaponState::Ready &&
            RangedWeapon->GetAmmo() == 0 && RangedWeapon->GetReserveAmmo() > 0)
            RangedWeapon->Reload();
        if (!bLostBehindCover) CoverShotsRemaining = 0;
        if (CoverShotsRemaining > 0 && Now >= NextCoverShotAt && Now < CoverFireEndsAt &&
            RangedWeapon->TryFireAIShot(CoverAimError))
        {
            --CoverShotsRemaining;
            NextCoverShotAt = Now + Settings.CoverFireInterval;
        }
        if (ActionEndsAt == 0.0 || Now < ActionEndsAt) return;

        ClearAttackFocus();
        const auto* Nav = UNavigationSystemV1::GetCurrent(GetWorld());
        FNavLocation OnNav;
        if (!Nav || !Nav->ProjectPointToNavigation(LastSeenPosition, OnNav, FVector(150.0, 150.0, 300.0)))
        {
            BeginSearch(Position, Now);
            return;
        }
        InvestigationGoal = OnNav.Location;
        if (ReachedInvestigationPoint(Position, InvestigationGoal))
            BeginSearch(InvestigationGoal, Now);
        else if (SDBPawnNavigation::RequestMove(*AI, InvestigationGoal, InvestigationRadius))
        {
            State = ESDBEnemyState::Investigating;
            ActionEndsAt = Now + InvestigationTimeout;
        }
        else
            BeginSearch(Position, Now);
        return;
    }

    if (State == ESDBEnemyState::Investigating)
    {
        if (ReachedInvestigationPoint(Position, InvestigationGoal)) BeginSearch(InvestigationGoal, Now);
        else if (Now >= ActionEndsAt || AI->GetMoveStatus() == EPathFollowingStatus::Idle) BeginSearch(Position, Now);
        return;
    }

    if (!bLookingAround && ReachedInvestigationPoint(Position, InvestigationGoal))
    {
        AI->StopMovement();
        AimAtLocation(Position + GetOwner()->GetActorForwardVector() * 350.0 + RangedAimHeight);
        bLookingAround = true;
        ActionEndsAt = Now + LookAroundSeconds;
    }
    else if (Now >= ActionEndsAt || (!bLookingAround && AI->GetMoveStatus() == EPathFollowingStatus::Idle))
        AdvanceSearch(Now);
}

void USDBEnemyComponent::FinishAttack(double Now, double Recovery, bool bKeepAim)
{
    BurstShotsRemaining = 0;
    State = ESDBEnemyState::Recovering;
    ActionEndsAt = Now + Recovery;
    if (!bKeepAim) ClearAttackFocus();
    SetTint(GetIdleTint());
}

void USDBEnemyComponent::BeginRangedAttack(APawn& Player, const FVector& AimPoint, double Now)
{
    const auto& Settings = GetRangedSettings(IsPistolEnemy(), bPolice, bGang);
    const double Windup = RangedWeapon->IsAiming() ? Settings.FollowUpWindupSeconds : Settings.WindupSeconds;
    AI->StopMovement();
    AI->SetFocus(&Player);
    RangedWeapon->SetAITarget(&Player, AimPoint);
    BurstShotsRemaining = Settings.ShotsPerAttack;
    State = ESDBEnemyState::Windup;
    ActionEndsAt = Now + Windup;
    BurstExpiresAt = ActionEndsAt + RangedAttackTimeout;
    SetTint(WindupTint);
}

bool USDBEnemyComponent::FireRangedShot(const APawn& Player, double Now)
{
    if (!bPolice) return RangedWeapon->TryFireAIShot(AimErrorRadius);
    const auto* PC = Cast<ASDBPlayerController>(Player.GetController());
    return PC && PC->Wanted && PC->Wanted->FirePoliceShot(*RangedWeapon, AimErrorRadius, Now);
}

void USDBEnemyComponent::UpdateRangedAttack(APawn* Player, const TOptional<FRangedExposure>& Shot, double Now)
{
    if (!Player || !Shot.IsSet() || RangedWeapon->GetAmmo() <= 0)
    {
        FinishAttack(Now, .25);
        return;
    }
    const auto& Settings = GetRangedSettings(IsPistolEnemy(), bPolice, bGang);
    if (Now >= BurstExpiresAt)
    {
        const bool bCouldNotFire = BurstShotsRemaining == Settings.ShotsPerAttack;
        FinishAttack(Now, Settings.RecoverySeconds);
        if (bCouldNotFire) MoveTowards(LastSeenPosition, 65.0f, Now);
        return;
    }
    RangedWeapon->SetAITarget(Player, Shot.GetValue().AimPoint);
    if (Now < ActionEndsAt || !FireRangedShot(*Player, Now)) return;
    SetTint(GetIdleTint());
    State = ESDBEnemyState::Firing;
    if (--BurstShotsRemaining == 0 || RangedWeapon->GetAmmo() == 0)
    {
        const bool bAdvance = HideoutLead.IsSet() && RangedWeapon->GetAmmo() > 0 &&
            FVector::DistSquared2D(GetOwner()->GetActorLocation(), Player->GetActorLocation()) >
            FMath::Square(IsPistolEnemy() ? 1600. : 2800.);
        // Break aim between volleys. Leave room for the pistol group to close first.
        AdvanceUntil = bAdvance ? Now + FMath::FRandRange(1.3f, 2.f) : 0.;
        FinishAttack(Now, Settings.RecoverySeconds, !bAdvance && RangedWeapon->GetAmmo() > 0);
    }
}

void USDBEnemyComponent::MoveTowards(const FVector& Goal, float AcceptanceRadius, double Now)
{
    if (Now < NextMoveAt) return;
    NextMoveAt = Now + 0.35;
    if (AI->GetMoveStatus() == EPathFollowingStatus::Idle || FVector::DistSquared(LastMoveGoal, Goal) > FMath::Square(80.0f))
    {
        if (!SDBPawnNavigation::RequestMove(*AI, Goal, AcceptanceRadius)) AI->StopMovement();
        LastMoveGoal = Goal;
    }
}

void USDBEnemyComponent::FollowPoliceLead(const FVector& Goal, double Now, ESDBWantedLevel Level, bool bRestrain)
{
    const FVector Position = GetOwner()->GetActorLocation();
    const FVector Delta = Goal - Position;
    if (State != ESDBEnemyState::Pursuing)
    {
        BurstShotsRemaining = 0;
        ClearAttackFocus();
        SetTint(GetIdleTint());
        State = ESDBEnemyState::Pursuing;
        NextMoveAt = 0.;
    }
    if (Delta.Size2D() < 105.)
    {
        AI->StopMovement();
        DirectVelocity = FVector::ZeroVector;
        NextMoveAt = 0.;
        return;
    }
    if (bRestrain && Delta.Size2D() < 235.)
    {
        // Brake on the approach, before the capsule can run over the subject.
        AI->StopMovement();
        DirectVelocity = Delta.GetSafeNormal2D() * FMath::Clamp((Delta.Size2D()-80.)*2.8,80.,320.);
        NextMoveAt = 0.;
        return;
    }
    if (Now < NextMoveAt) return;
    NextMoveAt = Now + .2;
    if (AI->GetMoveStatus() != EPathFollowingStatus::Idle &&
        FVector::DistSquared2D(LastMoveGoal, Goal) < FMath::Square(80.)) return;
    LastMoveGoal = Goal;
    DirectVelocity = FVector::ZeroVector;
    if (SDBPawnNavigation::RequestMove(*AI, Goal, bRestrain ? 38.f : 85.f)) return;
    AI->StopMovement();

    // Streamed streets may have no Recast data. Steer locally through the same GASP input.
    FCollisionQueryParams Query(SCENE_QUERY_STAT(SDBPoliceWalk), false, GetOwner());
    if (Target.IsValid()) Query.AddIgnoredActor(Target.Get());
    const FVector Forward = Delta.GetSafeNormal2D();
    const double Step = FMath::Min(180., Delta.Size2D());
    for (double Angle : {0., 40., -40., 75., -75., 100., -100.})
    {
        const FVector Heading = Forward.RotateAngleAxis(Angle, FVector::UpVector);
        const FVector End = Position + Heading * Step;
        if (GetWorld()->SweepTestByChannel(Position, End, FQuat::Identity, ECC_Pawn,
            FCollisionShape::MakeCapsule(32.f, 57.f), Query)) continue;
        FHitResult Floor;
        if (!GetWorld()->LineTraceSingleByObjectType(Floor, End, End - FVector(0, 0, 165),
            FCollisionObjectQueryParams(ECC_WorldStatic), Query) || Floor.ImpactNormal.Z < .7) continue;
        const double Speed = Level == ESDBWantedLevel::Arrest ? 510. : 620.;
        DirectVelocity = Heading * FMath::Min(Speed, Delta.Size2D() * 3.);
        break;
    }
}

bool USDBEnemyComponent::FlankOnFoot(const FVector& Position, const FVector& Lead, double Now)
{
    // The first officer pins. Partners bound left/right, then hold to shoot.
    // Lock the angle for one move so the goal cannot orbit a stationary target.
    const FVector Away = Position - Lead;
    if (PoliceSlot == 0 || Away.SizeSquared2D() < FMath::Square(550.) ||
        Away.SizeSquared2D() > FMath::Square(2450.) ||
        State == ESDBEnemyState::Windup || State == ESDBEnemyState::Firing ||
        (State == ESDBEnemyState::Recovering && Now < ActionEndsAt)) return false;
    if (Now >= NextFlank)
    {
        const double Angle = (PoliceSlot % 2 ? 1. : -1.) * (PoliceSlot <= 2 ? 32. : 49.);
        FlankOffset = Away.GetSafeNormal2D().RotateAngleAxis(Angle, FVector::UpVector) *
            (PoliceSlot <= 2 ? 950. : 1340.);
        FlankUntil = Now + 2.6;
        NextFlank = Now + 7. + PoliceSlot * .45;
    }
    if (Now >= FlankUntil) return false;
    if (FVector::DistSquared2D(Away, FlankOffset) < FMath::Square(140.))
    {
        FlankUntil = 0.;
        AI->StopMovement();
        return false;
    }
    FollowPoliceLead(Lead + FlankOffset, Now, ESDBWantedLevel::Lethal);
    return true;
}

void USDBEnemyComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* TickFunction)
{
    Super::TickComponent(DeltaTime, TickType, TickFunction);
    if (!IsValid(AI)) return;
    const double Now = GetWorld()->GetTimeSeconds();
    if (USDBVehicleImpactRecoveryComponent::IsRecovering(Cast<APawn>(GetOwner())))
    {
        DirectVelocity = FVector::ZeroVector;
        if (State != ESDBEnemyState::Returning) StartReturning();
        return;
    }
    if (bPolice || bGang)
    {
        if (!DirectVelocity.IsNearlyZero())
        {
            if (auto* NavMover = GetOwner()->FindComponentByClass<UNavMoverComponent>())
                NavMover->RequestDirectMove(DirectVelocity, false);
        }
        if (Now < NextDecision) return;
        NextDecision = Now + .1;
    }
    if (WalkCommand.IsSet())
    {
        FollowPoliceLead(*WalkCommand, Now, ESDBWantedLevel::Arrest);
        return;
    }
    const ASDBPlayerController* PC = Cast<ASDBPlayerController>(UGameplayStatics::GetPlayerController(this, 0));
    if (bPolice && PC && PC->IsArrested())
    {
        // Hold position throughout the restraint and fade. Return on respawn.
        DirectVelocity = FVector::ZeroVector;
        AI->StopMovement();
        return;
    }
    APawn* Player = PC && !PC->IsDefeated() ? PC->GetPawn() : nullptr;
    const USDBHealthComponent* PlayerHealth = Player ? Player->FindComponentByClass<USDBHealthComponent>() : nullptr;
    if (!PlayerHealth || !PlayerHealth->IsAlive()) Player = nullptr;

    const FVector Position = GetOwner()->GetActorLocation();
    if (Target.IsStale() || (Target.IsValid() && Target.Get() != Player)) StartReturning();

    const auto& Settings = GetRangedSettings(IsPistolEnemy(), bPolice, bGang);
    const float SightRange = IsArmedEnemy() ? Settings.DetectionRange : DetectionRange;
    const double DistanceSquared = Player ? FVector::DistSquared(Position, Player->GetActorLocation()) : TNumericLimits<double>::Max();
    const bool bPursuingRaid = Player && HideoutLead.IsSet();
    const bool bCloseEnough = DistanceSquared <= FMath::Square(CanUseRangedWeapon() ? Settings.AttackRange : MeleeAttackRange);
    if (State == ESDBEnemyState::TakingCover || State == ESDBEnemyState::InCover)
    {
        if (Player && (!bPursuingRaid || bCloseEnough) && (!bPolice || (PC->Wanted && PC->Wanted->Level == ESDBWantedLevel::Lethal)) &&
            UpdateCover(*Player, Now, Settings.AttackRange, Settings.ShotsPerAttack)) return;
        LeaveCover();
    }
    const bool bAdvancing = Now < AdvanceUntil && DistanceSquared > FMath::Square(IsPistolEnemy() ? 1350. : 2450.);
    if (bPursuingRaid && (!bCloseEnough || bAdvancing))
    {
        Target = Player;
        FollowPoliceLead(*HideoutLead, Now, ESDBWantedLevel::Lethal);
        return;
    }
    if (bPolice)
    {
        if (!Player || !PC->Wanted || PC->Wanted->Level == ESDBWantedLevel::Clear)
        {
            DirectVelocity = FVector::ZeroVector;
            if (State != ESDBEnemyState::Returning) StartReturning();
            return;
        }
        // Keep delivering Mover input every frame, but distant units only
        // need five observations per second (inside the .35s contact grace).
        if (DistanceSquared > FMath::Square(2500.)) NextDecision = Now + .2;
        if (DistanceSquared <= FMath::Square(4200.) && CanSee(*Player)) PC->Wanted->Sighted(*Player);
        else
        {
            PC->Wanted->FootArrival(Position);
            FollowPoliceLead(PC->Wanted->GetFootGoal(PoliceSlot), Now, PC->Wanted->Level);
            return;
        }
        Target = Player;
        const bool Restrain = PC->Wanted->IsStunned();
        const FVector Contact = Restrain ? USDBWantedComponent::GetRestraintPoint(*Player) : Player->GetActorLocation();
        FVector Contain;
        if (DistanceSquared < FMath::Square(870.) && !Player->GetAttachParentActor() &&
            PC->Wanted->GetContainmentGoal(*this, Contact, Contain))
        {
            FollowPoliceLead(Contain, Now, PC->Wanted->Level);
            return;
        }
        if (Restrain)
        {
            FollowPoliceLead(Contact, Now, PC->Wanted->Level, true);
            return;
        }
        // Both officers need to brake before the partner runs across the muzzle.
        // Once the stun lands, the cooldown lets them close for the arrest.
        if (PC->Wanted->HoldTaserRange(Now) && DistanceSquared <= FMath::Square(USDBWantedComponent::TaserReach)
            && PC->CanUseOnFootActions())
        {
            if (DistanceSquared < FMath::Square(USDBWantedComponent::TaserClearance))
            {
                const FVector Away = (Position - Player->GetActorLocation()).GetSafeNormal2D();
                FollowPoliceLead(Position + Away * 245., Now, ESDBWantedLevel::Subdue);
                return;
            }
            DirectVelocity = FVector::ZeroVector;
            AI->StopMovement();
            NextMoveAt = 0.;
            return;
        }
        // Unarmed officers never enter the enemy melee or damage branches.
        if (IsArmedEnemy() && FlankOnFoot(Position, PC->Wanted->GetLastKnownPosition(), Now)) return;
        if (!IsArmedEnemy() || DistanceSquared > FMath::Square(Settings.AttackRange))
        {
            FollowPoliceLead(PC->Wanted->GetLastKnownPosition(), Now, PC->Wanted->Level);
            return;
        }
        DirectVelocity = FVector::ZeroVector;
    }
    FRangedExposure Sight;
    TOptional<FRangedExposure> Shot;
    bool bVisible = false;
    const bool bWithinSightRange = bPursuingRaid || (Player && DistanceSquared <= FMath::Square(SightRange));
    if (bWithinSightRange)
    {
        if (IsArmedEnemy())
        {
            Sight = SampleRangedExposure(*Player, Position + EyeHeight, true);
            bVisible = Sight.Fraction > 0.0;
            if (bVisible && CanUseRangedWeapon() && RangedWeapon->WeaponState == ESDBWeaponState::Ready &&
                DistanceSquared <= FMath::Square(Settings.AttackRange))
            {
                // During windup and recovery only the first exposed aim point
                // matters. Always sample the full silhouette on a firing tick.
                const bool bAimOnly = (bPolice || bGang) && ((State != ESDBEnemyState::Windup &&
                    State != ESDBEnemyState::Firing) || Now < ActionEndsAt || (bPolice && !PC->Wanted->CanFirePoliceShot(Now)));
                FRangedExposure Exposure = SampleRangedExposure(*Player, RangedWeapon->GetAIMuzzleLocation(), bAimOnly);
                // The shooter can see the target even if a low obstacle blocks the muzzle.
                if (Exposure.Fraction <= 0.0) Exposure.AimPoint = Sight.AimPoint;
                if ((!bPolice && !bGang) || Exposure.Fraction > 0.) Shot = Exposure;
                if (!bAimOnly && Shot) AimErrorRadius = GetRangedAimError(*Player, Exposure);
            }
        }
        else
            bVisible = CanSee(*Player);
    }
    if (!Shot) AimErrorRadius = 0.;
    if (bPursuingRaid)
    {
        AdvanceUntil = 0.;
        if (!bVisible)
        {
            FollowPoliceLead(*HideoutLead, Now, ESDBWantedLevel::Lethal);
            return;
        }
        DirectVelocity = FVector::ZeroVector;
    }
    if (bVisible)
    {
        if (IsRangedSearchState(State))
        {
            AI->StopMovement();
            ClearAttackFocus();
            State = ESDBEnemyState::Idle;
            NextMoveAt = 0.0;
        }
        if (!Target.IsValid()) NextMoveAt = 0.0;
        Target = Player;
        LastSeenAt = Now;
        LastSeenPosition = Player->GetActorLocation();
        LastSeenAimPoint = Shot.IsSet() ? Shot.GetValue().AimPoint : Sight.AimPoint;
    }
    else if (bPolice)
    {
        FollowPoliceLead(PC->Wanted->GetLastKnownPosition(), Now, PC->Wanted->Level);
        return;
    }
    else if (RangedWeapon && Target.IsValid())
    {
        UpdateRangedSearch(Now, bWithinSightRange);
        return;
    }

    if (State == ESDBEnemyState::Guarding || State == ESDBEnemyState::Evading)
    {
        if (Now < ActionEndsAt) return;
        FinishAttack(Now, .16);
        return;
    }
    if (State == ESDBEnemyState::Windup || State == ESDBEnemyState::Firing || State == ESDBEnemyState::Countering)
    {
        if (BurstShotsRemaining > 0)
        {
            UpdateRangedAttack(Player, Shot, Now);
            return;
        }
        if (Now < ActionEndsAt) return;
        const double ContactTime = ActionEndsAt;
        const bool bCounter = State == ESDBEnemyState::Countering;
        ResponseAfter = Now + .60;
        FinishAttack(Now, RecoveryTime);
        if (bVisible)
        {
            const float BaseDamage = bCounter ? 26.f : AttackDamage;
            const float Damage = PC->Fight ? PC->Fight->ReceiveStrike(*CastChecked<APawn>(GetOwner()),
                BaseDamage, ContactTime, MeleeAttackRange) : (DistanceSquared <= FMath::Square(MeleeAttackRange) ? BaseDamage : 0.f);
            if (Damage > 0.f) UGameplayStatics::ApplyDamage(Player, Damage, AI, GetOwner(), nullptr);
        }
        return;
    }
    if (State == ESDBEnemyState::Recovering && Now < ActionEndsAt)
    {
        if (RangedWeapon && RangedWeapon->IsAiming())
        {
            if (Shot.IsSet()) RangedWeapon->SetAITarget(Player, Shot.GetValue().AimPoint);
            else ClearAttackFocus();
        }
        return;
    }
    if (Target.IsValid() && RangedWeapon && RangedWeapon->WeaponState == ESDBWeaponState::Reloading) return;

    if (bVisible)
    {
        if (CanUseRangedWeapon())
        {
            // Choose a destination during the draw, before pursuit can take
            // the pawn around the obstacle and out of its cover lane.
            if (Now >= NextCoverScan && (IsPistolEnemy() || IsRifleEnemy()) &&
                (RangedWeapon->WeaponState == ESDBWeaponState::Equipping ||
                 RangedWeapon->WeaponState == ESDBWeaponState::Ready) &&
                RangedWeapon->GetAmmo() > 0 && (!bPolice || PC->Wanted->BeginCoverScan(Now)) &&
                TryTakeCover(*Player, Now, Settings.AttackRange))
                return;
            if (RangedWeapon->WeaponState == ESDBWeaponState::Ready)
            {
                if (RangedWeapon->GetAmmo() <= 0)
                {
                    AI->StopMovement();
                    RangedWeapon->Reload();
                    FinishAttack(Now, 0.0);
                    return;
                }
                if (Shot.IsSet())
                {
                    BeginRangedAttack(*Player, Shot.GetValue().AimPoint, Now);
                    return;
                }
            }
        }
        else if (!bPolice && FVector::DistSquared(Position, LastSeenPosition) <= FMath::Square(MeleeAttackRange))
        {
            BeginMelee(*Player, false);
            return;
        }
    }
    if (bPolice)
    {
        FollowPoliceLead(LastSeenPosition, Now, PC->Wanted->Level);
        return;
    }
    if (Target.IsValid() && Now - LastSeenAt <= MemoryTime)
    {
        // Use the gang's on-foot steering fallback where streamed yards have no navmesh.
        if (bGang)
        {
            FollowPoliceLead(LastSeenPosition, Now, ESDBWantedLevel::Arrest);
            return;
        }
        if (State != ESDBEnemyState::Pursuing) ClearAttackFocus();
        State = ESDBEnemyState::Pursuing;
        MoveTowards(LastSeenPosition, 65.0f, Now);
        return;
    }
    if (Target.IsValid()) StartReturning();
    if (bGang && !IsArmedEnemy())
    {
        FollowPoliceLead(Home, Now, ESDBWantedLevel::Arrest);
        return;
    }
    if (FVector::DistSquared2D(Position, Home) <= FMath::Square(ReturnRadius))
    {
        if (State != ESDBEnemyState::Idle) AI->StopMovement();
        State = ESDBEnemyState::Idle;
        return;
    }
    State = ESDBEnemyState::Returning;
    MoveTowards(Home, 65.0f, Now);
}
