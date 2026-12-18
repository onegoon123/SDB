#include "World/SDBStreetEvents.h"
#include "World/SDBTrafficCitizen.h"
#include "Animation/AnimSequence.h"
#include "Engine/SkeletalMesh.h"
#include "TimerManager.h"
#include "World/SDBHanbitRoads.h"
#include "Player/SDBPlayerController.h"
#include "Player/SDBFreeRoam.h"
#include "Player/SDBNavigationComponent.h"
#include "AI/SDBCityAI.h"
#include "AI/SDBNPCComponent.h"
#include "AI/SDBWantedComponent.h"
#include "Vehicles/SDBVehicleDriverComponent.h"
#include "Vehicles/SDBDrivableVehicle.h"
#include "Combat/SDBHealthComponent.h"
#include "Weapons/SDBWeaponComponent.h"
#include "Weapons/SDBWeaponDefinition.h"
#include "Components/StaticMeshComponent.h"
#include "Components/DecalComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Materials/MaterialInterface.h"
#include "Kismet/GameplayStatics.h"

USDBStreetEvents::USDBStreetEvents()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.TickInterval = .1f;
}

USDBStreetEvents* USDBStreetEvents::Find(const UObject& Context)
{
    auto* World = Context.GetWorld();
    auto* PC = World ? Cast<ASDBPlayerController>(World->GetFirstPlayerController()) : nullptr;
    return PC && PC->IsFreeRoaming() ? PC->FindComponentByClass<USDBStreetEvents>() : nullptr;
}

ASDBTrafficCitizen* USDBStreetEvents::Target(bool& Market) const
{
    Market = false;
    const auto& PC=*CastChecked<ASDBPlayerController>(GetOwner());
    if (!PC.CanUseOnFootActions() || !PC.GetPawn() || PC.Weapons->WeaponState!=ESDBWeaponState::Ready ||
        !PC.Weapons->IsAiming() || PC.IsDefeated() || PC.IsMoveInputIgnored()) return nullptr;
    const FVector Here=PC.GetPawn()->GetActorLocation();
    const FVector Aim=PC.Weapons->GetAimTargetWorld();
    const FVector View=PC.GetControlRotation().Vector().GetSafeNormal2D();
    ASDBTrafficCitizen* Best=nullptr;
    double Error=90.;
    for (TActorIterator<ASDBTrafficCitizen> It(GetWorld()); It; ++It)
    {
        if (It->IsDriving() || It->IsInImpact() || It->IsDown() || It->IsEscaping() || It->GetAttachParentActor() ||
            It->ActorHasTag(TEXT("Medic")) || Robbed.Contains(*It)) continue;
        const FVector P=It->GetActorLocation(), Delta=P-Here;
        if (Delta.Size()>550. || View.Dot(Delta.GetSafeNormal2D())<.70 || FMath::Abs(Aim.Z-P.Z)>125.) continue;
        const double D=FVector::Dist2D(P,Aim);
        if (D>=Error) continue;
        FCollisionQueryParams Q(SCENE_QUERY_STAT(Robbery),false,PC.GetPawn());
        Q.AddIgnoredActor(*It);
        if (GetWorld()->LineTraceTestByChannel(Here+FVector(0,0,42),P+FVector(0,0,25),ECC_Visibility,Q)) continue;
        Best=*It;
        Error=D;
    }
    const auto* Stop=SDBRoam::Nearby(PC);
    Market=!Best && Stop && Stop->Service==SDBRoam::EService::Market &&
        View.Dot(-FRotator(0,Stop->Yaw,0).Vector())>.4;
    return Best;
}

USDBStreetEvents::ETarget USDBStreetEvents::AimTarget()
{
    const auto& PC=*CastChecked<ASDBPlayerController>(GetOwner());
    const double Now=GetWorld()->GetTimeSeconds();
    if (!PC.Weapons->IsAiming()) return ETarget::None;
    if (const auto* TargetActor=BountyTarget.Get(); TargetActor && PC.GetPawn() &&
        TargetActor->GetDistanceTo(PC.GetPawn())<5500. &&
        FVector::DistSquared(PC.Weapons->GetAimTargetWorld(),TargetActor->GetActorLocation())<FMath::Square(108.))
        return ETarget::Bounty;
    if (Now>=NextPrompt)
    {
        PromptTarget=Target(bMarketPrompt);
        NextPrompt=Now+.08;
    }
    if (bMarketPrompt && Now<NextShop) return ETarget::Closed;
    return PromptTarget.IsValid() || bMarketPrompt ? ETarget::Cash : ETarget::None;
}

