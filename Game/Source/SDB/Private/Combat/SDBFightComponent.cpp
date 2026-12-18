#include "Combat/SDBFightComponent.h"
#include "AI/SDBEnemyComponent.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimSequence.h"
#include "Combat/SDBHealthComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "DefaultMovementSet/CharacterMoverComponent.h"
#include "DefaultMovementSet/LayeredMoves/BasicLayeredMoves.h"
#include "Engine/OverlapResult.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "Kismet/GameplayStatics.h"
#include "Player/SDBNavigationComponent.h"
#include "Player/SDBPlayerController.h"
#include "TimerManager.h"
#include "Vehicles/SDBVehicleImpactRecoveryComponent.h"
#include "Weapons/SDBWeaponComponent.h"
#include "Weapons/SDBWeaponOverlayAnimInstance.h"
#include "World/SDBTrafficCitizen.h"

namespace
{
using EMove = ESDBFightMove;
constexpr double DecisionGrace = .15; // Allow a 10 Hz enemy tick to resolve the scheduled contact.
constexpr double MinimumImpactInterval = .95;

struct FMoveTiming
{
    float Duration;
    float Contact = 0.f;
    float Reach = 0.f;
    float Damage = 0.f;
};

// Contact corresponds to the extension frame in the cropped 30 Hz take.
FMoveTiming Timing(EMove Move)
{
    switch (Move)
    {
    case EMove::Jab:   return {.44f, .44f * 8 / 20, 125.f, 20.f};
    case EMove::Cross: return {.48f, .48f * 10 / 22, 130.f, 24.f};
    case EMove::LeftHook:
    case EMove::Hook:  return {.72f, .72f * 19 / 39, 135.f, 32.f};
    case EMove::Kick:  return {.82f, .82f * 16 / 35, 155.f, 38.f};
    case EMove::Straight: return {.58f, .58f * 17 / 32, 140.f, 28.f};
    case EMove::Uppercut: return {.64f, .64f * 17 / 29, 115.f, 34.f};
    case EMove::FrontKick: return {.73f, .73f * 22 / 39, 150.f, 35.f};
    case EMove::Sweep: return {.76f, .76f * 13 / 32, 130.f, 30.f};
    case EMove::LeftRoundhouse:
    case EMove::RightRoundhouse: return {.94f, .94f * 19 / 47, 160.f, 42.f};
    case EMove::Tackle: return {.78f,.29f,165.f,24.f};
    case EMove::GroundKick: return {.68f,.30f,160.f,27.f};
    case EMove::Dodge: return {.60f};
    case EMove::Counter: return {.46f, .46f * 17 / 32, 145.f, 44.f};
    case EMove::Hit:   return {.42f};
    default:           return {};
    }
}

bool IsKick(EMove Move)
{
    return Move == EMove::Kick || Move == EMove::FrontKick || Move == EMove::Sweep ||
        Move == EMove::LeftRoundhouse || Move == EMove::RightRoundhouse;
}

float EnemyDuration(EMove Move)
{
    if (Move == EMove::Hook || Move == EMove::LeftHook) return 1.13f;
    if (Move == EMove::Guard) return .55f;
    return Timing(Move).Duration;
}
}

USDBFightComponent::USDBFightComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.bStartWithTickEnabled = false;
    if (!HasAnyFlags(RF_ClassDefaultObject)) return;
    static ConstructorHelpers::FObjectFinder<UAnimSequence> Charge(TEXT("/Game/Characters/UEFN_Mannequin/Animations/Interactions/Tackle/M_relaxed_ragdoll_tackle_run_F_Lfoot_A"));
    Clips.Add(EMove::Tackle,Charge.Object);
    for (EMove Key : {EMove::Idle, EMove::Guard, EMove::Jab, EMove::Cross, EMove::Hook,
                      EMove::Kick, EMove::Dodge, EMove::Hit, EMove::Straight, EMove::Uppercut,
                      EMove::LeftHook, EMove::FrontKick, EMove::Sweep, EMove::LeftRoundhouse, EMove::RightRoundhouse})
    {
        const FString Name = StaticEnum<EMove>()->GetNameStringByValue(static_cast<int64>(Key));
        ConstructorHelpers::FObjectFinder<UAnimSequence> Clip(*(TEXT("/Game/Combat/Unarmed/AS_Fight_") + Name));
        Clips.Add(Key, Clip.Object);
    }
}

USDBFightComponent* USDBFightComponent::FindOrAdd(APawn& Pawn)
{
    if (auto* Existing = Pawn.FindComponentByClass<USDBFightComponent>()) return Existing;
    auto* Fight = NewObject<USDBFightComponent>(&Pawn);
    Pawn.AddInstanceComponent(Fight);
    Fight->RegisterComponent();
    return Fight;
}

