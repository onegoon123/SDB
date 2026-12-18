#include "AI/SDBCityAI.h"

#include "AI/SDBEnemyComponent.h"
#include "AI/SDBNPCComponent.h"
#include "Engine/StreamableManager.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Kismet/GameplayStatics.h"
#include "MetaHumanInstance.h"
#include "Missions/SDBMissionComponent.h"
#include "Player/SDBPlayerController.h"
#include "TimerManager.h"
#include "Vehicles/SDBDrivableVehicle.h"
#include "Weapons/SDBWeaponComponent.h"
#include "World/SDBTrafficCitizen.h"

namespace
{
bool CanWitness(const ASDBTrafficCitizen& Citizen,const APawn& Player)
{
    const FVector Diff = Player.GetActorLocation()-Citizen.GetActorLocation();
    if (Citizen.IsDown() || Citizen.IsInImpact() || Citizen.IsDriving() || Diff.SizeSquared()>FMath::Square(4500.)) return false;
    if (Diff.Size2D()>280. && FVector::DotProduct(Diff.GetSafeNormal2D(),Citizen.GetActorForwardVector())<-.15) return false;
    FCollisionQueryParams Q(SCENE_QUERY_STAT(SDBWitness),false,&Citizen);
    Q.AddIgnoredActor(&Player);
    if (Player.GetAttachParentActor()) Q.AddIgnoredActor(Player.GetAttachParentActor());
    return !Citizen.GetWorld()->LineTraceTestByChannel(Citizen.GetActorLocation()+FVector(0,0,63),
        Player.GetActorLocation()+FVector(0,0,48),ECC_Visibility,Q);
}
}

void USDBCrimeSubsystem::Cancel()
{
    GetWorld()->GetTimerManager().ClearTimer(Call);
    if (WitnessPawn.IsValid()) WitnessPawn->EndCall();
    WitnessPawn.Reset();
    Finish = 0.;
}

void USDBCrimeSubsystem::Witness(ASDBPlayerController& PC, ESDBCrime Crime, AActor* Victim)
{
    APawn* Player=PC.GetPawn();
    if (!Player || PC.IsDefeated()) return;
    const FVector Point=Player->GetActorLocation();
    const double Now=GetWorld()->GetTimeSeconds();
    auto* Pursuits=GetWorld()->GetSubsystem<USDBPursuitSubsystem>();
    Pursuits->Disturb(Point);
    if (auto* Citizen = Cast<ASDBTrafficCitizen>(Victim))
        if (Crime!=ESDBCrime::KillCitizen) Citizen->React(*Player,Crime!=ESDBCrime::VehicleTheft);
    if (!PC.Wanted->IsPoliceEnabled() ||
        (Pursuits->GangActive() && Crime!=ESDBCrime::InjureOfficer && Crime!=ESDBCrime::KillOfficer)) return;
    if (Crime==ESDBCrime::InjureOfficer || Crime==ESDBCrime::KillOfficer ||
        (PC.Wanted->Pursuit.Phase==FSDBPursuit::EPhase::Chase && Now-PC.Wanted->Pursuit.LastObservation<.2))
    {
        PC.Wanted->ReceiveCall(Crime,Point,Now);
        PC.Wanted->Sighted(*Player);
        return;
    }
    // A more serious event can upgrade the same call only if this caller saw it.
    if (WitnessPawn.IsValid())
    {
        if (Crime>Pending && CanWitness(*WitnessPawn,*Player))
        {
            Pending=Crime;
            Location=Point;
            WitnessedAt=Now;
        }
        return;
    }
    for (TActorIterator<ASDBTrafficCitizen> It(GetWorld()); It; ++It)
    {
        auto* NPC=It->FindComponentByClass<USDBNPCComponent>();
        if (!NPC || !CanWitness(**It,*Player) || FMath::FRand()>=NPC->ReportChance) continue;
        Pending=Crime;
        Location=Point;
        WitnessedAt=Now;
        Expires=Now+19.;
        WitnessPawn=*It;
        UE_LOG(LogTemp,Display,TEXT("NPC: witness %s accepted event %d"),*It->GetName(),int32(Crime));
        Finish=0.;
        GetWorld()->GetTimerManager().SetTimer(Call,this,&ThisClass::UpdateCall,.2f,true);
        break;
    }
}

