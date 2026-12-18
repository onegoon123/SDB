#include "AI/SDBWantedComponent.h"

#include "AI/SDBEnemyComponent.h"
#include "AI/SDBCityAI.h"
#include "AI/SDBFittedPose.h"
#include "World/SDBGameplayView.h"
#include "Components/CapsuleComponent.h"
#include "Engine/StreamableManager.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "Player/SDBPlayerController.h"
#include "UObject/Package.h"
#include "Vehicles/SDBDrivableVehicle.h"
#include "Vehicles/SDBVehicleDriverComponent.h"
#include "Vehicles/SDBVehicleImpactRecoveryComponent.h"
#include "Weapons/SDBWeaponActor.h"
#include "Weapons/SDBWeaponComponent.h"
#include "Weapons/SDBWeaponDefinition.h"
#include "Weapons/SDBWeaponOverlayAnimInstance.h"
#include "Components/SkeletalMeshComponent.h"
#include "World/SDBTrafficCitizen.h"

USDBWantedComponent::USDBWantedComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.bStartWithTickEnabled = false;
    // Dispatch against the camera after this frame's player camera update.
    PrimaryComponentTick.TickGroup = TG_PostUpdateWork;
    PrimaryComponentTick.TickInterval = .1f;
}

void USDBWantedComponent::BeginPlay()
{
    Super::BeginPlay();
    TaserDefinition = LoadObject<USDBWeaponDefinition>(nullptr,TEXT("/Game/Weapons/Taser/DA_Taser.DA_Taser"));
    bHanbit = GetNetMode() == NM_Standalone &&
        UWorld::RemovePIEPrefix(GetWorld()->GetPackage()->GetName()) == TEXT("/Game/Maps/L_SDB_HanbitOpenWorld");
}

void USDBWantedComponent::SetPoliceEnabled(AActor& Source, bool bEnabled)
{
    if (bEnabled)
    {
        if (PoliceBlockers.Remove(&Source))
            Source.OnEndPlay.RemoveDynamic(this, &ThisClass::OnBlockerEndPlay);
        return;
    }
    if (PoliceBlockers.Contains(&Source)) return;
    PoliceBlockers.Add(&Source);
    Source.OnEndPlay.AddUniqueDynamic(this, &ThisClass::OnBlockerEndPlay);
    // Clear once, leaving the off-screen cleanup of recalled patrols running.
    if (PoliceBlockers.Num() == 1) ClearWanted();
}

void USDBWantedComponent::OnBlockerEndPlay(AActor* Source, EEndPlayReason::Type Reason)
{
    PoliceBlockers.Remove(Source);
}

void USDBWantedComponent::ReportVictim(AActor& Victim, AController* Instigator, AActor* Causer, bool bFatal)
{
    const bool bCitizen = Victim.IsA<ASDBTrafficCitizen>();
    const auto* Enemy = Victim.FindComponentByClass<USDBEnemyComponent>();
    if (!bCitizen && (!Enemy || !Enemy->IsPoliceOfficer())) return;

    // SDB leaves the player in possession of the seated character, not the car.
    auto* PC = Cast<ASDBPlayerController>(Instigator);
    if (!PC && !Instigator && Causer && Causer->IsA<ASDBDrivableVehicle>())
    {
        PC = Cast<ASDBPlayerController>(Victim.GetWorld()->GetFirstPlayerController());
        if (!PC || PC->VehicleDriver->Vehicle.Get() != Causer ||
            PC->VehicleDriver->State != ESDBVehicleDriverState::Driving) return;
    }
    if (!PC) return;
    // A player-inflicted fatal gunshot confirms the event itself. Do not
    // wait for a phone call, even if a hideout fight suppresses bystanders.
    if (bCitizen && bFatal && PC->Wanted->bHanbit && Cast<ASDBWeaponActor>(Causer))
    {
        if (!PC->Wanted->IsPoliceEnabled() || PC->IsDefeated() || !PC->GetPawn()) return;
        auto* World = PC->GetWorld();
        World->GetSubsystem<USDBCrimeSubsystem>()->Cancel();
        PC->Wanted->StartResponse(ESDBWantedLevel::Lethal, PC->GetPawn()->GetActorLocation(), World->GetTimeSeconds());
        return;
    }
    if (bCitizen) PC->Wanted->Incident(bFatal ? ESDBCrime::KillCitizen : ESDBCrime::InjureCitizen,&Victim);
    else PC->Wanted->Incident(bFatal ? ESDBCrime::KillOfficer : ESDBCrime::InjureOfficer,&Victim);
}