void USDBFightComponent::BindPlayer(ASDBPlayerController* Controller)
{
    Player = Controller;
    Waiting.Reset();
    Incoming.Reset();
    GuardTarget.Reset();
    NextImpactAt = GuardImpactAt = ImpactAt = 0.;
    bGuardHeld = false;
    GuardPressedAt = -10.;
    CancelAttackInput();
    Start(EMove::None);
    JumpLockedUntil = 0.;
    SetComponentTickEnabled(Controller != nullptr);
}

bool USDBFightComponent::BlocksJump() const
{
    return IsInStance() || GetWorld()->GetTimeSeconds() < JumpLockedUntil;
}

bool USDBFightComponent::Available() const
{
    const auto* PC = Player.Get();
    if (!PC || PC->GetPawn() != GetOwner() || !PC->CanUseOnFootActions() || PC->IsArrested() ||
        PC->IsMoveInputIgnored() || PC->CityMap->bMapOpen || PC->Weapons->IsDrivingWeaponMode() ||
        PC->Weapons->WeaponState != ESDBWeaponState::Holstered) return false;
    const auto* Mover = GetOwner()->FindComponentByClass<UCharacterMoverComponent>();
    return Mover && Mover->IsOnGround() && !Mover->IsCrouching() &&
        Mover->GetNextMovementModeName() != TEXT("Traversing");
}

bool USDBFightComponent::LocksMovement() const
{
    return Timing(Move).Duration > 0.f;
}

double USDBFightComponent::TimeToImpact() const
{
    return ImpactAt - GetWorld()->GetTimeSeconds();
}

APawn* USDBFightComponent::IncomingAttacker() const
{
    APawn* Source = Incoming.Get();
    if (!Source || TimeToImpact() < -DecisionGrace || Source->GetAttachParentActor() ||
        USDBVehicleImpactRecoveryComponent::IsRecovering(Source)) return nullptr;
    if (const auto* Citizen = Cast<ASDBTrafficCitizen>(Source))
        return Citizen->IsPreparingStrike(GetOwner(), ImpactAt) ? Source : nullptr;
    const auto* Enemy = Source->FindComponentByClass<USDBEnemyComponent>();
    return Enemy && Enemy->IsPreparingStrike(GetOwner(), ImpactAt) ? Source : nullptr;
}

bool USDBFightComponent::TryBeginStrike(APawn& Attacker, double ContactTime, bool bPunish)
{
    if (!Available()) return true;
    const double Now = GetWorld()->GetTimeSeconds();
    // Only fighters still asking from striking distance keep a place in line.
    Waiting.RemoveAll([Now](const FWaitingFighter& Entry)
    {
        return !Entry.Pawn.IsValid() || Now - Entry.LastRequest > .25;
    });
    const int32 Index = Waiting.IndexOfByPredicate([&Attacker](const FWaitingFighter& Entry)
    {
        return Entry.Pawn.Get() == &Attacker;
    });
    // A whiff punish is an immediate opportunity, never a delayed surprise attack.
    if (IncomingAttacker() || ContactTime < NextImpactAt || (!bPunish && !Waiting.IsEmpty() && Index != 0))
    {
        if (!bPunish)
        {
            if (Index == INDEX_NONE) Waiting.Add(FWaitingFighter{&Attacker, Now});
            else Waiting[Index].LastRequest = Now;
        }
        return false;
    }
    if (Index != INDEX_NONE) Waiting.RemoveAt(Index);
    Incoming = &Attacker;
    ImpactAt = ContactTime;
    if (Now >= RunningUntil) EnterStance();
    return true;
}

bool USDBFightComponent::CanCounter() const
{
    return CounterUntil > GetWorld()->GetTimeSeconds() && CounterTarget.IsValid() &&
        Buffered == EMove::None && Available() &&
        SelectOpponent(Player->GetControlRotation().Vector().GetSafeNormal2D(), 205.f, CounterTarget.Get());
}

void USDBFightComponent::Step(const FVector& Offset, float Seconds)
{
    auto* Mover = GetOwner()->FindComponentByClass<UCharacterMoverComponent>();
    if (!Mover || !Mover->IsOnGround() || Offset.IsNearlyZero()) return;
    // Let the walking simulation sweep the capsule and resolve walls and other pawns.
    auto Slide = MakeShared<FLayeredMove_LinearVelocity>();
    Slide->MixMode = EMoveMixMode::OverrideVelocity;
    Slide->Velocity = Offset / Seconds;
    Slide->DurationMs = Seconds * 1000.f;
    Slide->FinishVelocitySettings.FinishVelocityMode = ELayeredMoveFinishVelocityMode::SetVelocity;
    Mover->QueueLayeredMove(FQueueLayeredMoveParams(Slide));
    bStepping = true;
}