void USDBCrimeSubsystem::UpdateCall()
{
    auto* PC=Cast<ASDBPlayerController>(GetWorld()->GetFirstPlayerController());
    auto* Person=WitnessPawn.Get();
    const double Now=GetWorld()->GetTimeSeconds();
    if (!PC || !PC->GetPawn() || !PC->Wanted->IsPoliceEnabled() || !Person || Person->IsDown() ||
        Person->IsDriving() || Now>Expires || GetWorld()->GetSubsystem<USDBPursuitSubsystem>()->GangActive())
    {
        Cancel();
        return;
    }
    if (Person->IsEscaping() || Person->IsReacting())
    {
        if (Finish>0.) { Person->EndCall(); Finish=0.; }
        return;
    }
    if (Finish==0.)
    {
        if (FVector::Dist2D(Person->GetActorLocation(),PC->GetPawn()->GetActorLocation())<350.) return;
        Finish=Now+FMath::FRandRange(3.f,4.8f);
        Person->BeginCall(Finish-Now);
        UE_LOG(LogTemp,Display,TEXT("NPC: phone call started by %s"),*Person->GetName());
    }
    else if (Now>=Finish)
    {
        PC->Wanted->ReceiveCall(Pending,Location,WitnessedAt);
        UE_LOG(LogTemp,Display,TEXT("NPC: phone call completed, crime %d"),int32(Pending));
        Cancel();
    }
}

ASDBGangTerritory::ASDBGangTerritory()
{
    SetRootComponent(CreateDefaultSubobject<USceneComponent>(TEXT("Area")));
    Posts={FVector(-550,740,106),FVector(-550,420,106)};
}

bool ASDBGangTerritory::Inside(const FVector& Location) const
{
    const FVector P=GetActorTransform().InverseTransformPosition(Location).GetAbs();
    return P.X<Bounds.X && P.Y<Bounds.Y && P.Z<Bounds.Z;
}

void ASDBGangTerritory::Disturb(const FVector& Position)
{
    if (Inside(Position)) DisturbedUntil=GetWorld()->GetTimeSeconds()+2.;
}

bool ASDBGangTerritory::SpawnCrew(ASDBPlayerController& PC)
{
    if (Posts.IsEmpty()) return false;
    UClass* Sedan=LoadClass<ASDBDrivableVehicle>(nullptr,TEXT("/Game/Vehicles/Sedan/BP_SDBSedan.BP_SDBSedan_C"));
    if (!Sedan) return false;
    FActorSpawnParameters Params;
    Params.ObjectFlags|=RF_Transient;
    Params.OverrideLevel=GetWorld()->PersistentLevel;
    Params.SpawnCollisionHandlingOverride=ESpawnActorCollisionHandlingMethod::AdjustIfPossibleButDontSpawnIfColliding;
    const FTransform Frame=GetActorTransform();
    Crew.Garage=Frame.TransformPosition(Parking);
    Crew.Entrance=Frame.TransformPosition(Door);
    Crew.bGang=true;
    Crew.Car=GetWorld()->SpawnActor<ASDBDrivableVehicle>(Sedan,Crew.Garage,Frame.Rotator(),Params);
    if (!Crew.Car.IsValid()) return false;
    Crew.Car->Park();
    Crew.Car->Tags.AddUnique(TEXT("SDB.Gang.Vehicle"));
    for (int32 I=0; I<FMath::Min(Posts.Num(),2); ++I)
    {
        const FTransform At(Frame.Rotator()+FRotator(0,90,0),Frame.TransformPosition(Posts[I]));
        auto* Member=USDBEnemyComponent::SpawnHideoutGuard(*PC.GetPawn(),At,*PC.Weapons,true,false);
        if (!Member) { ResetCrew(); return false; }
        (I ? Crew.Passenger : Crew.Driver)=Member;
    }
    bSpawned=true;
    return true;
}