void USDBWantedComponent::ReportPublicGunfire()
{
    // Preserve shooting drills and the authored encounters in the test levels.
    if (bHanbit || Level != ESDBWantedLevel::Clear) Incident(ESDBCrime::PublicGunfire);
}

void USDBWantedComponent::Incident(ESDBCrime Crime, AActor* Victim)
{
    if (!bHanbit) { ReportCrime(Crime); return; }
    if (auto* City = GetWorld()->GetSubsystem<USDBCrimeSubsystem>())
        City->Witness(*CastChecked<ASDBPlayerController>(GetOwner()),Crime,Victim);
}

void USDBWantedComponent::ReportCrime(ESDBCrime Crime)
{
    auto* PC = CastChecked<ASDBPlayerController>(GetOwner());
    if (!PC->GetPawn()) return;
    // Explicit mission / console reports retain their existing simulated phone delay.
    ReceiveCall(Crime,PC->GetPawn()->GetActorLocation(),GetWorld()->GetTimeSeconds(),ReportDelaySeconds);
}

void USDBWantedComponent::ReceiveCall(ESDBCrime Crime,const FVector& Position,double WitnessedAt,double Delay)
{
    if (!IsPoliceEnabled()) return;
    if (Crime != ESDBCrime::InjureOfficer && Crime != ESDBCrime::KillOfficer &&
        GetWorld()->GetSubsystem<USDBPursuitSubsystem>()->GangActive()) return;
    const auto* PC = Cast<ASDBPlayerController>(GetOwner());
    if (!PC || !PC->GetPawn() || PC->IsDefeated() || GetNetMode() != NM_Standalone) return;
    ESDBWantedLevel Minimum;
    switch (Crime)
    {
    case ESDBCrime::VehicleTheft: Minimum = ESDBWantedLevel::Arrest; break;
    case ESDBCrime::PublicGunfire:
    case ESDBCrime::InjureCitizen: Minimum = ESDBWantedLevel::Subdue; break;
    case ESDBCrime::KillCitizen:
    case ESDBCrime::InjureOfficer:
    case ESDBCrime::KillOfficer: Minimum = ESDBWantedLevel::Lethal; break;
    default: return;
    }
    // A drawn long gun during a violent report calls for armed backup.
    if (bHanbit && Minimum==ESDBWantedLevel::Subdue && PC->Weapons->WeaponState==ESDBWeaponState::Ready)
        if (const auto* Weapon=PC->Weapons->GetDefinition(); Weapon && Weapon->WeaponType!=ESDBWeaponType::Pistol)
            Minimum=ESDBWantedLevel::Lethal;
    const double Now = GetWorld()->GetTimeSeconds();
    if (Delay<=0.)
    {
        StartResponse(Minimum, Position, WitnessedAt);
        return;
    }
    // Repeated events update the location without restarting the clock. More serious
    // reports must wait their own delay even if a minor incident is about to mature.
    for (FCrimeReport& Report : Reports)
    {
        if (Report.Level != Minimum) continue;
        Report.Location = Position;
        Report.ReportedAt = Now;
        return;
    }
    Reports.Add({Minimum, Now + Delay, Now, Position});
    if (bHanbit && !PatrolAssets) PatrolAssets = FSDBPolicePatrol::RequestAssets();
    SetComponentTickEnabled(true);
}

void USDBWantedComponent::StartResponse(ESDBWantedLevel Minimum, const FVector& Position, double WitnessedAt)
{
    if (Level == ESDBWantedLevel::Clear) PreviousPosition = Position;
    Pursuit.Report(Position, WitnessedAt);
    RaiseTo(Minimum);
    if (bHanbit && !PatrolAssets) PatrolAssets = FSDBPolicePatrol::RequestAssets();
    SetComponentTickEnabled(true);
}

void USDBWantedComponent::ProcessReports(double Now, const FVector& Position)
{
    while (!Reports.IsEmpty() && Reports[0].DueAt <= Now)
    {
        const FCrimeReport Report = Reports[0];
        Reports.RemoveAt(0);
        if (Level == ESDBWantedLevel::Clear) PreviousPosition = Position;
        Pursuit.Report(Report.Location,Report.ReportedAt);
        RaiseTo(Report.Level);
    }
}