FVector USDBFightComponent::Facing() const
{
    const double Now = GetWorld()->GetTimeSeconds();
    if (CounterTarget.IsValid() && Now < CounterUntil)
        return (CounterTarget->GetActorLocation() - GetOwner()->GetActorLocation()).GetSafeNormal2D();
    if (Move == EMove::Guard && GuardTarget.IsValid() && Now <= GuardImpactAt + DecisionGrace)
        return (GuardTarget->GetActorLocation() - GetOwner()->GetActorLocation()).GetSafeNormal2D();
    return LocksMovement() ? Direction : Player->GetControlRotation().Vector().GetSafeNormal2D();
}

void USDBFightComponent::Start(EMove NewMove)
{
    const bool bEntering = Move == EMove::None;
    Move = NewMove;
    Started = GetWorld()->GetTimeSeconds();
    Buffered = EMove::None;
    bResolved = false;
    bStepping = false;
    if (Move != EMove::Guard) GuardTarget.Reset();
    if (Move != EMove::Idle && Move != EMove::Guard)
    {
        CounterUntil = 0.;
        if (Move != EMove::Counter) CounterTarget.Reset();
    }
    if (Move == EMove::None)
    {
        if (!bEntering && Player.IsValid()) JumpLockedUntil = Started + JumpLockSeconds;
        StanceUntil = 0.;
        DodgeStart = -10.;
        LastPunch = -10.;
        return;
    }
    if (!Player.IsValid()) return;
    if (Move == EMove::Hit || Move == EMove::Dodge) CancelAttackInput();
    if (bEntering) StanceStart = Started;
    if (Move == EMove::Dodge)
    {
        DodgeStart = Started;
        DodgeOrigin = GetOwner()->GetActorLocation();
    }
    if (Move == EMove::Hit) DodgeStart = -10.;
    const FMoveTiming Info = Timing(Move);
    if (Move != EMove::Idle) StanceUntil = Started + Info.Duration + 2.;
    if (!LocksMovement()) return;
    Direction = Player->GetControlRotation().Vector().GetSafeNormal2D();
    if (Move == EMove::Dodge)
    {
        const FVector Right = FVector::CrossProduct(FVector::UpVector, Direction);
        if (BufferedDodge.IsNearlyZero()) BufferedDodge.Y=-1.;
        Step((Direction * BufferedDodge.Y + Right * BufferedDodge.X) * 94., .30f);
    }
    if (Info.Damage > 0.f)
    {
        const bool bCounter = Move == EMove::Counter;
        if (bCounter && !CounterTarget.IsValid()) return;
        APawn* Target = SelectOpponent(Direction, bCounter ? 205.f : Info.Reach + 20.f,
            bCounter ? CounterTarget.Get() : nullptr);
        if (Target)
        {
            const FVector Delta = Target->GetActorLocation() - GetOwner()->GetActorLocation();
            Direction = Delta.GetSafeNormal2D();
            if (bCounter)
                Step(Direction * FMath::Clamp(Delta.Size2D() - 125., 0., 65.), .20f);
            else if (auto* Enemy = Target->FindComponentByClass<USDBEnemyComponent>(); Enemy && Delta.Size2D() <= Info.Reach)
                Enemy->AnticipateStrike(*Player->GetPawn(), IsKick(Move));
        }
    }

    if (Move == EMove::Jab || Move == EMove::Cross || Move == EMove::Hook)
    {
        NextPunch = Move == EMove::Jab ? EMove::Cross : Move == EMove::Cross ? EMove::Hook : EMove::Jab;
        LastPunch = Started + Info.Duration;
    }
    else LastPunch = -10.;
}

void USDBFightComponent::RunAway()
{
    // Leave guard/idle immediately. Do not cancel an actual impact or grant invulnerability.
    const double Now = GetWorld()->GetTimeSeconds();
    RunningUntil = Now + .20;
    if (AttackButton.IsValid() || Move == EMove::Hit || Move == EMove::Dodge || Move==EMove::Tackle) return;
    if (LocksMovement() && !bResolved) return;
    if (IsInStance()) Start(EMove::None);
    JumpLockedUntil = 0.;
}

void USDBFightComponent::EnterStance()
{
    if (!Available()) return;
    if (!IsInStance()) Start(EMove::Idle);
    StanceUntil = FMath::Max(StanceUntil, GetWorld()->GetTimeSeconds() + 2.);
}