bool USDBStreetEvents::Interact()
{
    auto& PC=*CastChecked<ASDBPlayerController>(GetOwner());
    const double Now=GetWorld()->GetTimeSeconds();
    bool Market;
    auto* Person=Target(Market);
    if (!Person && !Market) return false;
    if (Market && Now<NextShop) return true;
    const int32 Money=Market ? 32000 : FMath::RandRange(3,9)*1000;
    if (Person)
    {
        Robbed.Add(Person);
        Person->React(*PC.GetPawn(),false);
    }
    else NextShop=Now+240.;
    auto& Cash=SDBRoam::Wallet(PC).Cash;
    Cash+=Money;
    const FVector Point=PC.GetPawn()->GetActorLocation();
    Watch(Point,Person);
    PC.Wanted->ReceiveCall(ESDBCrime::PublicGunfire,Point,Now,Market ? .4 : 2.5);
    return true;
}

bool USDBStreetEvents::Wear(bool Alternate)
{
    APawn* Pawn=CastChecked<ASDBPlayerController>(GetOwner())->GetPawn();
    if (!Pawn) return false;
    auto* Bottom=Pawn->FindFunction(TEXT("SetKHBottom"));
    auto* Shoes=Pawn->FindFunction(TEXT("SetKHShoes"));
    if (!Bottom || !Shoes || Bottom->ParmsSize!=sizeof(bool) || Shoes->ParmsSize!=sizeof(bool)) return false;
    Pawn->ProcessEvent(Bottom,&Alternate);
    Pawn->ProcessEvent(Shoes,&Alternate);
    Dressed=Pawn;
    bAlternate=Alternate;
    return true;
}

SDBRoam::ETradeResult USDBStreetEvents::Shop(const SDBRoam::FOffer& Offer)
{
    using SDBRoam::ETradeResult;
    auto& PC=*CastChecked<ASDBPlayerController>(GetOwner());
    if (!PC.CanUseOnFootActions() || !PC.GetPawn() || PC.VehicleDriver->IsSeated()) return ETradeResult::Locked;
    auto& Cash=SDBRoam::Wallet(PC).Cash;
    const FVector Here=PC.GetPawn()->GetActorLocation();
    if (Offer.Item==SDBRoam::EItem::SellCar)
    {
        ASDBDrivableVehicle* Sale=nullptr;
        double Best=520.;
        for (TActorIterator<ASDBDrivableVehicle> It(GetWorld()); It; ++It)
        {
            if (!It->ActorHasTag(TEXT("SDB.Stolen")) || It->IsDriveDisabled() || It->GetController() ||
                It->GetVelocity().Size()>30. || It->ActorHasTag(TEXT("SDB.Owned"))) continue;
            TArray<AActor*> Riders;
            It->GetAttachedActors(Riders);
            if (Riders.ContainsByPredicate([](AActor* A){return A && A->IsA<APawn>();})) continue;
            const double D=FVector::Dist(Here,It->GetActorLocation());
            if (D<Best) { Best=D; Sale=*It; }
        }
        if (!Sale || !Sale->Destroy()) return ETradeResult::NeedCar;
        Cash-=Offer.Price;
        return ETradeResult::Success;
    }
    if (Offer.Item==SDBRoam::EItem::Outfit)
    {
        if (!bOutfit && Cash<Offer.Price) return ETradeResult::NeedCash;
        if (!Wear(!bAlternate)) return ETradeResult::Unavailable;
        if (!bOutfit) Cash-=Offer.Price;
        bOutfit=true;
        return ETradeResult::Success;
    }
    if (Owned.IsValid() && !Owned->IsDriveDisabled())
    {
        PC.CityMap->SetDestination(Owned->GetActorLocation());
        return ETradeResult::Success;
    }
    if (!bPurchased && Cash<Offer.Price) return ETradeResult::NeedCash;
    auto* Car=Deliver(Here,false);
    if (!Car) return ETradeResult::Unavailable;
    Owned=Car;
    Car->Tags.AddUnique(TEXT("SDB.Owned"));
    if (!bPurchased) Cash-=Offer.Price;
    bPurchased=true;
    PC.CityMap->SetDestination(Car->GetActorLocation());
    return ETradeResult::Success;
}