void USDBWantedComponent::RaiseTo(ESDBWantedLevel NewLevel)
{
    if (NewLevel <= Level) return;
    Level = NewLevel;
    CaptureProgress = 0.f;
    CapturingOfficer.Reset();
    NextDispatch = 0.;
    ReleaseTaser();
}

bool USDBWantedComponent::GetContainmentGoal(const USDBEnemyComponent& Officer,
    const FVector& Player, FVector& Out) const
{
    if (Officers.Num() < 2 || Level == ESDBWantedLevel::Lethal) return false;
    // Use the contact officer's bearing as a common reference. Never steer the shooter.
    const auto* Lead = AimingOfficer.IsValid() ? AimingOfficer.Get() : CapturingOfficer.Get();
    double Best = FMath::Square(650.);
    if (!Lead)
    {
        for (const auto& Unit : Officers)
        {
            if (!Unit.IsValid()) continue;
            const double D = FVector::DistSquared2D(Unit->GetOwner()->GetActorLocation(), Player);
            if (D < Best) { Lead = Unit.Get(); Best = D; }
        }
    }
    if (!Lead || Lead == &Officer) return false;
    const FVector Radial = (Lead->GetOwner()->GetActorLocation()-Player).GetSafeNormal2D();
    if (Radial.IsNearlyZero()) return false;
    int32 Rank = 0;
    for (const auto& Unit : Officers)
    {
        if (Unit.Get() == &Officer) break;
        if (Unit.IsValid() && Unit.Get() != Lead) ++Rank;
    }
    const double Angle = (Rank%2 ? -1. : 1.) * FMath::Min(155., 68.+(Rank/2)*51.);
    Out = Player + Radial.RotateAngleAxis(Angle, FVector::UpVector) * (315. + (Rank/2)*60.);
    return true;
}

void USDBWantedComponent::Sighted(const APawn& Player)
{
    const AActor* Vehicle = Player.GetAttachParentActor();
    Pursuit.See(Player.GetActorLocation(), Vehicle != nullptr, GetWorld()->GetTimeSeconds(),
        Vehicle ? Vehicle->GetVelocity() : FVector::ZeroVector);
}

int32 USDBWantedComponent::SearchSecondsLeft() const
{
    return FMath::Max(0, FMath::CeilToInt(EscapeSeconds - (GetWorld()->GetTimeSeconds() - Pursuit.SearchStarted)));
}

bool USDBWantedComponent::IsSearching() const { return Pursuit.IsSearching(); }

void USDBWantedComponent::FootArrival(const FVector& Position)
{
    if (FVector::Dist2D(Position,Pursuit.Lead)<350.) Pursuit.Arrive(GetWorld()->GetTimeSeconds());
}

FVector USDBWantedComponent::GetFootGoal(int32 Slot) const
{
    return Pursuit.SearchPoint(GetWorld()->GetTimeSeconds(), Slot, false, FMath::Max(1, Officers.Num()));
}

bool USDBWantedComponent::BeginCoverScan(double Now)
{
    if (Now < NextCoverScan) return false;
    NextCoverScan = Now + .12;
    return true;
}

bool USDBWantedComponent::FirePoliceShot(USDBWeaponComponent& Weapon, double ErrorRadius, double Now)
{
    if (!CanFirePoliceShot(Now) || !Weapon.TryFireAIShot(ErrorRadius)) return false;
    NextShot = Now + .24;
    return true;
}

void USDBWantedComponent::CancelDispatch()
{
    if (PendingLevel == ESDBWantedLevel::Clear) return;
    PendingPatrol.Retire();
    PendingPatrol = FSDBPolicePatrol();
    PendingLevel = ESDBWantedLevel::Clear;
}

FSDBPolicePatrol* USDBWantedComponent::AvailablePatrol(const ASDBDrivableVehicle& Car)
{
    return Patrols.FindByPredicate([&Car](const FSDBPolicePatrol& Patrol)
    {
        return Patrol.Car.Get() == &Car && !Patrol.bCarTaken && Patrol.OnFoot();
    });
}