void USDBFightComponent::PressAttack(FKey Button)
{
    if (AttackButton.IsValid() || !Available() || Move == EMove::Hit) return;
    const FVector Aim = Player->GetControlRotation().Vector().GetSafeNormal2D();
    if (!LocksMovement() && DownTarget(Aim))
    {
        Start(EMove::GroundKick);
        return;
    }
    if (!LocksMovement() && GetOwner()->GetVelocity().Dot(Aim)>370. && SelectOpponent(Aim,298.f))
    {
        Start(EMove::Tackle);
        Step(Direction*138.,.29f);
        return;
    }
    AttackButton = Button;
    PressedAt = FPlatformTime::Seconds();
    AttackDirection = EAttackDirection::Neutral;
    // Face the opponent while deciding between a tap and a hold, including when backing up.
    EnterStance();
    UpdateAttackInput(false);
}

void USDBFightComponent::ReleaseAttack(FKey Button)
{
    if (Button == AttackButton) UpdateAttackInput(true);
}

void USDBFightComponent::CancelAttackInput()
{
    AttackButton = FKey();
    Buffered = EMove::None;
}

FVector2D USDBFightComponent::ReadDirection() const
{
    const auto* PC = Player.Get();
    const int32 KeysX = int32(PC->IsInputKeyDown(EKeys::D)) - int32(PC->IsInputKeyDown(EKeys::A));
    const int32 KeysY = int32(PC->IsInputKeyDown(EKeys::W)) - int32(PC->IsInputKeyDown(EKeys::S));
    FVector2D Input(KeysX, KeysY);
    if (!KeysX && !KeysY)
        Input = FVector2D(PC->GetInputAnalogKeyState(EKeys::Gamepad_LeftX), PC->GetInputAnalogKeyState(EKeys::Gamepad_LeftY));
    return Input.SizeSquared() >= .35 * .35 ? Input.GetSafeNormal() : FVector2D::ZeroVector;
}

void USDBFightComponent::UpdateAttackInput(bool bReleased)
{
    if (!Available())
    {
        CancelAttackInput();
        return;
    }
    // Remember the last deliberate direction so releasing both keys together still works.
    const FVector2D Input = ReadDirection();
    if (!Input.IsNearlyZero())
    {
        if (FMath::Abs(Input.X) > FMath::Abs(Input.Y))
            AttackDirection = Input.X < 0 ? EAttackDirection::Left : EAttackDirection::Right;
        else
            AttackDirection = Input.Y < 0 ? EAttackDirection::Back : EAttackDirection::Forward;
    }
    const bool bKick = FPlatformTime::Seconds() - PressedAt >= KickHoldSeconds;
    if (!bKick && !bReleased) return;
    AttackButton = FKey(); // A hold commits once. Its release cannot also punch.
    if (!bKick && CanCounter())
    {
        Request(EMove::Counter);
        return;
    }
    switch (AttackDirection)
    {
    case EAttackDirection::Forward: Request(bKick ? EMove::FrontKick : EMove::Straight); break;
    case EAttackDirection::Back:    Request(bKick ? EMove::Sweep : EMove::Uppercut); break;
    case EAttackDirection::Left:    Request(bKick ? EMove::LeftRoundhouse : EMove::LeftHook); break;
    case EAttackDirection::Right:   Request(bKick ? EMove::RightRoundhouse : EMove::Hook); break;
    default:                       Request(bKick ? EMove::Kick : EMove::Jab); break;
    }
}

void USDBFightComponent::Request(EMove Input)
{
    if (!Available()) return;
    const double Now = GetWorld()->GetTimeSeconds();
    if (Input == EMove::Dodge && Timing(Move).Damage > 0.f && TimeToImpact() > 0. && IncomingAttacker())
    {
        BufferedDodge = ReadDirection();
        Start(EMove::Dodge);
        return;
    }
    if (LocksMovement())
    {
        // Keep just one follow-up. Holding a trigger never repeats attacks.
        if (Move != EMove::Hit && Buffered == EMove::None &&
            (Input == EMove::Counter || Now - Started >= Timing(Move).Duration * .32))
        {
            Buffered = Input;
            if (Input == EMove::Dodge) BufferedDodge = ReadDirection();
        }
        return;
    }
    if (Input == EMove::Dodge) BufferedDodge = ReadDirection();
    Start(Input == EMove::Jab && Now - LastPunch <= .30 ? NextPunch : Input);
}

void USDBFightComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* TickFunction)
{
    Super::TickComponent(DeltaTime, TickType, TickFunction);
    const double Now = GetWorld()->GetTimeSeconds();
    // Resuming a held guard after a punch must not count as a perfectly timed press.
    const bool bGuard = Now >= RunningUntil && Player.IsValid() &&
        (Player->IsInputKeyDown(EKeys::RightMouseButton) || Player->IsInputKeyDown(EKeys::Gamepad_LeftTrigger));
    const bool bPressed = (bGuard && !bGuardHeld) || (Now >= RunningUntil && Player.IsValid() &&
        (Player->WasInputKeyJustPressed(EKeys::RightMouseButton) ||
         Player->WasInputKeyJustPressed(EKeys::Gamepad_LeftTrigger)));
    if (bPressed) GuardPressedAt = Now;
    bGuardHeld = bGuard;
    if (!Available())
    {
        CancelAttackInput();
        if (IsInStance()) Start(EMove::None);
        return;
    }
    if (bPressed && Move != EMove::Hit && Move != EMove::Dodge && TimeToImpact() > 0.)
    {
        if (APawn* Source = IncomingAttacker())
        {
            CancelAttackInput();
            LastPunch = -10.;
            if (Move != EMove::Guard) Start(EMove::Guard);
            GuardTarget = Source;
            GuardImpactAt = ImpactAt;
        }
    }
    if (AttackButton.IsValid()) UpdateAttackInput(false);
    const double Age = Now - Started;
    const auto Info = Timing(Move);
    const bool bMoving = GetOwner()->GetVelocity().SizeSquared2D() > 225.;
    LegWeight = FMath::FInterpConstantTo(LegWeight, bMoving && !LocksMovement() ? 0.f : 1.f, DeltaTime, 10.f);
    if (Info.Duration > 0.f)
    {
        if (!bResolved && Info.Damage > 0.f && Age >= Info.Contact)
        {
            bResolved = true;
            ResolveContact();
        }
        if (Age < Info.Duration) return;
        const EMove Next = Buffered;
        Start(EMove::Idle);
        if (Next != EMove::None)
        {
            if (Next == EMove::Dodge) Start(Next); // Use the direction at press, even after release.
            else Request(Next);
            return;
        }
    }
    if (bGuard) StanceUntil = Now + 2.;
    // Keep a precisely timed tap through the AI's next decision tick.
    const bool bParrying = GuardTarget.IsValid() && Now <= GuardImpactAt + DecisionGrace &&
        GuardImpactAt - GuardPressedAt <= PerfectGuardSeconds;
    const auto Desired = bGuard || bParrying ? EMove::Guard : Now < StanceUntil ? EMove::Idle : EMove::None;
    if (Desired != Move) Start(Desired);
}

APawn* USDBFightComponent::SelectOpponent(const FVector& Forward, float Reach, const APawn* Required) const
{
    const FVector Origin = GetOwner()->GetActorLocation();
    FCollisionQueryParams Params(SCENE_QUERY_STAT(SDBFight), false, GetOwner());
    TArray<FOverlapResult> Nearby;
    GetWorld()->OverlapMultiByObjectType(Nearby, Origin, FQuat::Identity, FCollisionObjectQueryParams(ECC_Pawn),
        FCollisionShape::MakeSphere(Reach), Params);
    APawn* Best = nullptr;
    double BestScore = -DBL_MAX;
    for (const FOverlapResult& Result : Nearby)
    {
        auto* Other = Cast<APawn>(Result.GetActor());
        if (!Other || (Required && Other != Required) || Other == Best || !Other->CanBeDamaged() ||
            Other->GetAttachParentActor() || USDBVehicleImpactRecoveryComponent::IsRecovering(Other)) continue;
        const auto* Citizen = Cast<ASDBTrafficCitizen>(Other);
        if (Citizen ? (Citizen->IsDriving() || Citizen->IsDown()) : !Other->FindComponentByClass<USDBEnemyComponent>()) continue;
        const auto* Health = Other->FindComponentByClass<USDBHealthComponent>();
        if (!Health || !Health->IsAlive()) continue;
        const FVector Delta = Other->GetActorLocation() - Origin;
        const double Dot = FVector::DotProduct(Forward, Delta.GetSafeNormal2D());
        if ((!Required && Dot < .65) || FMath::Abs(Delta.Z) > 65. || Delta.Size2D() > Reach) continue;
        // Don't redirect a combo at a passer-by beside the actual opponent.
        const bool bBystander = Citizen && Citizen->State != ESDBCitizenState::Fighting;
        if (bBystander && (Required || Dot < .85)) continue;
        const double Score = Dot * 2. - Delta.Size2D() / Reach + (bBystander ? 0. : 2.);
        if (Score <= BestScore) continue;
        const FVector Chest = Origin + FVector(0., 0., 32.);
        FHitResult Hit;
        if (GetWorld()->LineTraceSingleByChannel(Hit, Chest, Chest + Delta, ECC_Visibility, Params) &&
            Hit.GetActor() != Other) continue;
        BestScore = Score;
        Best = Other;
    }
    return Best;
}