void USDBStreetEvents::Bounty(int32 Site, int32 Slot, ASDBPlayerController& PC)
{
    if (Slot!=0 || Paid.Contains(Site)) return;
    Paid.Add(Site);
    BountyTarget.Reset();
    SDBRoam::Wallet(PC).Cash+=15000;
}

void USDBStreetEvents::Watch(const FVector& Point, AActor* Except)
{
    const double Now=GetWorld()->GetTimeSeconds();
    if (Now<NextScene) return;
    NextScene=Now+4.;
    int32 Count=0;
    for (TActorIterator<ASDBTrafficCitizen> It(GetWorld()); It && Count<3; ++It)
    {
        const FVector Here=It->GetActorLocation();
        const double Range=FVector::Dist(Point,Here);
        if (*It==Except || Range<270. || Range>1660. || !It->CanReuseWalker() || !It->ActorHasTag(TEXT("Walker"))) continue;
        FCollisionQueryParams Q(SCENE_QUERY_STAT(Incident),false,*It);
        if (GetWorld()->LineTraceTestByObjectType(Here+FVector(0,0,40),Point+FVector(0,0,50),FCollisionObjectQueryParams(ECC_WorldStatic),Q)) continue;
        It->ObserveIncident(Point,!Count);
        ++Count;
    }
}

bool USDBStreetEvents::TryDispute(ASDBTrafficCitizen& A, ASDBTrafficCitizen& B)
{
    const double Now=GetWorld()->GetTimeSeconds();
    if (Now<NextEvent || !A.ActorHasTag(TEXT("Walker")) || !B.ActorHasTag(TEXT("Walker")) ||
        A.GetDistanceTo(&B)>185. || FMath::FRand()>.32f) return false;
    NextEvent=Now+FMath::FRandRange(35.f,68.f);
    A.BeginDispute(B,true);
    B.BeginDispute(A,false);
    Watch(A.GetActorLocation(),&B);
    return true;
}

void USDBStreetEvents::Drop(const AActor& Victim, float Radius)
{
    UWorld* World=Victim.GetWorld();
    FHitResult Hit;
    const FVector P=Victim.GetActorLocation()+FVector(FMath::FRandRange(-9.f,9.f),FMath::FRandRange(-9.f,9.f),0.);
    if (!World->LineTraceSingleByObjectType(Hit,P,P-FVector(0,0,190),FCollisionObjectQueryParams(ECC_WorldStatic)) ||
        Hit.ImpactNormal.Z<.65f) return;
    auto* Material=LoadObject<UMaterialInterface>(nullptr,TEXT("/Game/Street/M_StreetDrop.M_StreetDrop"));
    if (!Material) return;
    FRotator Angle=(-Hit.ImpactNormal).Rotation();
    Angle.Roll=FMath::FRandRange(0.f,360.f);
    if (auto* Decal=UGameplayStatics::SpawnDecalAtLocation(World,Material,FVector(3.,Radius,Radius*.75),
        Hit.ImpactPoint,Angle,24.f))
    {
        Decal->SetFadeOut(16.f,7.f,false);
        Decal->SetFadeScreenSize(.002f);
    }
}