// The existing entrance BP follows the player. While a crew passes, move the same
// two hinges and hand the current angle back to the BP for its normal closing motion.
void ASDBGangTerritory::OpenEntrance(float Dt)
{
    if (!Gate.IsValid())
    {
        TArray<AActor*> Gates;
        UGameplayStatics::GetAllActorsWithTag(this,TEXT("SDB.Hanbit.Club840.Front"),Gates);
        if (Gates.IsEmpty()) return;
        Gate=Gates[0];
        if (!Gate->IsActorTickEnabled()) { Gate.Reset(); return; }
        Gate->SetActorTickEnabled(false);
        OpenAngle=0.;
        for (auto* Part : TInlineComponentArray<USceneComponent*>(Gate.Get()))
            if (Part->GetFName()==TEXT("LeftHinge")) OpenAngle=Part->GetRelativeRotation().Yaw;
    }
    const double Goal=OpenAngle<0. ? -84. : 84.;
    OpenAngle=FMath::FInterpConstantTo(OpenAngle,Goal,double(Dt),330.);
    for (auto* Part : TInlineComponentArray<USceneComponent*>(Gate.Get()))
    {
        if (Part->GetFName()==TEXT("LeftHinge")) Part->SetRelativeRotation(FRotator(0,OpenAngle,0));
        if (Part->GetFName()==TEXT("RightHinge")) Part->SetRelativeRotation(FRotator(0,-OpenAngle,0));
    }
}

void ASDBGangTerritory::ReleaseEntrance()
{
    if (!Gate.IsValid()) return;
    if (const auto* Angle=FindFProperty<FDoubleProperty>(Gate->GetClass(),TEXT("Travel")))
        Angle->SetPropertyValue_InContainer(Gate.Get(),OpenAngle);
    Gate->SetActorTickEnabled(true);
    Gate.Reset();
}

void ASDBGangTerritory::ResetCrew()
{
    ReleaseEntrance();
    Crew.Retire();
    Crew=FSDBPolicePatrol();
    Case=FSDBPursuit();
    bSpawned=false;
    bAtHome=true;
    DisturbedUntil=0.;
}

void ASDBGangTerritory::EndPlay(const EEndPlayReason::Type Reason)
{
    ResetCrew();
    Super::EndPlay(Reason);
}