APawn* USDBFightComponent::DownTarget(const FVector& Forward) const
{
    const FVector Here=GetOwner()->GetActorLocation();
    APawn* Best=nullptr;
    double Range=160.;
    for (TActorIterator<APawn> It(GetWorld()); It; ++It)
    {
        if (*It==GetOwner() || It->GetAttachParentActor() || It->GetDistanceTo(GetOwner())>480.) continue;
        const auto* Citizen=Cast<ASDBTrafficCitizen>(*It);
        FVector Point=It->GetActorLocation();
        if (Citizen)
        {
            if (!Citizen->IsProne(GetWorld()->GetTimeSeconds())) continue;
        }
        else
        {
            if (!It->FindComponentByClass<USDBEnemyComponent>() || !USDBVehicleImpactRecoveryComponent::IsRecovering(*It)) continue;
            const auto* Body=USDBWeaponOverlayAnimInstance::FindCharacterMesh(**It);
            if (!Body || !Body->IsSimulatingPhysics(TEXT("pelvis"))) continue;
            Point=Body->GetSocketLocation(TEXT("pelvis"));
        }
        auto* Health=It->FindComponentByClass<USDBHealthComponent>();
        const FVector Delta=Point-Here;
        if (!Health || !Health->IsAlive() || FMath::Abs(Delta.Z)>130. || Delta.Size2D()>Range ||
            (Delta.Size2D()>50. && Forward.Dot(Delta.GetSafeNormal2D())<.58)) continue;
        FCollisionQueryParams Q(SCENE_QUERY_STAT(GroundKick),false,GetOwner());
        Q.AddIgnoredActor(*It);
        if (GetWorld()->LineTraceTestByChannel(Here,Point,ECC_Visibility,Q)) continue;
        Best=*It;
        Range=Delta.Size2D();
    }
    return Best;
}

void USDBFightComponent::ResolveContact()
{
    const auto Info = Timing(Move);
    const bool bCounter = Move == EMove::Counter;
    if (bCounter && !CounterTarget.IsValid()) return;
    if (Move==EMove::GroundKick)
    {
        if (auto* Down=DownTarget(Direction))
            if (UGameplayStatics::ApplyDamage(Down,Info.Damage,Player.Get(),GetOwner(),nullptr)>0.f)
                Player->StrikeFeedback(Info.Damage,false);
        return;
    }
    APawn* Target = SelectOpponent(Direction, Info.Reach, bCounter ? CounterTarget.Get() : nullptr);
    if (!Target || FVector::DotProduct(GetOwner()->GetActorForwardVector(),
        (Target->GetActorLocation() - GetOwner()->GetActorLocation()).GetSafeNormal2D()) < .55)
    {
        // A short strike may miss an opponent who is still within their own reach.
        if (APawn* Nearby = SelectOpponent(Direction, 165.f))
            if (auto* Enemy = Nearby->FindComponentByClass<USDBEnemyComponent>())
                Enemy->PunishMiss(*Player->GetPawn());
        return;
    }
    auto* Enemy = Target->FindComponentByClass<USDBEnemyComponent>();
    const float Damage = Enemy ? Enemy->DefendStrike(*Player->GetPawn(), Info.Damage) : Info.Damage;
    if (Enemy && Damage <= 0.f)
    {
        Enemy->PunishMiss(*Player->GetPawn());
        return;
    }
    if (UGameplayStatics::ApplyDamage(Target, Damage, Player.Get(), GetOwner(), nullptr) <= 0.f) return;
    Player->StrikeFeedback(Damage, Damage < Info.Damage);
    const double Now=GetWorld()->GetTimeSeconds();
    Hits = LastOpponent.Get()==Target && Now-LastContact<1.15 ? Hits+1 : 1;
    LastOpponent=Target;
    LastContact=Now;
    if ((Move==EMove::Tackle || Move==EMove::Sweep || Hits>=3) && Damage>=Info.Damage &&
        Target->FindComponentByClass<USDBHealthComponent>()->IsAlive())
    {
        if (auto* Civilian=Cast<ASDBTrafficCitizen>(Target)) Civilian->KnockDown(GetOwner()->GetActorLocation());
        else USDBVehicleImpactRecoveryComponent::KnockDown(*Target,Direction);
        Hits=0;
    }
    else if (auto* Citizen = Cast<ASDBTrafficCitizen>(Target))
        Citizen->ReactToMelee(*Player->GetPawn(), bCounter);
    else if (Enemy && Damage == Info.Damage) Enemy->ReactToStrike(bCounter);
    if (Player->IsUsingGamepad() && Player->bForceFeedbackEnabled)
        Player->PlayDynamicForceFeedback(.42f, .09f, false, true, false, true);
}