void USDBStreetEvents::Injured(APawn& Person, bool Bullet)
{
    if (Person.ActorHasTag(TEXT("Medic"))) return;
    const double Now=GetWorld()->GetTimeSeconds();
    const auto* Health=Person.FindComponentByClass<USDBHealthComponent>();
    if (!Health) return;
    const APawn* Player=CastChecked<ASDBPlayerController>(GetOwner())->GetPawn();
    if (Bullet && Now>=NextDrop && Player && Person.GetDistanceTo(Player)<3200.)
    {
        NextDrop=Now+.14;
        Drop(Person,Health->IsAlive()?9.f:23.f);
        if (Health->IsAlive() && Bleeds.Num()<8)
            Bleeds.Add(&Person,Now+4.);
    }
    auto* Citizen=Cast<ASDBTrafficCitizen>(&Person);
    if (!Citizen || !Health->IsAlive() || Citizen->IsDriving() || Citizen->GetAttachParentActor()) return;
    if (!Bullet) Watch(Person.GetActorLocation(),&Person);
    if (Health->GetHealth()<=65.f && !Patient.IsValid() && !Ambulance.IsValid() && Now>=NextCall)
    {
        Patient=Citizen;
        RescueUntil=Now+52.;
        Retry=Now+1.;
        NextCall=Now+65.;
    }
}

static UStaticMeshComponent* CityLamp(AActor& Owner, const FVector& P, const FVector& Size, const TCHAR* Finish)
{
    auto* Shape=LoadObject<UStaticMesh>(nullptr,TEXT("/Engine/BasicShapes/Cube.Cube"));
    auto* Material=LoadObject<UMaterialInterface>(nullptr,*FString::Printf(TEXT("/Game/Street/M_Street%s.M_Street%s"),Finish,Finish));
    if (!Shape || !Material) return nullptr;
    auto* Mesh=NewObject<UStaticMeshComponent>(&Owner);
    Mesh->SetStaticMesh(Shape);
    Mesh->SetMaterial(0,Material);
    Mesh->SetCastShadow(false);
    Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Mesh->SetCanEverAffectNavigation(false);
    Mesh->SetupAttachment(Owner.GetRootComponent());
    Mesh->SetRelativeLocation(P);
    Mesh->SetRelativeScale3D(Size/100.);
    Mesh->RegisterComponent();
    return Mesh;
}

static FBox CityShell(ASDBDrivableVehicle& Car)
{
    FBox Shell(ForceInit);
    TInlineComponentArray<UStaticMeshComponent*> Parts(&Car);
    for (const auto* Part:Parts)
    {
        if (!Part->GetStaticMesh() || !Part->IsVisible() || Part->bHiddenInGame) continue;
        const FTransform Relative=Part->GetComponentTransform().GetRelativeTransform(Car.GetActorTransform());
        Shell+=Part->GetStaticMesh()->GetBoundingBox().TransformBy(Relative);
    }
    if (!Shell.IsValid || Shell.GetSize().X<250.) return FBox(FVector(-205,-85,0),FVector(205,85,145));
    return Shell;
}

void USDBStreetEvents::Signal(ASDBDrivableVehicle& Car, int32 Mode, double Duration, bool Toggle)
{
    FBlink* Current=Indicators.FindByPredicate([&](const FBlink& Item){return Item.Car.Get()==&Car;});
    if (!Current)
    {
        if (Indicators.Num()>=18) return;
        Current=&Indicators.AddDefaulted_GetRef();
        Current->Car=&Car;
        const FBox Shell=CityShell(Car);
        for (int32 I=0;I<4;++I)
        {
            const double Face=I<2 ? Shell.Max.X : Shell.Min.X;
            const FVector P(Face, (I%2 ? 1. : -1.)*Shell.GetExtent().Y*.79,Shell.Min.Z+Shell.GetSize().Z*.41);
            Current->Bulbs[I]=CityLamp(Car,P,FVector(5.,14.,4.),TEXT("Amber"));
        }
    }
    if (!Toggle && Current->Side==2 && Mode!=2) return;
    Current->Side=Toggle && Current->Side==Mode ? 0 : Mode;
    Current->Ends=GetWorld()->GetTimeSeconds()+Duration;
}