void ASDBGangTerritory::Step(ASDBPlayerController& PC,double Time,float Dt)
{
    APawn& Player=*PC.GetPawn();
    const FVector P=Player.GetActorLocation();
    const bool Near=FVector::Dist2D(P,GetActorLocation())<9500.;
    const bool Mission=PC.Mission && PC.Mission->HasPresentation() &&
        !PC.Mission->IsAvailable() && !PC.Mission->HasWon();
    if (Mission || PC.IsDefeated())
    {
        if (bSpawned) ResetCrew();
        return;
    }
    if (!bSpawned)
    {
        if (!Near || Time<NextSpawn) return;
        NextSpawn=Time+3.;
        FHitResult Floor;
        const FVector At=GetActorTransform().TransformPosition(Parking);
        if (!GetWorld()->LineTraceSingleByObjectType(Floor,At+FVector(0,0,50),At-FVector(0,0,140),
                FCollisionObjectQueryParams(ECC_WorldStatic)) || !SpawnCrew(PC)) return;
    }
    const bool Local=Inside(P);
    const bool Police=PC.Wanted->Level!=ESDBWantedLevel::Clear;
    int32 Living=0;
    bool Seen=false;
    for (auto Member : {Crew.Driver,Crew.Passenger})
    {
        if (!Member.IsValid() || Member->GetEnemyState()==ESDBEnemyState::Defeated) continue;
        ++Living;
        if (!Member->GetOwner()->GetAttachParentActor() &&
            FVector::Dist2D(Member->GetOwner()->GetActorLocation(),P)<4200. && Member->CanSee(Player)) Seen=true;
    }
    if (!Living)
    {
        Case=FSDBPursuit();
        if (!Near) ResetCrew();
        return;
    }
    if (!Police && ((Seen && (Local || Case.InProgress())) || (Time<DisturbedUntil && Local)))
    {
        if (!Case.InProgress()) GetWorld()->GetSubsystem<USDBCrimeSubsystem>()->Cancel();
        Case.See(P,Player.GetAttachParentActor()!=nullptr,Time);
        Crew.bReturningHome=false;
        bAtHome=false;
    }
    if (Case.Advance(Time,SearchSeconds) || (Police && Case.InProgress()))
    {
        Case.Phase=FSDBPursuit::EPhase::Return;
        Crew.bReturningHome=true;
    }
    if (Crew.bReturningHome && Crew.OnFoot() && (FVector::Dist2D(Crew.Garage,Crew.Car.IsValid() ?
        Crew.Car->GetActorLocation() : Crew.Garage)<650. || !Crew.IsActive()))
    {
        Case=FSDBPursuit();
        Crew.bReturningHome=false;
        bAtHome=true;
    }
    bool Crossing=false;
    for (auto Member : {Crew.Driver,Crew.Passenger})
    {
        if (!Member.IsValid() || Member->GetEnemyState()==ESDBEnemyState::Defeated ||
            Member->GetOwner()->GetAttachParentActor()) continue;
        const FVector Here=Member->GetOwner()->GetActorLocation();
        if (FVector::Dist2D(Here,*Crew.Entrance)<460. && (!bAtHome || !Inside(Here))) Crossing=true;
    }
    if (Crossing) OpenEntrance(Dt);
    else ReleaseEntrance();
    if (bAtHome || (Case.InProgress() && Crew.OnFoot() && Local && Seen))
    {
        int32 Index=0;
        for (auto Member : {Crew.Driver,Crew.Passenger})
        {
            const int32 Slot=Index++;
            if (!Member.IsValid() || !Posts.IsValidIndex(Slot)) continue;
            const FVector Here=Member->GetOwner()->GetActorLocation();
            if (Local && Seen) Member->ReleaseWalk();
            else if (!Inside(Here) && FVector::Dist2D(Here,*Crew.Entrance)>165.) Member->CommandWalk(*Crew.Entrance);
            else Member->CommandWalk(GetActorTransform().TransformPosition(Posts[Slot]));
        }
        if (!Near && !Case.InProgress() && FVector::Dist2D(P,GetActorLocation())>18500.) ResetCrew();
        return;
    }
    if (Crew.Car.IsValid())
    {
        Crew.Update(PC,Case,Time,Dt,0);
        // Do not steer at the street through a wall, even if the player has
        // disappeared and a different search point has just been assigned.
        for (auto Member : {Crew.Driver,Crew.Passenger})
            if (Member.IsValid() && !Member->GetOwner()->GetAttachParentActor() &&
                Inside(Member->GetOwner()->GetActorLocation()) && !Local)
            {
                const FTransform Frame=GetActorTransform();
                const FVector LocalPos=Frame.InverseTransformPosition(Member->GetOwner()->GetActorLocation());
                // Line up in the aisle before crossing the door frame.
                const FVector Aisle(Door.X,Door.Y-470.,Door.Z);
                Member->CommandWalk(FMath::Abs(LocalPos.X-Door.X)>110. && LocalPos.Y<Door.Y-210.
                    ? Frame.TransformPosition(Aisle) : *Crew.Entrance);
            }
    }
}