void USDBWantedComponent::UpdatePatrols(ASDBPlayerController& PC, double Now, float DeltaTime)
{
    const FVector Position = PC.GetPawn()->GetActorLocation();
    const FSDBGameplayView View(PC);
    ActivePatrols = 0;
    int32 Assigned = 0;
    bPatrolNearby = false;
    Officers.Reset();
    // Dispatch order gives the original car the close pursuit role.
    FVector FirstApproach = FVector::ZeroVector;
    for (int32 I=0; I<Patrols.Num(); ++I)
    {
        auto& Patrol = Patrols[I];
        const double Range = Patrol.bStandingDown ? 6500. : 18500.;
        const auto Clear = [&](USDBEnemyComponent* NPC)
        {
            if (!NPC) return true;
            AActor* Pawn = NPC->GetOwner();
            return FVector::Dist2D(Position,Pawn->GetActorLocation())>Range &&
                !Pawn->WasRecentlyRendered(1.5f) && View.IsOutside(Pawn->GetActorLocation(),180.f);
        };
        // Foot officers remain active. The stolen vehicle no longer belongs to
        // dispatch, even when the case ends or the player leaves the vehicle.
        if (Patrol.bCarTaken)
        {
            if (Clear(Patrol.Driver.Get()) && Clear(Patrol.Passenger.Get()))
            {
                Patrol.Retire();
                Patrols.RemoveAt(I--);
            }
            else if (!Patrol.bStandingDown)
            {
                for (auto Member : {Patrol.Driver, Patrol.Passenger})
                    if (Member.IsValid() && Member->GetEnemyState() != ESDBEnemyState::Defeated)
                        Officers.AddUnique(Member);
            }
            continue;
        }
        if (!Patrol.Car.IsValid() || ((Patrol.bStandingDown || !Patrol.IsActive()) &&
            Clear(Patrol.Driver.Get()) && Clear(Patrol.Passenger.Get()) &&
            View.CanRelease(*Patrol.Car,Position,Range,Now,Patrol.HiddenSince)))
        {
            Patrol.Retire();
            Patrols.RemoveAt(I--);
            continue;
        }
        Patrol.Update(PC,Pursuit,Now,DeltaTime,Assigned);
        if (Patrol.bStandingDown) continue;
        if (Patrol.Driver.IsValid() || Patrol.Passenger.IsValid())
        {
            if (!Assigned) FirstApproach = (Patrol.Car->GetActorLocation() - Pursuit.Lead).GetSafeNormal2D();
            ++Assigned;
        }
        if (Patrol.IsActive() && Patrol.MovingCrew())
        {
            ++ActivePatrols;
            if (FVector::Dist2D(Position,Patrol.Car->GetActorLocation())<6500.) bPatrolNearby=true;
        }
        if (Patrol.Driver.IsValid() && Patrol.Left.State==FSDBNPCSeat::EState::Foot)
            Officers.AddUnique(Patrol.Driver);
        if (Patrol.Passenger.IsValid() && Patrol.Right.State==FSDBNPCSeat::EState::Foot)
            Officers.AddUnique(Patrol.Passenger);
    }
    const int32 Desired = Level==ESDBWantedLevel::Lethal ? 3 : 1;
    if (Level == ESDBWantedLevel::Clear || IsSearching() || Assigned >= Desired || Patrols.Num() >= 6)
    {
        CancelDispatch();
        return;
    }
    if (Now < NextPatrolAt || !PatrolAssets || !PatrolAssets->HasLoadCompleted()) return;
    if (PendingLevel != Level) CancelDispatch();
    PendingLevel = Level;
    const auto Result = PendingPatrol.PrepareDispatch(PC, Assigned, FirstApproach);
    if (Result == FSDBPolicePatrol::EDispatch::Preparing) return;
    if (Result == FSDBPolicePatrol::EDispatch::Ready)
    {
        Patrols.Add(MoveTemp(PendingPatrol));
        PendingPatrol = FSDBPolicePatrol();
        PendingLevel = ESDBWantedLevel::Clear;
        ++ActivePatrols;
        NextPatrolAt = Now + (Assigned == 0 ? 1.75 : 2.75);
    }
    else
    {
        CancelDispatch();
        NextPatrolAt = Now + 1.;
    }
}