void USDBStreetEvents::Lights(double Now)
{
    const bool On=FMath::Fmod(Now,.76)<.38;
    for (int32 I=Indicators.Num()-1;I>=0;--I)
    {
        auto& B=Indicators[I];
        const bool Done=!B.Car.IsValid() || Now>=B.Ends || !B.Side;
        for (int32 J=0;J<4;++J)
            if (auto* Bulb=B.Bulbs[J].Get())
            {
                if (Done) Bulb->DestroyComponent();
                else Bulb->SetVisibility(On && (B.Side==2 || B.Side==(J%2 ? 1 : -1)));
            }
        if (Done) Indicators.RemoveAtSwap(I);
    }
    for (int32 I=0;I<2;++I)
        if (auto* Light=Beacon[I].Get()) Light->SetVisibility(I==int32(On));
}

double USDBStreetEvents::Slowdown(const ASDBDrivableVehicle& Car, double Now) const
{
    if (QueueUntil<Now) return 1.;
    const FVector Delta=Accident-Car.GetActorLocation();
    const double Ahead=Delta.Dot(Car.GetActorForwardVector());
    if (Ahead<0. || Ahead>2650. || FMath::Abs(Delta.Dot(Car.GetActorRightVector()))>350.) return 1.;
    return FMath::Lerp(.12,1.,FMath::SmoothStep(500.,2650.,Ahead));
}

void USDBStreetEvents::Crash(ASDBDrivableVehicle& Car, float Delta)
{
    auto* PC=CastChecked<ASDBPlayerController>(GetOwner());
    if (!PC->GetPawn() || Delta<16.f || Car.GetDistanceTo(PC->GetPawn())>4500. || Car.ActorHasTag(TEXT("SDB.Rescue"))) return;
    const double Now=GetWorld()->GetTimeSeconds();
    Accident=Car.GetActorLocation();
    QueueUntil=Now+13.;
    Signal(Car,2,13.);
    Watch(Accident,&Car);
    if (!Car.ActorHasTag(TEXT("SDB.Hanbit.TrafficCar")) || Car.ActorHasTag(TEXT("SDB.CrashStop"))) return;
    Car.Tags.AddUnique(TEXT("SDB.CrashStop"));
    Car.Park();
    FTimerHandle Timer;
    GetWorld()->GetTimerManager().SetTimer(Timer,FTimerDelegate::CreateWeakLambda(this,[this,Weak=TWeakObjectPtr<ASDBDrivableVehicle>(&Car)]()
    {
        auto* Vehicle=Weak.Get();
        if (!Vehicle) return;
        Vehicle->Tags.Remove(TEXT("SDB.CrashStop"));
        APawn* Player=CastChecked<ASDBPlayerController>(GetOwner())->GetPawn();
        if (!Player || Vehicle->GetVelocity().Size()>115. || Vehicle->ActorHasTag(TEXT("SDB.Hanbit.Claimed"))) return;
        TArray<AActor*> Riders;
        Vehicle->GetAttachedActors(Riders);
        for (auto* Rider : Riders)
        {
            auto* Driver=Cast<ASDBTrafficCitizen>(Rider);
            if (!Driver || !Driver->IsDriving()) continue;
            FVector Exit;
            const bool Right=!Driver->FindStepOut(*Vehicle,false,Exit);
            if (Right && !Driver->FindStepOut(*Vehicle,true,Exit)) return;
            Vehicle->SetTrafficInterval(0.f);
            Vehicle->Tags.Remove(TEXT("SDB.Hanbit.TrafficCar"));
            Vehicle->Tags.AddUnique(TEXT("SDB.Hanbit.Claimed"));
            Vehicle->Tags.AddUnique(TEXT("SDB.Accident"));
            Abandoned.Add(Vehicle);
            Driver->StepOut(Exit,Right,false);
            Driver->Protest(*Player);
            break;
        }
    }),1.5f,false);
}