float USDBFightComponent::ReceiveStrike(APawn& Attacker, float Damage, double ContactTime, float Reach)
{
    if (Incoming.Get() == &Attacker && ImpactAt == ContactTime)
    {
        Incoming.Reset();
        NextImpactAt = ContactTime + MinimumImpactInterval;
    }
    const FVector Delta = Attacker.GetActorLocation() - GetOwner()->GetActorLocation();
    const bool bInRange = Delta.SizeSquared() <= FMath::Square(Reach);
    if (!Available()) return bInRange ? Damage : 0.f;
    // Enemy decisions run at 10 Hz. A late tick must not shorten the dodge window.
    const double DodgeAge = ContactTime - DodgeStart;
    const bool bEvaded = DodgeAge >= .06 && DodgeAge <= .40 &&
        (bInRange || FVector::DistSquared(DodgeOrigin, Attacker.GetActorLocation()) <= FMath::Square(Reach));
    const bool bRedirected = GuardTarget.Get() == &Attacker && ContactTime == GuardImpactAt;
    const bool bGuarded = bInRange && Move == EMove::Guard && Started <= ContactTime &&
        (bRedirected || Delta.GetSafeNormal2D().Dot(GetOwner()->GetActorForwardVector()) >= .35);
    if (bEvaded || (bGuarded && GuardPressedAt <= ContactTime && ContactTime - GuardPressedAt <= PerfectGuardSeconds))
    {
        if (!bEvaded && Player.IsValid()) Player->StrikeFeedback(0.f,true);
        CounterTarget = &Attacker;
        CounterUntil = GetWorld()->GetTimeSeconds() + (bEvaded ? .85 : .60);
        return 0.f;
    }
    if (!bInRange) return 0.f;
    if (Player.IsValid()) Player->StrikeFeedback(Damage,bGuarded);
    if (bGuarded) return 0.f;
    Start(EMove::Hit);
    return Damage;
}

void USDBFightComponent::HoldEnemyStance()
{
    const double Now = GetWorld()->GetTimeSeconds();
    if (Player.IsValid() || StanceUntil > Now + .45) return;
    // Extend the idle loop without restarting it or cutting off an outgoing strike.
    if (StanceUntil <= Now) Start(EMove::Idle);
    StanceUntil = Now + 1.;
    if (auto* Health = GetOwner()->FindComponentByClass<USDBHealthComponent>())
        Health->RequestReactionLayer(1.f);
}

void USDBFightComponent::PlayEnemyMove(EMove NewMove, FVector Offset)
{
    if (Player.IsValid()) return;
    Start(NewMove);
    if (NewMove == EMove::Dodge) Step(Offset, .24f);
    // Bridge the AI's recovery and next decision without dropping the hands.
    // Armed NPCs and officers only borrow the layer for a single hit reaction.
    const auto* Enemy = GetOwner()->FindComponentByClass<USDBEnemyComponent>();
    const bool bMelee = Enemy && !Enemy->IsArmedEnemy() && !Enemy->IsPoliceOfficer();
    const auto* Citizen = Cast<ASDBTrafficCitizen>(GetOwner());
    const float LayerDuration = Citizen ? float(Citizen->FightUntil() - Started) :
        EnemyDuration(NewMove) + (bMelee ? 1.35f : 0.f);
    StanceUntil = (bMelee || Citizen) ? Started + LayerDuration : 0.;
    if (auto* Health = GetOwner()->FindComponentByClass<USDBHealthComponent>())
        Health->RequestReactionLayer(LayerDuration);
    if (bMelee && bStepping)
    {
        // The lateral Mover impulse has no walk input. GASP may keep both
        // feet planted at the pre-step position. Rebase the underlying graph
        // once the full-body dodge or counter completely covers it.
        FTimerHandle Replant;
        GetWorld()->GetTimerManager().SetTimer(Replant, FTimerDelegate::CreateWeakLambda(this, [this]
        {
            APawn* Pawn = Cast<APawn>(GetOwner());
            if (!Pawn || Player.IsValid() || Pawn->GetAttachParentActor() ||
                Pawn->GetVelocity().SizeSquared2D() > 225. || StanceUntil <= GetWorld()->GetTimeSeconds()) return;
            const auto* Health = Pawn->FindComponentByClass<USDBHealthComponent>();
            if (!Health || !Health->IsAlive() || USDBVehicleImpactRecoveryComponent::IsRecovering(Pawn)) return;
            auto* Mesh = USDBWeaponOverlayAnimInstance::FindCharacterMesh(*Pawn);
            if (!Mesh || !Cast<USDBWeaponOverlayAnimInstance>(Mesh->GetPostProcessInstance())) return;
            Mesh->HandleExistingParallelEvaluationTask(true, true);
            if (auto* Base = Mesh->GetAnimInstance()) Base->InitializeAnimation();
        }), Timing(EMove::Dodge).Duration, false);
    }
}