int32 USDBPursuitSubsystem::DrawAppearance(ESDBNPCGroup Group, int32 Count)
{
    check(Count > 0);
    FAppearanceDeck& Deck = AppearanceDecks.FindOrAdd(Group);
    if (Deck.Size != Count || Deck.Remaining.IsEmpty())
    {
        Deck.Size = Count;
        Deck.Remaining.Reset(Count);
        for (int32 I = 0; I < Count; ++I) Deck.Remaining.Add(I);
        // A new cycle must not give both occupants of a car the same face.
        if (Deck.Remaining.IsValidIndex(Deck.Last)) Deck.Remaining.Swap(Deck.Last, Count - 1);
    }
    int32 Available = Deck.Remaining.Num();
    if (Available > 1 && Deck.Remaining.Last() == Deck.Last) --Available;
    const int32 Pick = FMath::RandHelper(Available);
    Deck.Last = Deck.Remaining[Pick];
    Deck.Remaining.RemoveAtSwap(Pick, 1, EAllowShrinking::No);
    return Deck.Last;
}

bool USDBPursuitSubsystem::IsLoadingAppearances() const
{
    return AppearanceAssets && !AppearanceAssets->WasCanceled() &&
        (!AppearanceAssets->HasLoadCompleted() || NextAppearance != INDEX_NONE);
}

void USDBPursuitSubsystem::OnWorldBeginPlay(UWorld& World)
{
    Super::OnWorldBeginPlay(World);
    bHanbit=World.GetNetMode()==NM_Standalone &&
        UWorld::RemovePIEPrefix(World.GetPackage()->GetName())==TEXT("/Game/Maps/L_SDB_HanbitOpenWorld");
    if (!bHanbit) return;
    AppearanceAssets=USDBNPCComponent::Preload();
    if (AppearanceAssets) NextAppearance = 0;
    FActorSpawnParameters Params;
    Params.ObjectFlags|=RF_Transient;
    Params.OverrideLevel=World.PersistentLevel;
    for (TActorIterator<ASDBGangTerritory> It(&World); It; ++It) { Club=*It; break; }
    if (!Club.IsValid())
        Club=World.SpawnActor<ASDBGangTerritory>(ASDBGangTerritory::StaticClass(),
            FVector(-131481.324867,-60790.360992,10),FRotator(0,21.49226760864259,0),Params);

    // Metres in the Hanbit survey. Local +Y faces the truck entrance.
    struct FSite { int32 Id; const TCHAR* Name; int32 X, Y, Yaw; int32 Guards; int32 Reward; bool Armed; bool Rifles = false; };
    static constexpr FSite Sites[] = {
        {1,  TEXT("서부물류"), -1505, -835,   0, 12, 50000, false},
        {2,  TEXT("서문창고"), -1220,  -25,   0, 5, 30000, false},
        {3,  TEXT("금성인쇄"),  -595, -785,   0, 12, 100000, true},
        {4,  TEXT("중앙운수"),  -155, -575,   0, 4, 30000, false},
        {5,  TEXT("북부화물"),   110,-1080,   0, 14, 200000, true, true},
        {6,  TEXT("동광유통"),   380,  120, 180, 10, 100000, true},
        {7,  TEXT("강동창고"),   925, -510,   0, 10, 50000, false},
        {8,  TEXT("동부물류"),  1285,  685, 180, 16, 200000, true, true},
        {9,  TEXT("남부화물"),   235,  900, 180, 10, 50000, false},
        {10, TEXT("공원운수"),  -590,  840,   0, 12, 100000, true},
    };
    for (const auto& S : Sites)
    {
        auto* Site = World.SpawnActor<ASDBHideout>(ASDBHideout::StaticClass(),
            FVector(S.X*100.,S.Y*100.,6.), FRotator(0,S.Yaw,0), Params);
        if (!Site) continue;
        Site->SiteId = S.Id;
        Site->SiteName = S.Name;
        Site->CashReward = S.Reward;
        Site->bHasFirearms = S.Armed;
        Site->bHasRifles = S.Rifles;
        Site->BuildYard();
        // Spread the smaller squads across the original authored posts.
        if (Site->Posts.Num() > S.Guards)
        {
            for (int32 I = 0; I < S.Guards; ++I)
                Site->Posts[I] = Site->Posts[I * Site->Posts.Num() / S.Guards];
            Site->Posts.SetNum(S.Guards);
        }
        Hideouts.Add(Site);
    }
    for (ULevel* Level : World.GetLevels()) ClearYardPlanting(Level, &World);
    FWorldDelegates::LevelAddedToWorld.AddUObject(this, &USDBPursuitSubsystem::ClearYardPlanting);
}