ASDBDrivableVehicle* USDBStreetEvents::Deliver(const FVector& At, bool Rescue)
{
    const auto& Roads=HanbitRoad::FNetwork::Get();
    struct FPlace { FVector P; FRotator Facing; double Rank; };
    TArray<FPlace> Places;
    Roads.VisitOrigins(At,Roads.MaxMidpointReach*2.+6600.,[&](int32 Id)
    {
        const auto& L=Roads.Lanes[Id];
        // The road graph samples a continuous street every 9-14 m. Only actual
        // junctions need clearance, not the endpoints of every sample.
        if ((Rescue && L.bDeadEnd) || L.Length<550.) return;
        const double First=Roads.JunctionWidths[L.From]+285.;
        const double Last=L.Length-Roads.JunctionWidths[L.To]-285.;
        if (First>Last) return;
        const double Projection=L.Project(At);
        const double T=FMath::Clamp(Rescue ? Projection-3200. : Projection,First,Last);
        const FVector P=L.Sample(T,false);
        const double Range=FVector::Dist2D(At,P);
        if (Range<(Rescue?2600.:550.) || Range>(Rescue?6500.:4300.)) return;
        if (Rescue && (At-P).Dot(L.Forward)<1100.) return;
        Places.Add({P,L.Forward.Rotation(),Range});
    });
    Places.Sort([](const FPlace& A,const FPlace& B){return A.Rank<B.Rank;});
    for (const auto& Place:Places)
    {
        FHitResult Hit;
        if (!GetWorld()->LineTraceSingleByObjectType(Hit,Place.P+FVector(0,0,52),Place.P-FVector(0,0,10),
            FCollisionObjectQueryParams(ECC_WorldStatic)) || Hit.ImpactNormal.Z<.85) continue;
        const FVector P=Hit.ImpactPoint;
        bool Supported=true;
        for (const double Axle : {-160.,160.})
        {
            const FVector Base=P+Place.Facing.Vector()*Axle;
            if (!GetWorld()->LineTraceSingleByObjectType(Hit,Base+FVector(0,0,32),Base-FVector(0,0,24),
                FCollisionObjectQueryParams(ECC_WorldStatic)) || Hit.ImpactNormal.Z<.85 || Cast<APawn>(Hit.GetActor()))
                Supported=false;
        }
        if (!Supported) continue;
        if (GetWorld()->OverlapBlockingTestByChannel(P+FVector(0,0,95),Place.Facing.Quaternion(),ECC_Vehicle,
            FCollisionShape::MakeBox(FVector(285,120,85)))) continue;
        UClass* Model=Rescue ? LoadClass<ASDBDrivableVehicle>(nullptr,TEXT("/Game/Vehicles/CompactVan/BP_SDBCompactVan.BP_SDBCompactVan_C")) :
            LoadClass<ASDBDrivableVehicle>(nullptr,TEXT("/Game/Vehicles/SportSedan/BP_SDBSportSedan.BP_SDBSportSedan_C"));
        if (!Model) return nullptr;
        FActorSpawnParameters Params;
        Params.ObjectFlags|=RF_Transient;
        Params.OverrideLevel=GetWorld()->PersistentLevel;
        Params.SpawnCollisionHandlingOverride=ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
        auto* Car=GetWorld()->SpawnActor<ASDBDrivableVehicle>(Model,P+FVector(0,0,38),Place.Facing,Params);
        if (!Car) continue;
        Car->Park();
        return Car;
    }
    return nullptr;
}

