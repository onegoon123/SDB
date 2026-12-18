#include "World/SDBTrafficCitizen.h"
#include "World/SDBStreetEvents.h"
#include "AI/SDBNPCComponent.h"
#include "Combat/SDBHealthComponent.h"
#include "Combat/SDBFightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Kismet/GameplayStatics.h"
#include "Sound/SoundWave.h"

bool ASDBTrafficCitizen::HasUmbrella() const { return Umbrella && Umbrella->IsVisible(); }

void ASDBTrafficCitizen::CancelRoutine()
{
    if (bBrowsing && Phone) Phone->SetVisibility(false);
    bRecording = bBrowsing = false;
    if (Umbrella) Umbrella->SetVisibility(false);
    if (auto* Other = Partner.Get())
    {
        Other->Partner.Reset();
        Other->IdleUntil = Other->LookUntil = 0.;
    }
    Partner.Reset();
    IdleUntil = LookUntil = AvoidUntil = 0.;
}

void ASDBTrafficCitizen::ObserveStreet(const FVector& Player, const FVector* PassingCar,
    ASDBTrafficCitizen* Neighbor, bool bRain, double Now)
{
    if (State!=ESDBCitizenState::Walking || IsReacting() || IsEscaping())
    {
        CancelRoutine();
        return;
    }
    const FVector Here = GetActorLocation();
    if ((Now>=IdleUntil && IdleUntil>0.) || (bRain && (bBrowsing || Partner.IsValid()))) CancelRoutine();
    const bool Shelter = bRain && !bBrowsing && GetUniqueID()%4 != 0 && Identity && Identity->bAppearanceReady;
    if (Shelter && !Umbrella)
    {
        if (auto* Shape = LoadObject<UStaticMesh>(nullptr,TEXT("/Game/Street/SM_RainUmbrella.SM_RainUmbrella")))
        {
            Umbrella = NewObject<UStaticMeshComponent>(this);
            Umbrella->SetStaticMesh(Shape);
            Umbrella->SetCollisionEnabled(ECollisionEnabled::NoCollision);
            Umbrella->SetCanEverAffectNavigation(false);
            Umbrella->SetupAttachment(Body);
            Umbrella->SetRelativeLocation(FVector(20,21,123));
            Umbrella->RegisterComponent();
        }
    }
    if (Umbrella) Umbrella->SetVisibility(Shelter);
    if (Now < IdleUntil) return;
    const double Range = FVector::Dist2D(Player,Here);
    if (Range < 320. || PassingCar)
    {
        LookAtPoint = Range < 240. || !PassingCar ? Player : *PassingCar;
        LookUntil = Now + .75;
    }
    if (Neighbor)
    {
        const FVector Delta = Neighbor->GetActorLocation()-Here;
        const double Distance = Delta.Size2D();
        if (Distance < 225. && Delta.Dot(GetActorForwardVector())>0.)
        {
            const double Sign = Neighbor->GetActorForwardVector().Dot(GetActorForwardVector()) < 0. ||
                Delta.Dot(GetActorRightVector())<0. ? 1. : -1.;
            Separation = GetActorRightVector()*Sign*(Shelter ? 72. : 48.)*(1.-FMath::SmoothStep(104.,225.,Distance));
            AvoidUntil = Now + .32;
        }
        if (Now >= NextIdle && Neighbor->NextIdle <= Now && !Neighbor->IsReacting() &&
            Neighbor->State == ESDBCitizenState::Walking && !Neighbor->IsEscaping() && !Neighbor->IsIdle(Now) &&
            Distance>96. && Distance<198. && Range>165. && !bRain && !Neighbor->HasUmbrella())
        {
            if (auto* Events=USDBStreetEvents::Find(*this); Events && Events->TryDispute(*this,*Neighbor)) return;
            Partner = Neighbor;
            Neighbor->Partner = this;
            for (auto* Walker : {this,Neighbor})
            {
                Walker->IdleFrom = Now;
                Walker->LookUntil = Walker->IdleUntil = Now+4.2;
                Walker->LookAtPoint = Walker->Partner->GetActorLocation();
                Walker->NextIdle = Now+24.;
                Walker->AvoidUntil = 0.;
            }
            return;
        }
    }
    if (Now >= NextIdle && !bRain && Range>185. && !Neighbor)
    {
        IdleFrom = Now;
        IdleUntil = Now + 2.6 + .45*(GetUniqueID()%4);
        NextIdle = Now + 18. + GetUniqueID()%15;
        bBrowsing = (GetUniqueID()%3)!=0;
        if (bBrowsing) ShowPhone();
    }
}