void USDBWantedComponent::DispatchOnFoot(ASDBPlayerController& PC, double Now)
{
    const int32 Count = Level == ESDBWantedLevel::Arrest ? 1 : Level == ESDBWantedLevel::Lethal ? 4 : 2;
    if (Officers.Num() >= Count || Now < NextDispatch || (IsSearching() && NextDispatch > 0.)) return;
    NextDispatch = Now + (Officers.Num() >= 2 ? 2. : .8);
    const FSDBGameplayView SpawnView(PC);
    APawn& Player = *PC.GetPawn();
    const auto* Capsule = Player.FindComponentByClass<UCapsuleComponent>();
    const float HalfHeight = Capsule ? Capsule->GetUnscaledCapsuleHalfHeight() : 95.f;
    const FCollisionQueryParams Query(SCENE_QUERY_STAT(SDBPoliceDispatch), false, &Player);
    const FCollisionObjectQueryParams Ground(ECC_WorldStatic);
    for (int32 Attempt = 0; Attempt < 12; ++Attempt)
    {
        const double Yaw = PC.GetControlRotation().Yaw + 145. + (SpawnIndex++ % 12) * 150.;
        const FVector Offset = FRotator(0, Yaw, 0).Vector() * (Attempt < 8 ? 3200. : 2400.);
        const FVector Point = Pursuit.Lead + Offset;
        if (FVector::DistSquared2D(Point, Player.GetActorLocation()) < FMath::Square(2300.)) continue;
        FHitResult Floor;
        if (!GetWorld()->LineTraceSingleByObjectType(Floor, Point + FVector(0, 0, 40),
            Point - FVector(0, 0, 255), Ground, Query) || Floor.ImpactNormal.Z < .75) continue;
        const FVector Center = Floor.ImpactPoint + FVector(0, 0, HalfHeight + 4.f);
        if (!SpawnView.IsOutside(Center, HalfHeight + 70.f)) continue;
        if (GetWorld()->OverlapBlockingTestByChannel(Center, FQuat::Identity, ECC_Pawn,
            FCollisionShape::MakeCapsule(42.f, HalfHeight), Query)) continue;
        if (GetWorld()->LineTraceTestByObjectType(Center, Pursuit.Lead, Ground, Query)) continue;
        if (auto* Officer = USDBEnemyComponent::SpawnOfficer(Player, FTransform((-Offset).Rotation(), Center),
            *PC.Weapons, Level))
        {
            Officers.Add(Officer);
            return;
        }
    }
}

bool USDBWantedComponent::IsStunned() const
{
    const auto* PC = Cast<ASDBPlayerController>(GetOwner());
    const auto* Recovery = PC && PC->GetPawn() ?
        PC->GetPawn()->FindComponentByClass<USDBVehicleImpactRecoveryComponent>() : nullptr;
    return Recovery && Recovery->IsStunRagdoll();
}

void USDBWantedComponent::ReleaseTaser()
{
    if (IsValid(Taser))
    {
        Taser->SetPawn(nullptr);
        Taser->DestroyComponent();
    }
    Taser = nullptr;
    AimingOfficer.Reset();
    FiredAt = -1.;
    CaptureProgress = 0.f;
    CapturingOfficer.Reset();
}

FVector USDBWantedComponent::GetRestraintPoint(const APawn& Player)
{
    // The Mover capsule stays at the fall origin while the body can slide away.
    FVector Goal = Player.GetActorLocation();
    if (const auto* Mesh = USDBWeaponOverlayAnimInstance::FindCharacterMesh(Player))
    {
        const FVector Wrists = (Mesh->GetSocketLocation(TEXT("hand_l"))+Mesh->GetSocketLocation(TEXT("hand_r")))*.5;
        Goal.X = Wrists.X;
        Goal.Y = Wrists.Y;
    }
    return Goal;
}