void USDBStreetEvents::Emergency(double Now, float Dt)
{
    auto* Victim=Patient.Get();
    auto* HP=Victim ? Victim->FindComponentByClass<USDBHealthComponent>() : nullptr;
    auto* Car=Ambulance.Get();
    auto* Worker=Medic.Get();
    if (!HP || !HP->IsAlive() || Now>RescueUntil || (Car && (!Worker || Worker->IsDown() || Car->IsDriveDisabled())))
    {
        if (Car) Car->Park();
        if (Car && Car->WasRecentlyRendered(.7f) && Now<RescueUntil+25.) return;
        if (Worker) Worker->Destroy();
        if (Car) Car->Destroy();
        Medic.Reset();
        Ambulance.Reset();
        Patient.Reset();
        TreatAt=0.;
        return;
    }
    const FVector Goal=Victim->GetActorLocation();
    if (!Car)
    {
        if (Now<Retry) return;
        Retry=Now+4.;
        Car=Deliver(Goal,true);
        if (!Car) return;
        Car->Tags.AddUnique(TEXT("SDB.Rescue"));
        const auto Box=CityShell(*Car);
        for (int32 I=0;I<2;++I)
        {
            const double Side=I?1.:-1.;
            Beacon[I]=CityLamp(*Car,FVector(32,Side*25.,Box.Max.Z+6.),FVector(24,49,12),I?TEXT("Ice"):TEXT("Rescue"));
            const FVector Center(-92.,Side*(Box.GetExtent().Y+1.),Box.Max.Z*.58);
            CityLamp(*Car,Center,FVector(64,3,64),TEXT("White"));
            CityLamp(*Car,Center+FVector(0,Side*2.,0),FVector(48,3,15),TEXT("Ice"));
            CityLamp(*Car,Center+FVector(0,Side*2.,0),FVector(15,3,48),TEXT("Ice"));
        }
        const FVector Position=Car->GetActorLocation()+Car->GetActorRightVector()*200.+FVector(0,0,72);
        Worker=GetWorld()->SpawnActor<ASDBTrafficCitizen>(Position,Car->GetActorRotation());
        if (!Worker) { Car->Destroy(); return; }
        Worker->Configure(LoadObject<USkeletalMesh>(nullptr,TEXT("/Game/Characters/UEFN_Mannequin/Meshes/SKM_UEFN_Mannequin.SKM_UEFN_Mannequin")),
            LoadObject<UAnimSequence>(nullptr,TEXT("/Game/Characters/UEFN_Mannequin/Animations/Walk/M_Relaxed_Walk_Loop_F.M_Relaxed_Walk_Loop_F")),
            LoadObject<UAnimSequence>(nullptr,TEXT("/Game/Characters/UEFN_Mannequin/Animations/Run/M_Relaxed_Run_Loop_F.M_Relaxed_Run_Loop_F")),375.f,TEXT("Medic"));
        if (!Worker->Sit(*Car)) { Worker->Destroy(); Car->Destroy(); return; }
        Ambulance=Car;
        Medic=Worker;
        Route=FSDBRoadDriver();
        Car->Drive(.4f,0.f,0.f,false);
        return;
    }
    if (auto* Person=Cast<ASDBTrafficCitizen>(Victim); Person && !Person->IsEscaping() && !Person->IsReacting())
        Person->PauseUntil=FMath::Max(Person->PauseUntil,Now+.5);
    if (Worker->IsDriving())
    {
        if (FVector::Dist2D(Car->GetActorLocation(),Goal)>1480. && Now<RescueUntil-36.)
        {
            Route.Drive(*Car,Goal,Now,1250.,530.,Worker,nullptr);
            return;
        }
        Car->Park();
        if (Car->GetVelocity().Size()>85.) return;
        FVector Exit;
        bool Right=(Goal-Car->GetActorLocation()).Dot(Car->GetActorRightVector())>0.;
        if (!Worker->FindStepOut(*Car,Right,Exit))
        {
            Right=!Right;
            if (!Worker->FindStepOut(*Car,Right,Exit)) return;
        }
        Worker->StepOut(Exit,Right,false);
        Worker->Tags.Remove(TEXT("Displaced"));
        Worker->SetLifeSpan(0.f);
        Worker->SetActorTickEnabled(false);
    }
    if (Worker->IsInImpact()) { TreatAt=0.; return; }
    const FVector From=Worker->GetActorLocation();
    const FVector Heading=(Goal-From).GetSafeNormal2D();
    if (FVector::Dist2D(Goal,From)>115. || FMath::Abs(Goal.Z-From.Z)>80.)
    {
        TreatAt=0.;
        const FVector Next=From+Heading*45.;
        FHitResult Floor;
        if (GetWorld()->LineTraceSingleByObjectType(Floor,Next+FVector(0,0,10),Next-FVector(0,0,125),
            FCollisionObjectQueryParams(ECC_WorldStatic)) && Floor.ImpactNormal.Z>.74)
            Worker->WalkTo(Floor.ImpactPoint,Heading,Dt);
        return;
    }
    if (TreatAt==0.)
    {
        Worker->SetActorRotation(Heading.Rotation());
        Worker->FlinchFrom=Now;
        Worker->DuckUntil=TreatAt=Now+2.6;
        Worker->WalkVelocity=FVector::ZeroVector;
        Worker->UpdateStride();
    }
    if (Now<TreatAt) return;
    if (!HP->RestoreHealth()) { Patient.Reset(); return; }
    if (auto* Person=Cast<ASDBTrafficCitizen>(Victim))
    {
        Person->LimpUntil=Person->PauseUntil=0.;
        if (!Person->IsReacting() && !Person->IsEscaping()) Person->State=ESDBCitizenState::Walking;
    }
    RescueUntil=Now+3.;
    Patient.Reset();
}