void ASDBTrafficCitizen::HearHorn(const FVector& Origin)
{
    const double Now = GetWorld()->GetTimeSeconds();
    if (IsDown() || Now<YieldUntil || IsEscaping() || IsReacting()) return;
    const FVector Away = GetActorLocation()-Origin;
    if (IsDriving())
    {
        if (Away.Size2D()>1450.) return;
        YieldUntil = Now+1.35;
        LookAtPoint=Origin;
        LookUntil=Now+.9;
        if (Identity && Identity->Disposition==ESDBDisposition::Bold)
            UGameplayStatics::PlaySoundAtLocation(this,LoadObject<USoundWave>(nullptr,
                TEXT("/Game/Street/S_Beep.S_Beep")),GetActorLocation(),.23f);
    }
    else if (State==ESDBCitizenState::Walking && Away.Size2D()<670.)
    {
        CancelRoutine();
        LookAtPoint = Origin;
        LookUntil = Now+1.15;
        YieldUntil = Now+1.5;
        if (Away.Size2D()<425.)
        {
            Detour = GetActorLocation()+Away.GetSafeNormal2D()*92.;
            DetourUntil = Now+.65;
        }
    }
}

void ASDBTrafficCitizen::SeekShelter(const FVector& Origin, double Now)
{
    bHasCover = false;
    if (!ActorHasTag(TEXT("Walker")) || !Identity) return;
    const FVector From = GetActorLocation();
    if (FVector::Dist2D(From,Origin)>3800.) return;
    if (Identity->Disposition != ESDBDisposition::Bold)
    {
        FlinchFrom=Now;
        DuckUntil = PauseUntil = Now+(Identity->Disposition==ESDBDisposition::Timid ? .91 : .52);
    }
    if (Identity->Disposition==ESDBDisposition::Timid) return;
    const FCollisionObjectQueryParams Solid(ECC_WorldStatic);
    FCollisionQueryParams Query(SCENE_QUERY_STAT(CivilianCover),false,this);
    const FVector Away = (From-Origin).GetSafeNormal2D();
    for (double Angle : {0.,55.,-55.,90.,-90.})
    {
        const FVector Candidate = From+Away.RotateAngleAxis(Angle,FVector::UpVector)*370.;
        FHitResult Floor;
        if (!GetWorld()->LineTraceSingleByObjectType(Floor,Candidate,Candidate-FVector(0,0,128),Solid,Query)
            || Floor.ImpactNormal.Z < .75 || FMath::Abs(Floor.ImpactPoint.Z+91.-From.Z)>18.) continue;
        if (!GetWorld()->LineTraceTestByObjectType(Origin,Candidate-FVector(0,0,38),Solid,Query)) continue;
        if (GetWorld()->SweepTestByChannel(From,Candidate,FQuat::Identity,ECC_Pawn,
            FCollisionShape::MakeCapsule(33.,64.),Query)) continue;
        CoverPoint = Candidate;
        CoverUntil = Now+2.4;
        bHasCover = true;
        return;
    }
}

void ASDBTrafficCitizen::Protest(APawn& Player)
{
    if (IsDown() || IsDriving() || IsEscaping() || IsReacting()) return;
    CancelRoutine();
    const double Now=GetWorld()->GetTimeSeconds();
    State=ESDBCitizenState::Confronting;
    Threat=&Player;
    ReactionUntil=Now+1.8;
    const bool Push=Identity && Identity->Disposition==ESDBDisposition::Bold;
    CounterAt=Push ? Now+.48 : 0.;
    Gesture(false,Push,1.8f);
    SetActorTickEnabled(true);
}

void ASDBTrafficCitizen::BeginDispute(ASDBTrafficCitizen& Opponent, bool First)
{
    CancelRoutine();
    StartWalking();
    State=ESDBCitizenState::Fighting;
    Threat=&Opponent;
    const double Now=GetWorld()->GetTimeSeconds();
    ReactionUntil=Now+6.8;
    NextIdle=Now+30.;
    CounterAt=0.;
    NextPunchAt=Now+(First ? .62 : 1.44);
    SetActorTickEnabled(true);
    USDBFightComponent::FindOrAdd(*this)->HoldEnemyStance();
}

void ASDBTrafficCitizen::ObserveIncident(const FVector& Location, bool Record)
{
    if (!CanReuseWalker() || State!=ESDBCitizenState::Walking) return;
    CancelRoutine();
    IdleFrom=GetWorld()->GetTimeSeconds();
    LookUntil=IdleUntil=IdleFrom+5.;
    NextIdle=IdleFrom+15.;
    LookAtPoint=Location;
    bRecording=bBrowsing=Record;
    if (Record) ShowPhone();
}

void ASDBTrafficCitizen::KnockDown(const FVector& From)
{
    if (IsDown() || IsInImpact() || IsDriving()) return;
    CancelRoutine();
    EndCall();
    ReactionUntil=CounterAt=0.;
    EscapeUntil=0.;
    StartWalking();
    State=ESDBCitizenState::Startled;
    SetActorRotation(FRotator(0.,(From-GetActorLocation()).Rotation().Yaw,0.));
    RiseAt=PauseUntil=GetWorld()->GetTimeSeconds()+2.45;
    NextReaction=RiseAt;
    WalkVelocity=FVector::ZeroVector;
    SetPoseInterval(0.f);
    UpdateStride();
}