void USDBWantedComponent::UpdateCapture(ASDBPlayerController& PC, float DeltaTime, bool bMoving)
{
    const double Now = GetWorld()->GetTimeSeconds();
    const bool bDriving = PC.VehicleDriver->IsSeated();
    const bool bOnFoot = !PC.VehicleDriver->BlocksOnFootActions();
    const bool bStunned = IsStunned();
    APawn& Player = *PC.GetPawn();
    const bool bTaser = Level == ESDBWantedLevel::Subdue && bOnFoot && !bStunned;
    const bool bEligible = bTaser ? Now >= NextStun : (bOnFoot || bDriving) && !bMoving;
    USDBEnemyComponent* Closest = nullptr;
    const FVector Contact = bStunned ? GetRestraintPoint(Player) : Player.GetActorLocation();
    const double Range = bTaser ? TaserReach : bDriving ? 275. : bStunned ? 125. : 165.;
    double Nearest = Range;
    if (bEligible && (bStunned || !USDBVehicleImpactRecoveryComponent::IsRecovering(&Player)))
    {
        for (const auto& Officer : Officers)
        {
            if (!Officer.IsValid() || Officer->GetEnemyState() == ESDBEnemyState::Defeated) continue;
            const auto* Pawn = Cast<APawn>(Officer->GetOwner());
            if (!Pawn || USDBVehicleImpactRecoveryComponent::IsRecovering(Pawn)) continue;
            const double Distance = FVector::Dist(Pawn->GetActorLocation(), Contact);
            if (Distance > Range || (bTaser && Distance < TaserClearance) || !Officer->CanSee(Player)) continue;
            // A partner getting closer must not restart an ongoing draw or arrest.
            if (Officer.Get() == CapturingOfficer.Get())
            {
                Closest = Officer.Get();
                break;
            }
            if (Distance <= Nearest)
            {
                Closest = Officer.Get();
                Nearest = Distance;
            }
        }
    }
    if (AimingOfficer.IsValid() && FiredAt < 0. && (!bTaser || Closest != AimingOfficer.Get()))
        ReleaseTaser();
    if (!Closest || Closest != CapturingOfficer.Get()) CaptureProgress = 0.f;
    CapturingOfficer = Closest;
    if (!Closest) return;
    if (!bTaser)
    {
        CaptureProgress += DeltaTime / (bStunned ? .35f : 1.25f);
        if (CaptureProgress >= 1.f)
        {
            if (bOnFoot)
            {
                auto* Subject = USDBWeaponOverlayAnimInstance::FindCharacterMesh(Player);
                auto* Fit = Closest->GetOwner()->FindComponentByClass<USDBFittedPose>();
                if (Subject && Fit) Fit->BeginCuff(*Subject);
            }
            PC.Arrest(Level == ESDBWantedLevel::Subdue);
        }
        return;
    }

    // One designated shooter until discharge or loss of sight.
    auto* OfficerPawn = CastChecked<APawn>(Closest->GetOwner());
    auto* Controller = OfficerPawn->GetController();
    if (!Controller || !TaserDefinition || !TaserDefinition->TaserModel) return;
    if (!IsValid(Taser))
    {
        Taser = NewObject<USDBWeaponComponent>(Controller);
        Taser->WeaponDefinitions.Add(TaserDefinition);
        Taser->OverlayClass = PC.Weapons->OverlayClass;
        Controller->AddInstanceComponent(Taser);
        Taser->RegisterComponent();
        Taser->SetPawn(OfficerPawn);
        Taser->EquipWeapon(0);
        AimingOfficer = Closest;
        DrawnAt = Now;
        FiredAt = -1.;
    }
    const auto* Body = USDBWeaponOverlayAnimInstance::FindCharacterMesh(Player);
    Taser->SetAITarget(&Player, Body ? Body->GetSocketLocation(TEXT("spine_03")) : Player.GetActorLocation());
    if (Taser->WeaponState == ESDBWeaponState::Ready)
        CaptureProgress = FMath::Min(1.f, CaptureProgress + DeltaTime / .75f);
    if (CaptureProgress >= 1.f && Taser->TryDischargeTaser(Player))
    {
        FiredAt = Now;
        NextStun = Now + 4.;
        CaptureProgress = 0.f;
        CapturingOfficer.Reset();
    }
    else if (Now - DrawnAt > 3.5)
    {
        // Muzzle still obstructed or the subject moved behind the officer. Reposition.
        ReleaseTaser();
        NextStun = Now + .65;
    }
}

void USDBWantedComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* TickFunction)
{
    Super::TickComponent(DeltaTime, TickType, TickFunction);
    auto& PC = *CastChecked<ASDBPlayerController>(GetOwner());
    const double Now = GetWorld()->GetTimeSeconds();
    if (Taser)
    {
        if (!IsValid(Taser) || !AimingOfficer.IsValid() ||
            AimingOfficer->GetEnemyState() == ESDBEnemyState::Defeated)
            ReleaseTaser();
        else if (FiredAt >= 0. && Now - FiredAt > .32)
        {
            if (Taser->WeaponState == ESDBWeaponState::Ready)
            {
                Taser->SetAITarget(nullptr);
                Taser->HolsterWeapon();
            }
            if (Taser->WeaponState == ESDBWeaponState::Holstered || Now - FiredAt > 1.5)
                ReleaseTaser();
        }
    }
    if (PC.IsDefeated())
    {
        CancelDispatch();
        // Leave the responders in the scene during the restart notice.
        for (auto& Patrol : Patrols)
            if (!Patrol.bCarTaken && Patrol.Car.IsValid()) Patrol.Car->Park();
        ReleaseTaser();
        SetComponentTickEnabled(false);
        return;
    }
    if (!PC.GetPawn())
    {
        ClearWanted();
        return;
    }
    const FVector Position = PC.GetPawn()->GetActorLocation();
    ProcessReports(Now, Position);
    if (Level == ESDBWantedLevel::Clear)
    {
        if (bHanbit && !Patrols.IsEmpty())
            UpdatePatrols(PC, Now, DeltaTime);
        if (Reports.IsEmpty() && Patrols.IsEmpty())
            SetComponentTickEnabled(false);
        return;
    }
    Officers.RemoveAll([](const TWeakObjectPtr<USDBEnemyComponent>& Officer)
    {
        return !Officer.IsValid() || Officer->GetEnemyState() == ESDBEnemyState::Defeated;
    });
    const bool bMoving = FVector::Dist2D(Position, PreviousPosition) > 65. * DeltaTime;
    PreviousPosition = Position;
    // Hideout combat suppresses incidental new reports, never an existing pursuit.
    if (bHanbit) UpdatePatrols(PC, Now, DeltaTime);
    if ((Pursuit.Advance(Now,EscapeSeconds) && !IsReportPending()) ||
        (Pursuit.Phase==FSDBPursuit::EPhase::Dispatch && Now-Pursuit.Dispatched>120.))
    {
        ClearWanted();
        return;
    }
    if (Pursuit.Phase==FSDBPursuit::EPhase::Chase && Level == ESDBWantedLevel::Arrest && (!Officers.IsEmpty() || ActivePatrols > 0))
    {
        FlightTime = bMoving ? FlightTime + DeltaTime : FMath::Max(0.f, FlightTime - DeltaTime * 2.f);
        if (FlightTime >= FlightSeconds) RaiseTo(ESDBWantedLevel::Subdue);
    }
    if (!bHanbit) DispatchOnFoot(PC, Now);
    for (int32 I = 0; I < Officers.Num(); ++I)
    {
        Officers[I]->SetPoliceSlot(I);
        if (Level == ESDBWantedLevel::Lethal) Officers[I]->AuthorizePistol(*PC.Weapons);
    }
    if (Pursuit.Phase==FSDBPursuit::EPhase::Chase && (Level == ESDBWantedLevel::Arrest || Level == ESDBWantedLevel::Subdue))
        UpdateCapture(PC, FMath::Min(DeltaTime, .2f), bMoving);
    else if (Taser) ReleaseTaser();
}

void USDBWantedComponent::ClearWanted()
{
    CancelDispatch();
    SetComponentTickEnabled(false);
    ReleaseTaser();
    if (auto* City=GetWorld()->GetSubsystem<USDBCrimeSubsystem>()) City->Cancel();
    Level = ESDBWantedLevel::Clear;
    Pursuit=FSDBPursuit();
    Reports.Reset();
    FlightTime = CaptureProgress = 0.f;
    NextStun = NextCoverScan = NextShot = 0.;
    for (auto& Patrol : Patrols) Patrol.StandDown();
    ActivePatrols = 0;
    bPatrolNearby = false;
    NextPatrolAt = 0.;
    PatrolAssets.Reset();
    CapturingOfficer.Reset();
    for (const auto& Officer : Officers)
        if (Officer.IsValid() && Officer->GetEnemyState() != ESDBEnemyState::Defeated)
        {
            if (!bHanbit) Officer->GetOwner()->Destroy();
        }
    Officers.Reset();
    SetComponentTickEnabled(!Patrols.IsEmpty());
}

void USDBWantedComponent::EndPlay(const EEndPlayReason::Type Reason)
{
    for (const auto& Source : PoliceBlockers)
        if (Source.IsValid()) Source->OnEndPlay.RemoveDynamic(this, &ThisClass::OnBlockerEndPlay);
    PoliceBlockers.Reset();
    for (auto& Patrol : Patrols) Patrol.Retire();
    Patrols.Reset();
    bHanbit = false;
    ClearWanted();
    Super::EndPlay(Reason);
}