FSDBFightPose USDBFightComponent::Sample() const
{
    if (Move == EMove::None) return {};
    if (const auto* Citizen = Cast<ASDBTrafficCitizen>(GetOwner()); Citizen && Citizen->State != ESDBCitizenState::Fighting)
        return {};
    // Native runtime components share the library populated by the class constructor.
    const auto& Library = GetDefault<USDBFightComponent>()->Clips;
    const UAnimSequence* Clip = Library.FindRef(Move == EMove::Counter ? EMove::Straight : Move==EMove::GroundKick ? EMove::Guard : Move);
    if (!Clip || (Player.IsValid() && !Available())) return {};
    const double Now = GetWorld()->GetTimeSeconds();
    const float Age = float(Now - Started);
    const float Length = Clip->GetPlayLength();
    const float Duration = !Player.IsValid() ? EnemyDuration(Move) : Timing(Move).Duration;
    // The mesh can evaluate before the gameplay tick advances the combo. Keep
    // the outgoing strike through that frame instead of exposing locomotion.
    const bool bEnemyStance = !Player.IsValid() && StanceUntil > Now;
    const bool bRecovering = !Player.IsValid() && Age >= Duration;
    if (bRecovering && !bEnemyStance) return {};
    FSDBFightPose Pose;
    Pose.Started = bRecovering ? Started + Duration : Started;
    if (Move == EMove::Idle || bRecovering) Pose.BlendSeconds = .18f;
    else if (Move == EMove::Hit) Pose.BlendSeconds = .12f;
    else if (Move == EMove::Counter) Pose.BlendSeconds = .17f;
    else if (Move == EMove::Dodge || Move == EMove::Jab) Pose.BlendSeconds = .115f;
    else if (IsKick(Move)) Pose.BlendSeconds = .17f;
    Pose.Legs = bStepping ? FMath::SmoothStep(.20f, .42f, Age) : LegWeight;
    if (Move == EMove::Idle || bRecovering)
    {
        Pose.Stance = Library.FindRef(EMove::Idle);
        if (!Pose.Stance) return {};
        const float StanceAge = float(Now - (bRecovering ? Pose.Started : StanceStart));
        Pose.StanceTime = FMath::Fmod(StanceAge, Pose.Stance->GetPlayLength());
        Pose.StanceWeight = (bRecovering ? 1.f : FMath::SmoothStep(0.f, .12f, StanceAge)) *
                            FMath::SmoothStep(0.f, .25f, float(StanceUntil - Now));
        if (bRecovering)
            Pose.Legs = 1.f - FMath::SmoothStep(10.f, 140.f, float(GetOwner()->GetVelocity().Size2D()));
        return Pose;
    }
    Pose.Clip = Clip;
    Pose.Weight = Player.IsValid() || bEnemyStance ? 1.f : FMath::SmoothStep(0.f, .14f, Duration - Age);
    if (Move == EMove::Tackle)
    {
        // The second half of the paired take dives onto the other performer.
        // Keep the planted locomotion base and recover out of the shoulder contact.
        Pose.Legs = 0.f;
        Pose.ShoulderDrive = FMath::SmoothStep(.04f,.29f,Age)*(1.f-FMath::SmoothStep(.34f,.72f,Age));
        Pose.Time = Length*(.15f+.17f*Pose.ShoulderDrive);
        Pose.Weight = 1.f-FMath::SmoothStep(.37f,.77f,Age);
    }
    else if (Move == EMove::GroundKick)
    {
        Pose.StompAge = Age;
        Pose.Time = Length*.42f;
    }
    else if (Move == EMove::Guard) Pose.Time = Length * (.5f - .5f * FMath::Cos(Age * 5.f));
    else if (Move == EMove::Counter && Age < Timing(Move).Contact)
    {
        // Start partway into the straight's windup. Give the fist more time
        // to travel while still reaching frame 17/32 at the same contact time.
        Pose.Time = Length * FMath::Lerp(6.f, 17.f, Age / Timing(Move).Contact) / 32.f;
    }
    else if (Duration > 0.f)
    {
        Pose.Time = Length * FMath::Clamp(Age / Duration, 0.f, 1.f);
    }
    return Pose;
}