ASDBHideout* USDBPursuitSubsystem::NearestHideout(const FVector& Location) const
{
    ASDBHideout* Best = nullptr;
    double BestDistance = TNumericLimits<double>::Max();
    for (const auto& Weak : Hideouts)
        if (auto* Site = Weak.Get())
        {
            const double Distance = FVector::DistSquared2D(Site->GetActorLocation(),Location);
            if (Distance < BestDistance) { BestDistance = Distance; Best = Site; }
        }
    return Best;
}

bool USDBPursuitSubsystem::GangActive() const
{
    return (Club.IsValid() && Club->Engaged()) || Hideouts.ContainsByPredicate([](const auto& Site){ return Site.IsValid() && Site->Engaged(); });
}

void USDBPursuitSubsystem::Disturb(const FVector& Position)
{
    if (Club.IsValid()) Club->Disturb(Position);
    if (auto* Site = NearestHideout(Position)) Site->Disturb(Position);
}

void USDBPursuitSubsystem::Tick(float Dt)
{
    if (NextAppearance != INDEX_NONE && AppearanceAssets->HasLoadCompleted())
    {
        // Cooked instances normally have cached output. Editor instances can still
        // need a synchronous wardrobe assembly on first use, even after streaming.
        TArray<UMetaHumanInstance*> Instances;
        AppearanceAssets->GetLoadedAssets(Instances);
        const double Until = FPlatformTime::Seconds() + .005;
        while (Instances.IsValidIndex(NextAppearance))
        {
            if (auto* Item = Instances[NextAppearance++])
                static_cast<void>(Item->GetAssemblyOutput());
            if (FPlatformTime::Seconds() >= Until) break;
        }
        if (NextAppearance >= Instances.Num())
        {
            NextAppearance = INDEX_NONE;
            UE_LOG(LogTemp, Display, TEXT("Hanbit NPC roster prepared: %d instances"), Instances.Num());
        }
    }
    Elapsed+=Dt;
    if (Elapsed<.1f) return;
    const float Step=Elapsed;
    Elapsed=0;
    auto* PC=Cast<ASDBPlayerController>(GetWorld()->GetFirstPlayerController());
    if (!PC || !PC->GetPawn() || !PC->Wanted || !PC->Weapons) return;
    const double Now=GetWorld()->GetTimeSeconds();
    if (Club.IsValid()) Club->Step(*PC,Now,Step);
    for (const auto& Site : Hideouts)
        if (Site.IsValid()) Site->Step(*PC,Now,Step);
    if (Now<NextThreat || PC->Weapons->WeaponState != ESDBWeaponState::Ready || !PC->Weapons->IsAiming()) return;
    NextThreat=Now+.4;
    const FVector Aim=PC->Weapons->GetAimTargetWorld();
    for (TActorIterator<ASDBTrafficCitizen> It(GetWorld()); It; ++It)
        if (FVector::Dist2D(It->GetActorLocation(),Aim)<85. && CanWitness(**It,*PC->GetPawn()))
            It->React(*PC->GetPawn(),false);
}