void USDBStreetEvents::TickComponent(float Dt,ELevelTick Type,FActorComponentTickFunction* Fn)
{
    Super::TickComponent(Dt,Type,Fn);
    auto& PC=*CastChecked<ASDBPlayerController>(GetOwner());
    APawn* Player=PC.GetPawn();
    if (!Player || !PC.IsFreeRoaming()) return;
    const double Now=GetWorld()->GetTimeSeconds();
    Lights(Now);
    if (bAlternate && Dressed.Get()!=Player && !PC.IsDefeated()) Wear(true);
    if (Patient.IsValid() || Ambulance.IsValid() || Medic.IsValid()) Emergency(Now,Dt);
    if (Now<NextCrowd) return;
    NextCrowd=Now+.36;
    for (auto I=Bleeds.CreateIterator();I;++I)
    {
        auto* P=I.Key().Get();
        if (!P || Now>I.Value() || !P->CanBeDamaged()) { I.RemoveCurrent(); continue; }
        if (P->GetVelocity().SizeSquared2D()>2500. && !P->GetAttachParentActor()) Drop(*P,FMath::FRandRange(2.f,5.f));
    }
    Abandoned.RemoveAll([&](const auto& Weak)
    {
        auto* Car=Weak.Get();
        if (!Car || !Car->ActorHasTag(TEXT("SDB.Accident"))) return true;
        if (Car->GetDistanceTo(Player)>14500. && !Car->WasRecentlyRendered(.75f))
        {
            Car->Destroy();
            return true;
        }
        return false;
    });
    if (PC.IsDefeated() || PC.IsMoveInputIgnored()) return;
    for (auto I=Robbed.CreateIterator();I;++I) if (!I->IsValid()) I.RemoveCurrent();
    if (NextIncident<=0.) NextIncident=Now+FMath::RandRange(37,65);
    const bool Encounter=Now>=NextIncident && !Ambulance.IsValid() && !Patient.IsValid() &&
        PC.Wanted->Level==ESDBWantedLevel::Clear && !PC.Wanted->IsReportPending();
    const bool Bump=Now>NextBump && PC.CanUseOnFootActions() && Player->GetVelocity().SizeSquared2D()>FMath::Square(150.);
    if (!Bump && !Encounter) return;
    ASDBTrafficCitizen* Nearest=nullptr;
    double Best=5600.;
    for (TActorIterator<ASDBTrafficCitizen> It(GetWorld()); It; ++It)
    {
        if (!It->ActorHasTag(TEXT("Walker")) || !It->CanReuseWalker()) continue;
        const double Range=It->GetDistanceTo(Player);
        if (Bump && Range<106. && (It->GetActorLocation()-Player->GetActorLocation()).Dot(Player->GetVelocity())>0.)
        {
            NextBump=Now+4.;
            It->Protest(*Player);
            return;
        }
        if (Encounter && Range>690. && Range<Best) { Nearest=*It; Best=Range; }
    }
    if (Encounter)
    {
        NextIncident=Now+FMath::RandRange(75,145);
        if (!Nearest || Now<NextCall) return;
        if (FMath::RandBool())
        {
            Nearest->KnockDown(Nearest->GetActorLocation()+Nearest->GetActorForwardVector());
            UGameplayStatics::ApplyDamage(Nearest,40.f,nullptr,nullptr,nullptr);
            Nearest->PauseUntil=Now+32.;
        }
        else
        {
            Nearest->ObserveIncident(Player->GetActorLocation(),true);
            Watch(Nearest->GetActorLocation(),Nearest);
        }
    }
}
