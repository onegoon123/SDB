#include "World/SDBHanbitTrafficSubsystem.h"
#include "World/SDBStreetEvents.h"
#include "World/SDBHanbitTimeSubsystem.h"
#include "World/SDBGameplayView.h"
#include "World/SDBHanbitRoads.h"
#include "AI/SDBCityAI.h"
#include "AI/SDBNPCComponent.h"

#include "Animation/AnimSequence.h"
#include "World/SDBTrafficCitizen.h"
#include "Combat/SDBHealthComponent.h"
#include "Vehicles/SDBDrivableVehicle.h"
#include "GameFramework/Pawn.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/Level.h"
#include "Engine/AssetManager.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/StreamableManager.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Materials/MaterialInstanceDynamic.h"

namespace HanbitRoad
{
static TAutoConsoleVariable<int32> Enabled(TEXT("sdb.Hanbit.Traffic"), 1,
    TEXT("Enable nearby Hanbit traffic at the next single-player world start."));
static TAutoConsoleVariable<int32> TrafficLOD(TEXT("sdb.Hanbit.TrafficLOD"), 1,
    TEXT("Distance-based traffic poses and scene queries. Set to 0 for full-rate comparisons."));

enum class EDetail : uint8 { Near, Mid, Far };

struct FBakedPoint
{
    int32 X, Y;
    FVector Location() const { return FVector(X,Y,0); }
};
struct FBakedLink { int32 From, To, Half, Street; };
struct FBakedCrossing { int32 X, Y, Angle, Half, Street; };
#include "HanbitRoads.inl"

static const FName PriorityTag(TEXT("SDB.Hanbit.HasPriority"));

FLane::FLane(int32 A, int32 B, int32 Width, int32 Road)
    : From(A), To(B), Half(Width), Street(Road), Origin(Points[A].Location())
{
    const FVector Delta = Points[B].Location() - Origin;
    Length = Delta.Size();
    Forward = Delta / Length;
    Right = FVector(-Forward.Y,Forward.X,0);
}

const FNetwork& FNetwork::Get()
{
    static const FNetwork Roads;
    return Roads;
}

FNetwork::FNetwork()
{
    Exits.SetNum(UE_ARRAY_COUNT(Points));
    for (const FBakedLink& Edge : Links)
    {
        Exits[Edge.From].Add(Lanes.Emplace(Edge.From, Edge.To, Edge.Half, Edge.Street));
        Exits[Edge.To].Add(Lanes.Emplace(Edge.To, Edge.From, Edge.Half, Edge.Street));
    }
    for (int32 Id = 0; Id < Lanes.Num(); ++Id)
    {
        const FLane& Lane = Lanes[Id];
        Origins.FindOrAdd(Cell(Lane.Origin.X, Lane.Origin.Y)).Add(Id);
        MaxMidpointReach = FMath::Max(MaxMidpointReach, Lane.Length * .5 + Lane.Half);
    }
    BuildApproaches();
}

// The road data is split every 9-14 m. Look past these samples to start
// braking before the final segment, and exclude routes into blind alleys.
void FNetwork::BuildApproaches()
{
    JunctionWidths.SetNumZeroed(Exits.Num());
    for (int32 Node=0; Node<Exits.Num(); ++Node)
    {
        const int32 Degree = Exits[Node].Num();
        if (Degree==2) continue;
        for (int32 Out : Exits[Node])
        {
            if (Degree>2) JunctionWidths[Node]=FMath::Max(JunctionWidths[Node],Lanes[Out].Half);
            double Distance = 0.;
            const int32 Approach = Out^1;
            for (int32 Id=Approach; ; )
            {
                FLane& Lane=Lanes[Id];
                if (Degree==1) Lane.bDeadEnd=true;
                else
                {
                    Lane.Approach=Approach;
                    Lane.ToJunction=Distance;
                }
                Distance+=Lane.Length;
                const auto& Prev=Exits[Lane.From];
                if (Prev.Num()!=2 || (Degree>2 && Distance>4600.)) break;
                Id=(Prev[0]==Id ? Prev[1] : Prev[0])^1;
            }
        }
    }
}

// One request per approaching vehicle. Once admitted, keep ownership across
// the lane change until the rear of the vehicle has cleared the conflict area.
struct FPassage
{
    int32 Node = INDEX_NONE;
    int32 Approach = INDEX_NONE;
    int32 Exit = INDEX_NONE;
    double Distance = 0.;
    uint64 Ticket = 0;
    bool bGranted = false;
    bool bLeaving = false;
    float HeldStill = 0.f;
    float Retry = 0.f;
};

struct FCarState
{
    FPassage Passage;
    float Stopped = 0.f;
    float BackUp = 0.f;
    float Cooldown = 0.f;
    float Bypass = 0.f;
    double ClearUntil = 0.;
    FVector ProbeOrigin = FVector::ZeroVector;
    FVector ProbeHeading = FVector::ZeroVector;
    TWeakObjectPtr<ASDBDrivableVehicle> Parked;
};

struct FAgent
{
    FCarState DriveState;
    EDetail Detail = EDetail::Near;
    int32 ProbePhase = 0;
    TWeakObjectPtr<ASDBTrafficCitizen> Person;
    TWeakObjectPtr<ASDBDrivableVehicle> Car;
    int32 Lane = INDEX_NONE;
    int32 Turn = INDEX_NONE;
    double Along = 0;
    FVector Position = FVector::ZeroVector;
    FVector Heading = FVector::ForwardVector;
    bool bWalk = false;
    bool bReverseWalk = false;
    double Ground = 0;
    int32 GroundFrame = 0;
    double RespawnAfter = 0;
    double HiddenSince = -1.;

    void SetDetail(EDetail Next)
    {
        if (Detail == Next) return;
        Detail = Next;
        DriveState.ClearUntil = 0.;
        const float Interval = Next == EDetail::Far ? 1.f/15.f : Next == EDetail::Mid ? 1.f/30.f : 0.f;
        if (Car.IsValid()) Car->SetTrafficInterval(Interval);
        if (Person.IsValid()) Person->SetPoseInterval(bWalk ? Interval : Interval * 2.f);
    }

    // A claimed vehicle and its former driver have independent lifetimes.
    void Forget()
    {
        SetDetail(EDetail::Near);
        DriveState=FCarState();
        HiddenSince = -1.;
        bReverseWalk = false;
        Person.Reset();
        Car.Reset();
        Lane = Turn = INDEX_NONE;
    }

    void Retire()
    {
        if (Car.IsValid() && Car->ActorHasTag(TEXT("SDB.Hanbit.Claimed")))
        {
            Car->Tags.Remove(PriorityTag);
            Forget();
            return;
        }
        if (Person.IsValid() && !Person->IsDown()) Person->Destroy();
        if (Car.IsValid()) Car->Destroy();
        Forget();
    }
};

struct FSignal
{
    FVector Center, Forward, Right;
    int32 Width, Street;
    int32 Phase = INDEX_NONE;
    TWeakObjectPtr<UStaticMeshComponent> Lamps[3];
    FAgent Walker;
    bool bNearby = false;
    explicit FSignal(const FBakedCrossing& C)
        : Center(C.X,C.Y,0), Forward(FRotator(0,C.Angle*.01,0).Vector()),
          Right(-Forward.Y,Forward.X,0), Width(C.Half), Street(C.Street) {}
};

static const TCHAR* const AssetNames[] = {
    TEXT("/Game/Vehicles/Sedan/BP_SDBSedan.BP_SDBSedan_C"),
    TEXT("/Game/Vehicles/SportSedan/BP_SDBSportSedan.BP_SDBSportSedan_C"),
    TEXT("/Game/Vehicles/Hatchback/BP_SDBHatchback.BP_SDBHatchback_C"),
    TEXT("/Game/Vehicles/CompactVan/BP_SDBCompactVan.BP_SDBCompactVan_C"),
    TEXT("/Game/Vehicles/CarInteractAnimVol1/Demo/Characters/Mannequins/Meshes/SKM_Manny_Simple.SKM_Manny_Simple"),
    TEXT("/Game/Vehicles/CarInteractAnimVol1/Demo/Characters/Mannequins/Meshes/SKM_Quinn_Simple.SKM_Quinn_Simple"),
    TEXT("/Game/Vehicles/CarInteractAnimVol1/Demo/Characters/Mannequins/Animations/Manny/MM_Walk_Fwd.MM_Walk_Fwd"),
    TEXT("/Game/Vehicles/CarInteractAnimVol1/Demo/Characters/Mannequins/Animations/Quinn/MF_Walk_Fwd.MF_Walk_Fwd"),
    TEXT("/Game/World/Hanbit/City/P6/M_HB6_Signal.M_HB6_Signal"),
    TEXT("/Engine/BasicShapes/Sphere.Sphere"),
    TEXT("/Game/Characters/UEFN_Mannequin/Meshes/SKM_UEFN_Mannequin.SKM_UEFN_Mannequin"),
    TEXT("/Game/Characters/UEFN_Mannequin/Animations/Walk/M_Relaxed_Walk_Loop_F.M_Relaxed_Walk_Loop_F"),
    TEXT("/Game/Vehicles/CarInteractAnimVol1/Demo/Characters/Mannequins/Animations/Manny/MM_Run_Fwd.MM_Run_Fwd"),
    TEXT("/Game/Vehicles/CarInteractAnimVol1/Demo/Characters/Mannequins/Animations/Quinn/MF_Run_Fwd.MF_Run_Fwd"),
    TEXT("/Game/Characters/UEFN_Mannequin/Animations/Run/M_Relaxed_Run_Loop_F.M_Relaxed_Run_Loop_F"),
    TEXT("/Game/Vehicles/CarInteractAnimVol1/Demo/Characters/Mannequins/Animations/Manny/MM_Idle.MM_Idle"),
    TEXT("/Game/Vehicles/CarInteractAnimVol1/Demo/Characters/Mannequins/Animations/Quinn/MF_Idle.MF_Idle"),
    TEXT("/Game/Characters/UEFN_Mannequin/Animations/Idle/M_Relaxed_Stand_Idle_Loop.M_Relaxed_Stand_Idle_Loop")
};

#if WITH_EDITOR
// Exercise the real pedestrian meshes and reactions on the small integration
// map without loading all of Hanbit or relying on a random crowd roll.
static FAutoConsoleCommandWithWorld TestWalkers(TEXT("sdb.Test.CitizenFight"),
    TEXT("Spawn one walker of each disposition in integration PIE."),
    FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* World)
    {
        if (!World || World->WorldType != EWorldType::PIE ||
            UWorld::RemovePIEPrefix(World->GetPackage()->GetName()) != TEXT("/Game/Maps/L_SDB_Integration")) return;
        for (int32 I = 0; I < 3; ++I)
        {
            const int32 Variant = I % 2;
            auto* Model = LoadObject<USkeletalMesh>(nullptr, AssetNames[4 + Variant]);
            auto* Walk = LoadObject<UAnimSequence>(nullptr, AssetNames[6 + Variant]);
            auto* Run = LoadObject<UAnimSequence>(nullptr, AssetNames[12 + Variant]);
            if (!Model || !Walk || !Run) return;
            const FVector Center(1050., 2800. + 400.*I, 91.);
            if (auto* Citizen = World->SpawnActor<ASDBTrafficCitizen>(Center, FRotator(0., 180., 0.)))
            {
                Citizen->Configure(Model, Walk, Run, Variant ? 600.f : 532.f, TEXT("Walker"));
                Citizen->FindComponentByClass<USDBNPCComponent>()->Disposition = ESDBDisposition(I);
            }
        }
    }));
#endif

struct FHanbitTraffic
{
    TSharedPtr<FStreamableHandle> Assets;
    TWeakObjectPtr<AActor> Owner;
    const TArray<FLane>& Lanes = FNetwork::Get().Lanes;
    const TArray<TArray<int32>>& Exits = FNetwork::Get().Exits;
    TArray<FAgent> Agents;
    TArray<int32> Candidates;
    struct FCarSite { int32 Lane; double At, Score; };
    TArray<FCarSite> CarSites;
    FRandomStream SiteRandom{5281};
    TOptional<FSDBGameplayView> LastView;
    TOptional<FSDBGameplayView> PreviousView;
    FVector CameraTravel = FVector::ZeroVector;
    int32 CarCursor = 0;
    bool bRefill = false;
    int32 Spawned = 0, Recycled = 0, Retired = 0;
    int32 ReusedWalkers = 0;
    int32 NearFrames = 0, MidFrames = 0, FarFrames = 0, SkippedProbes = 0;
    TArray<FSignal> Signals;
    const TArray<int32>& JunctionWidths = FNetwork::Get().JunctionWidths;
    uint64 NextTicket=0;
    FRandomStream Random{6873};
    float Refresh = 0;
    static constexpr int32 CarSlots = 8;
    TWeakObjectPtr<USDBStreetEvents> Events;
    int32 CarLimit = CarSlots, WalkerLimit = 12;
    double NextObservation = 0.;
    int32 NextWalker = 0;
    int32 Frame = 0;
    bool bBuilt = false;
    bool bFailed = false;

    FHanbitTraffic()
    {
        TArray<FSoftObjectPath> Paths;
        for (const TCHAR* Path : AssetNames) Paths.Emplace(Path);
        Assets = UAssetManager::GetStreamableManager().RequestAsyncLoad(Paths);
    }

    template<typename T> T* Asset(int32 Index) const
    {
        return Cast<T>(FSoftObjectPath(AssetNames[Index]).ResolveObject());
    }

    void Build(UWorld& World)
    {
        if (bFailed || !Assets || !Assets->HasLoadCompleted()) return;
        const auto* City = World.GetSubsystem<USDBPursuitSubsystem>();
        if (City && City->IsLoadingAppearances()) return;
        for (const TCHAR* Path : AssetNames)
        {
            if (!FSoftObjectPath(Path).ResolveObject())
            {
                UE_LOG(LogTemp, Error, TEXT("Hanbit traffic missing %s"),Path);
                bFailed = true;
                return;
            }
        }
        FActorSpawnParameters Params;
        Params.ObjectFlags |= RF_Transient;
        Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
        Owner = World.SpawnActor<AActor>(Params);
        if (!Owner.IsValid()) return;
        Owner->Tags.Add(TEXT("SDB.Hanbit.Traffic"));
        Owner->Tags.Add(TEXT("SDB.Hanbit.JunctionControl"));
        for (const auto& Crossing : Crossings) Signals.Emplace(Crossing);
        Agents.SetNum(CarSlots + 12);
        for (int32 I=0; I<Agents.Num(); ++I) Agents[I].bWalk = I >= CarSlots;
        bBuilt = true;
        UE_LOG(LogTemp, Display, TEXT("Hanbit traffic online: %d lanes, %d signals (corridor placement)"), Lanes.Num(), Signals.Num());
    }

    template<typename T> T* Component(FName Tag)
    {
        T* Mesh = NewObject<T>(Owner.Get(), NAME_None, RF_Transient);
        Mesh->ComponentTags.Add(Tag);
        Mesh->SetCanEverAffectNavigation(false);
        Mesh->SetMobility(EComponentMobility::Movable);
        Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Mesh->SetGenerateOverlapEvents(false);
        Mesh->SetCastShadow(false);
        Mesh->SetVisibleInRayTracing(false);
        Mesh->SetVisibility(false);
        Mesh->RegisterComponent();
        return Mesh;
    }

    bool Pavement(const FVector& Point, double& Z, const AActor* Walker = nullptr) const
    {
        FHitResult Hit;
        FCollisionQueryParams Query(SCENE_QUERY_STAT(HanbitPavement),false,Owner.Get());
        // A pedestrian's own posed mesh can intersect the vertical foot probe.
        // Only the road below the actor determines whether this slot is usable.
        if (Walker) Query.AddIgnoredActor(Walker);
        // Baked lanes are at Z=0. The persistent base at -20 cm appears before
        // the streamed pavement. Let allocation retry instead of spawning inside the future curb.
        if (!Owner->GetWorld()->LineTraceSingleByObjectType(Hit,Point+FVector(0,0,48),
            Point-FVector(0,0,10),FCollisionObjectQueryParams(ECC_WorldStatic),Query) ||
            Hit.ImpactNormal.Z<.8 || Cast<APawn>(Hit.GetActor())) return false;
        Z = Hit.ImpactPoint.Z;
        return true;
    }

    bool Allocate(FAgent& A, int32 Variant, bool bCrosswalk = false, bool bReuse = false)
    {
        UWorld* World = Owner->GetWorld();
        if (!Pavement(A.Position,A.Ground)) return false;
        FActorSpawnParameters Params;
        Params.ObjectFlags |= RF_Transient;
        Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
        Params.OverrideLevel = World->PersistentLevel;
        const FRotator Facing(0,A.Heading.Rotation().Yaw,0);
        const FVector Center = A.Position+FVector(0,0,A.Ground+91.);
        if (!A.bWalk)
        {
            UClass* Model = Asset<UClass>(Variant%4);
            if (!Model || !Model->IsChildOf(ASDBDrivableVehicle::StaticClass())) return false;
            // Validate loaded road under both axles and keep the entire body out of other actors.
            double Front, Rear;
            if (!Pavement(A.Position+160.*A.Heading,Front) || !Pavement(A.Position-160.*A.Heading,Rear)
                || FMath::Abs(Front-Rear)>24.) return false;
            if (World->OverlapBlockingTestByChannel(Center,Facing.Quaternion(),ECC_Vehicle,
                    FCollisionShape::MakeBox(FVector(276,115,72)))) return false;
            const FVector Start = A.Position+FVector(0,0,A.Ground+36.);
            if (bReuse)
            {
                auto* Vehicle=A.Car.Get();
                if (!Vehicle || !Vehicle->RepositionTrafficCar(Start,Facing)) return false;
                Vehicle->Tags.Remove(PriorityTag);
                A.DriveState=FCarState();
                return true;
            }
            // Damage components select their query representation during BeginPlay.
            Params.CustomPreSpawnInitialization = [](AActor* Vehicle)
            {
                Vehicle->Tags.AddUnique(TEXT("SDB.Hanbit.TrafficCar"));
            };
            auto* Vehicle = World->SpawnActor<ASDBDrivableVehicle>(Model,Start,Facing,Params);
            Params.CustomPreSpawnInitialization = nullptr;
            if (!Vehicle) return false;
            A.Car = Vehicle;
        }
        else if (World->OverlapBlockingTestByChannel(Center,FQuat::Identity,ECC_Pawn,
                    FCollisionShape::MakeCapsule(32,89))) return false;
        else if (bReuse)
        {
            // Same slot and outfit. Keep the registered body and its followers.
            if (!A.Person->RelocateWalker(Center, Facing)) return false;
            A.bReverseWalk = false;
            A.GroundFrame = Frame;
            ++ReusedWalkers;
            return true;
        }

        auto* Person = World->SpawnActor<ASDBTrafficCitizen>(Center,Facing,Params);
        if (!Person) { A.Retire(); return false; }
        A.Person = Person;
        if (A.bWalk)
        {
            Person->Configure(Asset<USkeletalMesh>(4+Variant%2), Asset<UAnimSequence>(6+Variant%2),
                Asset<UAnimSequence>(12+Variant%2),Variant%2 ? 600.f : 532.f,
                bCrosswalk ? TEXT("Crosswalk") : TEXT("Walker"));
        }
        else
        {
            Person->Configure(Asset<USkeletalMesh>(10),Asset<UAnimSequence>(11),Asset<UAnimSequence>(14),375.f,TEXT("Driver"));
            if (!Person->Sit(*A.Car.Get())) { A.Retire(); return false; }
        }
        return true;
    }

    void Walk(FAgent& A, float Dt)
    {
        if (!A.Person.IsValid() || A.Person->IsDown() || A.Person->IsReacting()) return;
        if (A.GroundFrame<=Frame)
        {
            if (!Pavement(A.Position,A.Ground,A.Person.Get()))
            {
                A.Retire();
                return;
            }
            A.GroundFrame=Frame+5;
        }
        A.Person->WalkTo(A.Position+FVector(0,0,A.Ground),A.Heading,Dt);
    }

    // Rejoin the closest usable pavement once, without dragging the pawn back to its old target.
    void RunAway(FAgent& A, float Dt, const FVector& Street, const FVector& ExitDirection)
    {
        auto* Person = A.Person.Get();
        Person->Escape(Dt,Street,ExitDirection);
        const FVector Actual = Person->GetActorLocation();
        A.Position = FVector(Actual.X,Actual.Y,0);
        A.Heading = Person->GetActorForwardVector();
        if (Person->IsEscaping()) return;

        double Best = TNumericLimits<double>::Max();
        for (int32 I=0; I<Lanes.Num(); ++I)
        {
            const FLane& L = Lanes[I];
            if (L.Half<430) continue;
            const double Along = FMath::Clamp(FVector::DotProduct(A.Position-L.Sample(0,true),L.Forward),0.,L.Length);
            const double Cost = FVector::DistSquared2D(A.Position,L.Sample(Along,true))
                + 25000.*(1.-FMath::Abs(FVector::DotProduct(A.Heading,L.Forward)));
            if (Cost>=Best) continue;
            A.Lane = I;
            A.Along = Along;
            // Keep the same sidewalk even when escaping against its usual direction.
            A.bReverseWalk = FVector::DotProduct(A.Heading,L.Forward)<0.;
            Best = Cost;
        }
        if (A.Lane!=INDEX_NONE) A.Turn = NextLane(A);
        A.GroundFrame = 0;
    }

    void UpdateSignals(const FVector& Eye, double Time, float Dt)
    {
        // 13 s green, 3 s amber, 2 s clearance, 12 s crossing, 2 s clearance.
        for (int32 I=0; I<Signals.Num(); ++I)
        {
            FSignal& S = Signals[I];
            S.bNearby = FVector::DistSquared2D(Eye,S.Center) < FMath::Square(16500.);
            if (!S.bNearby)
            {
                if (S.Phase != INDEX_NONE)
                {
                    for (auto& Lamp : S.Lamps) if (Lamp.IsValid()) Lamp->SetVisibility(false);
                    S.Walker.Retire();
                    S.Phase = INDEX_NONE;
                }
                continue;
            }
            const double T = FMath::Fmod(Time + I*7.,32.);
            const int32 Phase = T<13 ? 2 : T<16 ? 1 : 0;
            if (Phase != S.Phase)
            {
                static const FLinearColor Colors[] = {{32000,80,32},{27000,9000,18},{40,16000,2500}};
                for (int32 K=0; K<3; ++K)
                {
                    if (!S.Lamps[K].IsValid())
                    {
                        auto* Lens = Component<UStaticMeshComponent>(TEXT("Signal"));
                        Lens->SetStaticMesh(Asset<UStaticMesh>(9));
                        const double Lateral = -S.Width-129+287+(K==2 ? 147 : K*49);
                        Lens->SetWorldLocationAndRotation(S.Center + S.Forward*174 + S.Right*Lateral +
                            FVector(0,0,533.6),S.Forward.Rotation());
                        Lens->SetWorldScale3D(FVector(.045,.355,.355));
                        Lens->CreateDynamicMaterialInstance(0, Asset<UMaterialInterface>(8));
                        S.Lamps[K] = Lens;
                    }
                    auto* M = Cast<UMaterialInstanceDynamic>(S.Lamps[K]->GetMaterial(0));
                    if (M) M->SetVectorParameterValue(TEXT("LightColor"),
                        K==Phase ? Colors[K] : FLinearColor(.008f,.009f,.01f));
                    S.Lamps[K]->SetVisibility(true);
                }
                S.Phase = Phase;
            }
            auto& A = S.Walker;
            A.bWalk = true;
            const double Sign = (FMath::FloorToInt((Time + I*7.)/32.)%2) ? -1. : 1.;
            const double Alpha = FMath::Clamp((T-18.)/12.,0.,1.);
            if (A.Person.IsValid() && A.Person->IsDown())
            {
                A.Forget();
                A.RespawnAfter = Time+32.;
            }
            if (A.Person.IsValid() && A.Lane!=INDEX_NONE)
            {
                // After an evacuation, walk on from the new sidewalk rather than catch up with the signal.
                if (FVector::DistSquared2D(Eye,A.Position)>FMath::Square(18200.)) A.Retire();
                else Pedestrian(A,Dt);
                continue;
            }
            if (A.Person.IsValid() && A.Person->IsEscaping())
            {
                const double Across = FVector::DotProduct(A.Person->GetActorLocation()-S.Center,S.Right);
                const double End = FMath::Abs(Across)<70. ? Sign : FMath::Sign(Across);
                const FVector Exit = FMath::Abs(Across)<S.Width+80. ? S.Right*End : FVector::ZeroVector;
                RunAway(A,Dt,S.Forward,Exit);
                continue;
            }
            A.Position = S.Center + S.Right * (Sign * (S.Width+94.) * (2*Alpha-1));
            A.Heading = S.Right*Sign;
            if (!A.Person.IsValid())
            {
                if (Time<A.RespawnAfter || (T>18 && T<30)) continue;
                if (!Allocate(A,I,true))
                {
                    A.RespawnAfter=Time+.65;
                    continue;
                }
            }
            Walk(A,Dt);
        }
    }

    // Forecast the corridor the player is travelling along, independently of free look.
    // Prefer through traffic beyond a bend and side streets feeding the next junction.
    // Rank once per refresh. Visibility and road support are checked at commit time.
    void RankCarSites(const FVector& Eye, const APawn& Player)
    {
        CarSites.Reset();
        CameraTravel=FVector::ZeroVector;
        // The controller keeps the character pawn while seated. Read the chassis,
        // not the animation/root motion of the attached rider.
        const auto* Car=Cast<ASDBDrivableVehicle>(Player.GetAttachParentActor());
        if (!Car) Car=Cast<ASDBDrivableVehicle>(&Player);
        if (!Car) return;
        const FVector Velocity=Car->GetVelocity();
        const double Speed=Velocity.Size2D();
        if (Speed<350.) return;
        const FVector Travel=Velocity.GetSafeNormal2D();
        CameraTravel=Travel*FMath::Min(Speed*.8,2600.);
        const double MinDistance=FMath::Clamp(5100.+Speed*1.6,5100.,9800.);
        for (int32 Id=0; Id<Lanes.Num(); ++Id)
        {
            const FLane& L=Lanes[Id];
            if (L.bDeadEnd || FVector::DistSquared2D(Eye,L.Origin)>FMath::Square(22200.)) continue;
            const double At=L.Length*SiteRandom.FRandRange(.18f,.82f);
            const FVector Delta=L.Sample(At,false)-Eye;
            const double Distance=Delta.Size2D();
            if (Distance<MinDistance || Distance>20500.) continue;
            const double Ahead=FVector::DotProduct(Delta,Travel);
            const double Along=FVector::DotProduct(L.Forward,Travel);
            const double Inbound=-FVector::DotProduct(Delta.GetSafeNormal2D(),L.Forward);
            const double Junction=L.Length-At+L.ToJunction;
            const bool Feeder=L.Approach!=INDEX_NONE && Junction>2100. && Junction<4800. &&
                FMath::Abs(Along)<.73 && FVector::DotProduct(Delta+Junction*L.Forward,Travel)>5500. &&
                FMath::Abs(FVector::CrossProduct(Delta+Junction*L.Forward,Travel).Z)<2200.;
            // Prefer vehicles following the same corridor or arriving from a side
            // street. Don't fill every slot with traffic on distant parallel roads.
            const double Side=FMath::Abs(FVector::CrossProduct(Delta,Travel).Z);
            const double Approach=FMath::Abs(FVector::CrossProduct(Delta+3000.*L.Forward,Travel).Z);
            double Score=SiteRandom.FRand()*2400.+Ahead+Inbound*1700.-.55*Side-.6*Approach;
            if (Feeder) Score+=5200.;
            if (Along<-.78 && Side<3000.) Score+=2500.;
            CarSites.Add(FCarSite{Id,At,Score});
        }
        CarSites.Sort([](const FCarSite& A,const FCarSite& B){return A.Score>B.Score;});
    }

    // A side street can be inside the camera cone but completely behind a block.
    // Require the same solid, static building across the padded body and its lead-in.
    // Never use trees, parked cars, other traffic or an unloaded cell as cover.
    bool BehindBuilding(const FVector& Camera,const FVector& P,const FLane& L) const
    {
        const UWorld* World=Owner->GetWorld();
        const FCollisionObjectQueryParams Objects(ECC_WorldStatic);
        const FCollisionQueryParams Query(SCENE_QUERY_STAT(HanbitTrafficCover),false,Owner.Get());
        FHitResult Center;
        if (!World->LineTraceSingleByObjectType(Center,Camera,P+FVector(0,0,120),Objects,Query)) return false;
        const auto* Mesh=Cast<UStaticMeshComponent>(Center.GetComponent());
        if (!Mesh || !Mesh->IsVisible() || !Mesh->GetStaticMesh() || Mesh->Mobility!=EComponentMobility::Static ||
            !Center.GetActor() || !Center.GetActor()->ActorHasTag(TEXT("SDB.HanbitOpenWorld.Generated"))) return false;
        const FVector Size=Mesh->GetStaticMesh()->GetBoundingBox().GetSize();
        if (Size.Z<320. || FMath::Min(Size.X,Size.Y)<380.) return false;
        for (double Front : {-340.,950.})
        for (double Side : {-165.,165.})
        for (double Height : {10.,275.})
        {
            const FVector Corner=P+Front*L.Forward+Side*L.Right+FVector(0,0,Height);
            FHitResult Hit;
            if (!World->LineTraceSingleByObjectType(Hit,Camera,Corner,Objects,Query) ||
                Hit.GetComponent()!=Mesh || Hit.Item!=Center.Item ||
                FVector::DistSquared(Hit.ImpactPoint,Corner)<FMath::Square(350.)) return false;
        }
        return true;
    }

    bool Concealed(const FSDBGameplayView& View,const FVector& P,const FLane& L) const
    {
        if (!View.IsValid()) return false;
        // Include the first few metres of travel, even at the sides of the screen.
        if (View.IsOutside(P+FVector(0,0,110),465.f) &&
            View.IsOutside(P+L.Forward*550.+FVector(0,0,110),465.f)) return true;
        if (CameraTravel.IsNearlyZero()) return false;
        return BehindBuilding(View.GetOrigin(),P,L) && BehindBuilding(View.GetOrigin()+CameraTravel,P,L);
    }

    // Keep the original placement tests for both a new pair and a recycled pair.
    bool Place(int32 I, const FVector& Eye, bool bReuse, const FSDBGameplayView* View = nullptr)
    {
        auto& A = Agents[I];
        const bool Ranked=!A.bWalk && !CameraTravel.IsNearlyZero();
        if ((!A.bWalk && !View) || (!Ranked && Candidates.IsEmpty())) return false;
        int32 Tests=0;
        const int32 Count=Ranked ? CarSites.Num() : 16;
        for (int32 Attempt=0; Attempt<Count; ++Attempt)
        {
            // Seed occasional walking pairs. Keep the normal pavement and overlap checks.
            const FAgent* Friend = A.bWalk && Attempt==0 && (I-CarSlots)%6==1 &&
                Agents[I-1].Lane!=INDEX_NONE && Agents[I-1].Person.IsValid() &&
                Agents[I-1].Person->CanReuseWalker() ? &Agents[I-1] : nullptr;
            const int32 Id=Friend ? Friend->Lane : Ranked ? CarSites[Attempt].Lane : Candidates[Random.RandRange(0,Candidates.Num()-1)];
            const FLane& L = Lanes[Id];
            if (A.bWalk ? L.Half<430 : L.bDeadEnd) continue;
            const double At=Friend ? Friend->Along+147. : Ranked ? CarSites[Attempt].At : L.Length*Random.FRandRange(.15f,.85f);
            if (Friend && At>L.Length-160.) continue;
            const FVector P = L.Sample(At,A.bWalk);
            if (FVector::DistSquared2D(P,Eye)<FMath::Square(3100.)) continue;
            if (!A.bWalk && (FVector::DistSquared2D(P,Eye)<FMath::Square(5000.) ||
                (bReuse && FVector::DistSquared2D(P,A.Position)<FMath::Square(8500.)))) continue;
            if (!A.bWalk && ((L.Approach!=INDEX_NONE && L.Length-At+L.ToJunction<1600.) ||
                (Lanes[Id^1].Approach!=INDEX_NONE && At+Lanes[Id^1].ToJunction<1250.))) continue;
            const auto Occupied = [P,&A,Friend](const FAgent& B)
            {
                return &A!=&B && Friend!=&B && B.Lane!=INDEX_NONE && B.bWalk==A.bWalk &&
                       FVector::DistSquared2D(P,B.Position)<FMath::Square(A.bWalk ? 440. : 2100.);
            };
            if (Agents.ContainsByPredicate(Occupied)) continue;
            if (!A.bWalk && Signals.ContainsByPredicate([P](const FSignal& S)
                { return S.bNearby && FVector::DistSquared2D(P,S.Center)<FMath::Square(1140.); })) continue;
            if (!A.bWalk)
            {
                if (++Tests>28) break;
                if (!Concealed(*View,P,L) || (PreviousView && !Concealed(*PreviousView,P,L))) continue;
            }
            const FVector PreviousPosition = A.Position, PreviousHeading = A.Heading;
            A.Position = P;
            A.Heading = L.Forward;
            if (!Allocate(A,I,false,bReuse))
            {
                A.Position = PreviousPosition;
                A.Heading = PreviousHeading;
                continue;
            }
            if (!A.bWalk)
            {
                A.HiddenSince = -1.;
                A.ProbePhase=I;
                UpdateDetail(A,Eye,true);
            }
            A.Lane = Id;
            A.Turn = NextLane(A);
            A.Along = At;
            if (Friend)
            {
                const double Meet = Owner->GetWorld()->GetTimeSeconds()+.5;
                A.Person->PlanChat(Meet);
                Friend->Person->PlanChat(Meet);
            }
            if (Ranked && A.Turn!=INDEX_NONE)
            {
                // A clear, hidden through lane can join the simulation already rolling.
                // Keep the usual stationary start in queues or beside an obstacle.
                const double InitialSpeed=FMath::Min(620.,TargetSpeed(A,L,Eye));
                FCollisionQueryParams Query(SCENE_QUERY_STAT(HanbitRollingStart),false,A.Car.Get());
                Query.AddIgnoredActor(A.Person.Get());
                if (InitialSpeed>280. && !Owner->GetWorld()->OverlapBlockingTestByChannel(
                    P+L.Forward*740.+FVector(0,0,95),L.Forward.Rotation().Quaternion(),
                    ECC_Vehicle,FCollisionShape::MakeBox(FVector(530,150,72)),Query))
                {
                    A.Car->Drive(.15f,0.f,0.f,false);
                    A.Car->GetMesh()->SetPhysicsLinearVelocity(L.Forward*InitialSpeed);
                }
            }
            return true;
        }
        return false;
    }

    void Populate(const FVector& Eye, const APlayerController& PC)
    {
        Candidates.Reset();
        FNetwork::Get().VisitOrigins(Eye, 13800., [&](int32 I)
        {
            const double D = FVector::DistSquared2D(Eye, Lanes[I].Origin);
            if (D > FMath::Square(3400.) && D < FMath::Square(13800.)) Candidates.Add(I);
        });
        Candidates.Sort(); // Preserve baked traversal order for seeded placement.
        PreviousView=MoveTemp(LastView);
        LastView.Emplace(PC);
        RankCarSites(Eye,*PC.GetPawn());
        CarCursor=0;
        bRefill=true;
        NextWalker=0;
    }

    void ServiceWalkers(const FVector& Eye)
    {
        // Budget one new clothed pedestrian each frame, even when several slots
        // cross the streaming boundary together. Do not delay ongoing movement.
        while (NextWalker<Agents.Num())
        {
            const int32 I=NextWalker++;
            auto& A = Agents[I];
            if (!A.bWalk) continue;
            if (I >= CarSlots + WalkerLimit)
            {
                if (A.Lane!=INDEX_NONE && A.Person.IsValid() && A.Person->CanReuseWalker() &&
                    FVector::DistSquared2D(Eye,A.Person->GetActorLocation()) > FMath::Square(3800.) &&
                    !A.Person->WasRecentlyRendered(.6f) && LastView && LastView->IsOutside(A.Person->GetActorLocation(),160.))
                    A.Retire();
                continue;
            }
            if (A.Lane!=INDEX_NONE && FVector::DistSquared2D(Eye,A.Position)>FMath::Square(18200.))
            {
                // The actual capsule may be well behind its route target.
                if (A.Person.IsValid() && A.Person->CanReuseWalker() &&
                    FVector::DistSquared2D(Eye,A.Person->GetActorLocation())>FMath::Square(18200.))
                {
                    if (Place(I,Eye,true)) return;
                    A.Retire();
                    continue;
                }
                A.Retire();
            }
            if (A.Lane==INDEX_NONE && A.RespawnAfter<=Owner->GetWorld()->GetTimeSeconds() && Place(I,Eye,false)) return;
        }
    }

    // Each slot owns one model and its attached driver. Reuse directly, without
    // leaving invisible active Chaos bodies or detached drivers in a parking area.
    void ServiceCars(const FVector& Eye, const APlayerController& PC)
    {
        const FSDBGameplayView View(PC);
        const double Now = PC.GetWorld()->GetTimeSeconds();
        while (CarCursor<Agents.Num())
        {
            const int32 I=CarCursor++;
            auto& A=Agents[I];
            if (A.bWalk || A.Lane==INDEX_NONE) continue;
            ASDBDrivableVehicle* Car=A.Car.Get();
            ASDBTrafficCitizen* Driver=A.Person.Get();
            if (Car && (Car->GetController() || Car->ActorHasTag(TEXT("SDB.Hanbit.Claimed"))))
            {
                Car->Tags.Remove(PriorityTag);
                A.Forget();
                continue;
            }
            if (Car && !View.CanRelease(*Car, Eye, I>=CarLimit ? 5000. : 18200., Now, A.HiddenSince)) continue;
            if (Car && PreviousView && !PreviousView->IsOutside(Car->GetActorLocation(),465.f)) continue;
            if (I>=CarLimit) { A.Retire(); return; }
            const auto* Health=Driver ? Driver->FindComponentByClass<USDBHealthComponent>() : nullptr;
            if (Car && Driver && Driver->IsDriving() && Driver->GetAttachParentActor()==Car &&
                Health && Health->GetHealth()>=Health->GetMaxHealth() && Car->CanReduceTrafficDetail())
            {
                // No safe destination this refresh? Keep the original car and driver running.
                if (Place(I,Eye,true,&View)) ++Recycled;
            }
            else
            {
                A.Retire();
                ++Retired;
            }
            return;
        }

        // Keep the one-new-car budget per refresh, on a frame without a retirement.
        if (!bRefill) return;
        bRefill=false;
        for (int32 I=0; I<Agents.Num(); ++I)
        {
            auto& A=Agents[I];
            if (I>=CarLimit || A.bWalk || A.Lane!=INDEX_NONE || A.RespawnAfter>Owner->GetWorld()->GetTimeSeconds()) continue;
            if (Place(I,Eye,false,&View)) { ++Spawned; break; }
        }
    }

    int32 NextLane(const FAgent& A, int32 FromLane=INDEX_NONE)
    {
        const FLane& L = Lanes[FromLane==INDEX_NONE ? A.Lane : FromLane];
        int32 Next = INDEX_NONE;
        double Best = -100;
        const int32 Junction = A.bReverseWalk ? L.From : L.To;
        const int32 Previous = A.bReverseWalk ? L.To : L.From;
        const FVector Travel = A.bReverseWalk ? -L.Forward : L.Forward;
        for (const int32 Id : Exits[Junction])
        {
            const FLane& Exit = Lanes[Id];
            if (Exit.To == Previous || (A.bWalk ? Exit.Half<430 : Exit.bDeadEnd)) continue;
            const double Cos = FVector::DotProduct(Travel,Exit.Forward);
            if (Cos<-.52) continue;
            if (!A.bWalk && Exits[Junction].Num()>2 && Cos<.95)
            {
                const double Span=L.CornerSpan(Exit);
                if (FVector::DistSquared2D(L.Sample(L.Length-Span,false),Exit.Sample(Span,false)) <
                    FMath::Square(630.)) continue;
            }
            const double Score = Cos + (L.Street==Exit.Street ? .3 : 0.) + Random.FRand()*1.7;
            // Build() emits each edge and its reverse consecutively.
            if (Score>Best) { Best=Score; Next=A.bReverseWalk ? (Id^1) : Id; }
        }
        return Next;
    }

    void UpdateDetail(FAgent& A, const FVector& Eye, bool bPlaced=false)
    {
        EDetail Next = EDetail::Near;
        const bool bWalking = A.bWalk && A.Person.IsValid() && A.Person->State == ESDBCitizenState::Walking;
        const bool bDriving = A.Car.IsValid() && A.Person.IsValid() && A.Person->IsDriving() &&
            A.Car->CanReduceTrafficDetail();
        if (TrafficLOD.GetValueOnGameThread() && (bWalking || bDriving))
        {
            // Separate enter/leave radii. A recycled slot starts a fresh distance decision.
            const double R2 = FVector::DistSquared2D(bWalking ? A.Person->GetActorLocation() : A.Position,Eye);
            if (R2 > FMath::Square(!bPlaced && A.Detail == EDetail::Far ? 7200. : 8500.)) Next = EDetail::Far;
            else if (R2 > FMath::Square(bPlaced || A.Detail == EDetail::Near ? 4500. : 3500.)) Next = EDetail::Mid;
        }
        A.SetDetail(Next);
    }

    // Snapshot all car poses before assigning priority to avoid stale leader positions.
    void PrepareCar(FAgent& A, float Dt)
    {
        auto* Car=A.Car.Get();
        if (!Car) { A.Retire(); return; }
        if (Car->ActorHasTag(TEXT("SDB.Hanbit.Claimed")))
        {
            Car->Tags.Remove(PriorityTag);
            A.Forget();
            return;
        }
        const FVector Actual=Car->GetActorLocation();
        A.Position=FVector(Actual.X,Actual.Y,0);
        A.Heading=Car->GetActorForwardVector().GetSafeNormal2D();
        auto& P=A.DriveState.Passage;
        if (!A.Person.IsValid() || !A.Person->IsDriving() || Car->IsDriveDisabled())
        {
            P=FPassage();
            Car->Tags.Remove(PriorityTag);
            Car->Park();
            return;
        }
        const FLane& L=Lanes[A.Lane];
        A.Along=L.Project(A.Position);
        if (A.Turn!=INDEX_NONE)
        {
            const FLane& Next=Lanes[A.Turn];
            const double ExitAlong=Next.Project(A.Position);
            const bool Turning=Exits[L.To].Num()>2 && FVector::DotProduct(L.Forward,Next.Forward)<.95;
            // An inside turn can finish without ever crossing the old lane's
            // centre plane. Use actual progress and alignment on the exit.
            const bool Joined=Turning
                ? P.bGranted && ExitAlong>600. && FVector::DotProduct(A.Heading,Next.Forward)>.72 &&
                  FMath::Abs(FVector::DotProduct(A.Position-Next.Sample(0,false),Next.Right))<300.
                : A.Along>=L.Length;
            if (Joined)
            {
                if (P.Node==L.To)
                {
                    P.bLeaving=true;
                    // A car pushed past the line must still be able to clear the box.
                    P.bGranted=true;
                }
                A.Lane=A.Turn;
                A.Turn=P.Approach==A.Lane ? P.Exit : NextLane(A);
                A.Along=ExitAlong;
            }
        }
        if (P.bLeaving)
        {
            if (FVector::DistSquared2D(A.Position,Points[P.Node].Location()) <
                FMath::Square(JunctionWidths[P.Node]+395.)) return;
            P=FPassage();
        }
        const FLane& Current=Lanes[A.Lane];
        const double Distance=Current.Length-A.Along+Current.ToJunction;
        if (Current.Approach==INDEX_NONE || Distance>3100.)
        {
            P=FPassage();
            return;
        }
        if (P.Approach!=Current.Approach)
        {
            P=FPassage();
            P.Approach=Current.Approach;
            P.Node=Lanes[P.Approach].To;
            P.Exit=P.Approach==A.Lane ? A.Turn : NextLane(A,P.Approach);
            P.Ticket=++NextTicket;
        }
        P.Distance=Distance;
        P.Retry=FMath::Max(0.f,P.Retry-Dt);
        // A red crossing or parked car upstream must not reserve an empty junction.
        if (P.bGranted && Distance>JunctionWidths[P.Node]+300. && Car->GetVelocity().SizeSquared2D()<1600.)
        {
            P.HeldStill+=Dt;
            if (P.HeldStill>2.5f)
            {
                P.bGranted=false;
                P.Retry=1.5f;
                P.Ticket=++NextTicket;
                P.HeldStill=0;
            }
        }
        else P.HeldStill=0;
    }

    bool ExitBlocked(const FAgent& A) const
    {
        const auto& P=A.DriveState.Passage;
        if (P.Exit==INDEX_NONE) return true;
        const FLane& Exit=Lanes[P.Exit];
        // Check the receiving lane, including a player standing just beyond the
        // junction. Other approaches can still use an unobstructed exit.
        FCollisionQueryParams Query(SCENE_QUERY_STAT(HanbitExit),false,A.Car.Get());
        Query.AddIgnoredActor(A.Person.Get());
        const double Width=JunctionWidths[P.Node];
        return Owner->GetWorld()->OverlapBlockingTestByChannel(
            Exit.Sample(Width+345.,false)+FVector(0,0,90),Exit.Forward.Rotation().Quaternion(),
            ECC_Vehicle,FCollisionShape::MakeBox(FVector(425,120,65)),Query);
    }

    void AssignPriority()
    {
        // Compare tickets only among approach leaders. A queued car cannot
        // outvote its own leader and form a three-way circular wait.
        TArray<FAgent*,TInlineAllocator<8>> Leaders;
        for (FAgent& A : Agents)
        {
            const auto& P=A.DriveState.Passage;
            if (P.Node==INDEX_NONE || P.bGranted || P.Distance>2050. || P.Retry>0) continue;
            const bool Blocked=Agents.ContainsByPredicate([&P](const FAgent& B)
            {
                const auto& Q=B.DriveState.Passage;
                if (Q.Node!=P.Node) return false;
                return Q.bGranted || (Q.Approach==P.Approach &&
                    (Q.Distance<P.Distance || (Q.Distance==P.Distance && Q.Ticket<P.Ticket)));
            });
            if (!Blocked) Leaders.Add(&A);
        }
        Leaders.Sort([](const FAgent& A, const FAgent& B)
        {
            return A.DriveState.Passage.Ticket<B.DriveState.Passage.Ticket;
        });
        for (FAgent* A : Leaders)
        {
            auto& P=A->DriveState.Passage;
            if (Leaders.ContainsByPredicate([&P](const FAgent* B)
                { return B->DriveState.Passage.Node==P.Node && B->DriveState.Passage.bGranted; })) continue;
            if (ExitBlocked(*A)) P.Retry=.25f;
            else P.bGranted=true;
        }
    }

    double TargetSpeed(const FAgent& A, const FLane& L, const FVector& Player) const
    {
        double Speed = L.Half>=700 ? 1120. : L.Half>=500 ? 870. : 630.;
        if (A.Person.IsValid())
        {
            Speed*=A.Person->CruiseScale;
            if (A.Person->IsYielding(Owner->GetWorld()->GetTimeSeconds())) Speed*=.54;
        }
        auto Yield = [&Speed](double Distance)
        {
            Speed = FMath::Min(Speed,FMath::Sqrt(FMath::Max(0.,Distance)*880.));
        };
        for (const FSignal& S : Signals)
        {
            if (!S.bNearby || S.Phase==2 || S.Street!=L.Street) continue;
            const double D = FVector::DotProduct(S.Center-A.Position,L.Forward);
            if (D>365 && D<3000 && (S.Phase==0 || D>580+A.Car->GetVelocity().SizeSquared2D()/880.)) Yield(D-680);
        }
        auto Obstacle = [&](const FVector& P, double Gap, double Width)
        {
            const FVector Diff = P-A.Position;
            const double Ahead = FVector::DotProduct(Diff,L.Forward);
            if (Ahead>0 && Ahead<2800 && FMath::Abs(FVector::DotProduct(Diff,L.Right))<Width)
                Yield(Ahead-Gap);
        };
        Obstacle(Player,700,218);
        // Let a nearby person reach either front door before the signal changes.
        const auto* Car = A.Car.Get();
        if (Car && Car->GetVelocity().Size2D()<190. &&
            (FVector::DistSquared2D(Player,Car->GetActorTransform().TransformPosition(Car->DriverDoor))<FMath::Square(210.) ||
             FVector::DistSquared2D(Player,Car->GetActorTransform().TransformPosition(Car->PassengerDoor))<FMath::Square(210.)))
            return 0.;
        for (const FSignal& S : Signals)
            if (S.bNearby && S.Walker.Person.IsValid()) Obstacle(S.Walker.Person->GetActorLocation(),445,148);
        for (const FAgent& B : Agents)
        {
            if (&A==&B || B.Lane==INDEX_NONE) continue;
            if (B.bWalk && B.Person.IsValid()) Obstacle(B.Person->GetActorLocation(),430,135);
            else if (B.Car.IsValid())
            {
                const double Closing=FMath::Max(0.,Car->GetVelocity().Size2D()-
                    FVector::DotProduct(B.Car->GetVelocity(),L.Forward));
                Obstacle(B.Position,635.+Closing*.25,224.);
            }
        }
        return Speed;
    }

    FVector RoadGoal(const FAgent& A, double Speed, double& Wanted) const
    {
        const FLane& L=Lanes[A.Lane];
        const double Remaining=L.Length-A.Along;
        const double Look=FMath::Clamp(310.+Speed*.48,340.,790.);
        if (A.Turn==INDEX_NONE)
        {
            Wanted=FMath::Min(Wanted,FMath::Sqrt(FMath::Max(0.,Remaining-340.)*700.));
            return L.Sample(FMath::Min(A.Along+Look,L.Length),false);
        }
        const FLane& Next=Lanes[A.Turn];
        if (Exits[L.To].Num()<=2 || FVector::DotProduct(L.Forward,Next.Forward)>=.95)
            return Remaining<Look ? Next.Sample(Look-Remaining,false) : L.Sample(A.Along+Look,false);
        if (!A.DriveState.Passage.bGranted)
            return L.Sample(A.Along+Look,false);

        // Connect lane offsets with tangents on both sides. Progress is measured
        // on the curve rather than by overshooting the centre of the junction.
        Wanted=FMath::Min(Wanted,370.);
        const double Span=L.CornerSpan(Next);
        const FVector Start=L.Sample(L.Length-Span,false);
        const FVector End=Next.Sample(Span,false);
        const double Arm=FVector::Dist2D(Start,End)*.38;
        const FVector B=Start+L.Forward*Arm;
        const FVector C=End-Next.Forward*Arm;
        const auto Point=[&](double T)
        {
            const double U=1.-T;
            return Start*(U*U*U)+B*(3.*U*U*T)+C*(3.*U*T*T)+End*(T*T*T);
        };
        FVector Nearest=Start;
        int32 Segment=0;
        double Best=FVector::DistSquared2D(A.Position,Start);
        constexpr int32 Steps=16;
        for (int32 I=1; I<=Steps; ++I)
        {
            const FVector P=Point(double(I)/Steps);
            const double D=FVector::DistSquared2D(A.Position,P);
            if (D<Best) { Best=D; Nearest=P; Segment=I; }
        }
        double Ahead=FMath::Clamp(255.+Speed*.25,255.,380.);
        for (int32 I=Segment+1; I<=Steps; ++I)
        {
            const FVector P=Point(double(I)/Steps);
            const double Length=FVector::Dist2D(Nearest,P);
            if (Length>Ahead) return Nearest+(P-Nearest)*(Ahead/Length);
            Nearest=P;
            Ahead-=Length;
        }
        return End+Next.Forward*Ahead;
    }

    // Use only a clear inner strip of a wide, straight carriageway.
    void UpdateBypass(FAgent& A, const FLane& L, const FHitResult& Ahead, float Dt)
    {
        auto& D=A.DriveState;
        auto* Parked=D.Parked.Get();
        if (Parked && (D.Passage.Node!=INDEX_NONE || L.Half<700 ||
            FVector::DotProduct(Parked->GetActorLocation()-A.Position,L.Forward)<-660. ||
            Parked->GetVelocity().SizeSquared2D()>FMath::Square(45.)))
        {
            D.Parked.Reset();
            Parked=nullptr;
        }
        if (!Parked && Ahead.bBlockingHit && Ahead.Distance>700. && L.Half>=700 && L.Approach==INDEX_NONE &&
            D.Passage.Node==INDEX_NONE && D.Bypass<1.f && D.Cooldown<=0)
        {
            auto* Candidate=Cast<ASDBDrivableVehicle>(Ahead.GetActor());
            if (Candidate && !Candidate->ActorHasTag(TEXT("SDB.Hanbit.TrafficCar")) &&
                Candidate->GetVelocity().SizeSquared2D()<100. &&
                FMath::Abs(FVector::DotProduct(Candidate->GetActorForwardVector(),L.Forward))>.97)
            {
                D.Cooldown=.45f;
                const FVector Centre=L.Sample(A.Along,false);
                const FVector Delta=Candidate->GetActorLocation()-Centre;
                const bool NearSignal=Signals.ContainsByPredicate([&](const FSignal& S)
                    { return S.bNearby && FVector::DistSquared2D(S.Center,Centre)<FMath::Square(3000.); });
                FCollisionQueryParams Query(SCENE_QUERY_STAT(HanbitPass),false,A.Car.Get());
                Query.AddIgnoredActor(A.Person.Get());
                const bool Straight=A.Turn!=INDEX_NONE &&
                    FVector::DotProduct(Lanes[A.Turn].Forward,L.Forward)>.995;
                if (Straight && !NearSignal && FMath::Abs(FVector::DotProduct(Delta,L.Right))<60. &&
                    FMath::Abs(FVector::DotProduct(A.Position-Centre,L.Right))<85. &&
                    !Owner->GetWorld()->OverlapBlockingTestByChannel(
                        Centre+L.Forward*1220.-L.Right*320.+FVector(0,0,88),L.Forward.Rotation().Quaternion(),
                        ECC_Vehicle,FCollisionShape::MakeBox(FVector(1750,132,67)),Query))
                {
                    D.Parked=Candidate;
                    Parked=Candidate;
                }
            }
        }
        D.Bypass=FMath::FInterpConstantTo(D.Bypass,Parked ? 320.f : 0.f,Dt,Parked ? 410.f : 125.f);
    }

    void Drive(FAgent& A, const FVector& Eye, float Dt)
    {
        auto* Car=A.Car.Get();
        if (!Car || !A.Person.IsValid() || !A.Person->IsDriving() || Car->IsDriveDisabled()) return;
        auto& D=A.DriveState;
        const auto& P=D.Passage;
        if (P.bGranted!=Car->ActorHasTag(PriorityTag))
        {
            if (P.bGranted) Car->Tags.AddUnique(PriorityTag);
            else Car->Tags.Remove(PriorityTag);
        }
        const FLane& L=Lanes[A.Lane];
        const double Speed=Car->GetVelocity().Size2D();
        D.Cooldown=FMath::Max(0.f,D.Cooldown-Dt);
        D.Stopped=Speed<35. ? D.Stopped+Dt : 0.f;
        if (Car->ActorHasTag(TEXT("SDB.CrashStop"))) { Car->Park(); return; }
        double Wanted=TargetSpeed(A,L,Eye);
        if (Events.IsValid()) Wanted*=Events->Slowdown(*Car,Owner->GetWorld()->GetTimeSeconds());
        if (P.Node!=INDEX_NONE)
        {
            Wanted=FMath::Min(Wanted,520.);
            if (!P.bGranted)
            {
                const double Gap=P.Distance-JunctionWidths[P.Node]-440.;
                Wanted=FMath::Min(Wanted,FMath::Sqrt(FMath::Max(0.,Gap)*620.));
            }
        }

        UWorld* World=Owner->GetWorld();
        FCollisionQueryParams Query(SCENE_QUERY_STAT(HanbitFollowing),false,Car);
        Query.AddIgnoredActor(A.Person.Get());
        // Leave room below the probe for the road mesh and suspension travel.
        const FVector Start=Car->GetActorLocation()+FVector(0,0,107);
        const FVector Forward=A.Heading;
        const double Range=FMath::Max(L.Half>=700 ? 1670. : 750.,530.+Speed*.45+Speed*Speed/700.);
        FHitResult Hit;
        // Only reuse a clear straight-road probe, never a hit. Spread work over
        // slots and bound staleness in time, distance and heading even at low FPS.
        const bool Far=A.Detail==EDetail::Far;
        if (Far) ++FarFrames;
        else if (A.Detail==EDetail::Mid) ++MidFrames;
        else ++NearFrames;
        const double Now=World->GetTimeSeconds();
        const bool CanWait=A.Detail!=EDetail::Near && P.Node==INDEX_NONE && D.BackUp<=0.f &&
            D.Bypass<=0.f && !D.Parked.IsValid() && Speed<1300.;
        const bool Skip=CanWait && Now<D.ClearUntil && (Frame+A.ProbePhase)%(Far ? 4 : 2)!=0 &&
            FVector::DistSquared(Start,D.ProbeOrigin)<FMath::Square(60.) &&
            FVector::DotProduct(Forward,D.ProbeHeading)>.9998;
        bool Blocked=false;
        if (Skip) ++SkippedProbes;
        else
        {
            Blocked=World->SweepSingleByChannel(Hit,Start,Start+Forward*Range,
                FQuat::Identity,ECC_Vehicle,FCollisionShape::MakeSphere(78),Query);
            D.ClearUntil=CanWait && !Blocked ? Now+(Far ? 1./15. : 1./30.) : 0.;
            D.ProbeOrigin=Start;
            D.ProbeHeading=Forward;
        }
        UpdateBypass(A,L,Hit,Dt);

        const FVector Goal=RoadGoal(A,Speed,Wanted)-L.Right*D.Bypass;
        const FVector Aim=(Goal-A.Position).GetSafeNormal2D();
        const double Angle=FMath::Atan2(FVector::CrossProduct(Forward,Aim).Z,FVector::DotProduct(Forward,Aim));
        const float Steer=float(FMath::Clamp(Angle*1.85,-1.,1.));
        // Reacquire the lane at low speed after a shove. Only back away from
        // static scenery; never reverse to get past a pedestrian or a queue.
        if (FMath::Abs(Angle)>.65 || D.Bypass>0.f) Wanted=FMath::Min(Wanted,285.);
        const bool StaticBlock=Blocked && Hit.GetComponent() &&
            Hit.GetComponent()->GetCollisionObjectType()==ECC_WorldStatic && Hit.Distance<365.;
        if (StaticBlock && Wanted>100. && D.Stopped>2. && D.Cooldown<=0 &&
            P.Node==INDEX_NONE && FMath::Abs(Angle)>.45)
        {
            D.BackUp=.85f;
            D.Cooldown=6.f;
        }
        if (D.BackUp>0.f)
        {
            D.BackUp=FMath::Max(0.f,D.BackUp-Dt);
            if (Wanted>100. && P.Node==INDEX_NONE &&
                !World->OverlapBlockingTestByChannel(Start-Forward*310.,Forward.Rotation().Quaternion(),
                    ECC_Vehicle,FCollisionShape::MakeBox(FVector(300,153,74)),Query))
            {
                Car->Drive(0.f,Speed<165. ? .32f : 0.f,-Steer,false);
                return;
            }
            D.BackUp=0.f;
            Car->Park();
            return;
        }

        if (Blocked)
        {
            const bool Pedestrian=Cast<APawn>(Hit.GetActor()) && !Cast<ASDBDrivableVehicle>(Hit.GetActor());
            const double Gap=Hit.Distance-(Pedestrian ? 400. : 345.);
            Wanted=FMath::Min(Wanted,FMath::Sqrt(FMath::Max(0.,Gap)*650.));
        }
        if (Wanted<5 && Speed<40)
        {
            Car->Park();
            return;
        }
        const double Error=Wanted-Speed;
        const float Brake=float(FMath::Clamp(-Error/240.,0.,1.));
        // The existing vehicle's brake-only pedal can select reverse. Use its service brake path.
        const float Throttle=Brake>0 ? .001f : float(FMath::Clamp(Error/420.+.08,0.,.68));
        Car->Drive(Throttle,Brake,Steer,false);
    }

    void Pedestrian(FAgent& A,float Dt)
    {
        if (!A.Person.IsValid() || A.Person->IsDown())
        {
            A.Forget();
            A.RespawnAfter=Owner->GetWorld()->GetTimeSeconds()+8.;
            return;
        }
        if (A.Person->IsReacting()) return;
        const FLane& L=Lanes[A.Lane];
        if (A.Person->IsEscaping())
        {
            RunAway(A,Dt,L.Forward,FVector::ZeroVector);
            return;
        }
        if (!A.Person->IsIdle(Owner->GetWorld()->GetTimeSeconds()) &&
            FVector::DistSquared2D(A.Position,A.Person->GetActorLocation())<FMath::Square(88.))
            A.Along += Dt*(A.bReverseWalk ? -140. : 140.)*A.Person->Pace;
        if (A.bReverseWalk ? A.Along<=0. : A.Along>=L.Length)
        {
            A.Lane=A.Turn;
            if (A.Lane==INDEX_NONE) { A.Retire(); return; }
            A.Along += A.bReverseWalk ? Lanes[A.Lane].Length : -L.Length;
            A.Turn=NextLane(A);
        }
        const FLane& Current=Lanes[A.Lane];
        const FVector Target=Current.Sample(A.Along,true);
        A.Position+=(Target-A.Position).GetClampedToMaxSize(175.*Dt);
        A.Heading=A.bReverseWalk ? -Current.Forward : Current.Forward;
        Walk(A,Dt);
    }

    // The block's instances are placement data only. Register them before the
    // block's first frame, even while the drivable classes are loading.
    struct FParkingBay
    {
        TWeakObjectPtr<UInstancedStaticMeshComponent> Source;
        FTransform At;
        int32 Model = INDEX_NONE;
        TWeakObjectPtr<ASDBDrivableVehicle> Car;
    };
    TMap<FIntVector, FParkingBay> Parking;
    TSet<FIntVector> ClaimedBays;
    double NextParkingCheck = 0.;

    void RegisterParking(ULevel* Level, UWorld* World)
    {
        if (!Level || !World || World != ParkingWorld.Get()) return;
        for (AActor* Actor : Level->Actors)
        {
            if (!IsValid(Actor)) continue;
            TInlineComponentArray<UInstancedStaticMeshComponent*> Components(Actor);
            for (auto* Source : Components)
            {
                if (!Source->ComponentHasTag(TEXT("SDB.HanbitCity.Infill"))) continue;
                const int32 Model = Source->ComponentHasTag(TEXT("IF_Sedan")) ? 0 :
                    Source->ComponentHasTag(TEXT("IF_Wagon")) ? 1 : Source->ComponentHasTag(TEXT("IF_Compact")) ? 2 :
                    Source->ComponentHasTag(TEXT("IF_Van")) ? 3 : INDEX_NONE;
                if (Model == INDEX_NONE) continue;
                Source->SetHiddenInGame(true);
                Source->SetCollisionEnabled(ECollisionEnabled::NoCollision);
                for (int32 Index = 0; Index < Source->GetInstanceCount(); ++Index)
                {
                    FTransform At;
                    if (!Source->GetInstanceTransform(Index, At, true)) continue;
                    const FVector Base = At.GetLocation();
                    const FIntVector Key(FMath::RoundToInt(Base.X),FMath::RoundToInt(Base.Y),FMath::RoundToInt(Base.Z));
                    if (ClaimedBays.Contains(Key)) continue;
                    auto& Bay = Parking.FindOrAdd(Key);
                    Bay.Source = Source;
                    Bay.At = At;
                    Bay.Model = Model;
                    NextParkingCheck = 0.;
                }
            }
        }
    }
    TWeakObjectPtr<UWorld> ParkingWorld;

    void UpdateParking(UWorld& World, const FVector& Eye)
    {
        const double Now = World.GetTimeSeconds();
        if (Now < NextParkingCheck) return;
        NextParkingCheck = Now + .2;
        for (auto It = Parking.CreateIterator(); It; ++It)
        {
            auto& Bay = It.Value();
            ASDBDrivableVehicle* Car = Bay.Car.Get();
            if (Car && Car->ActorHasTag(TEXT("SDB.Hanbit.Claimed")))
            {
                ClaimedBays.Add(It.Key());
                It.RemoveCurrent();
                continue;
            }
            const FVector Base = Bay.At.GetLocation();
            const double DistanceSq = FVector::DistSquared2D(Eye, Base);
            const bool bLoaded = Bay.Source.IsValid() && Bay.Source->IsRegistered();
            if (!bLoaded || DistanceSq > FMath::Square(24500.))
            {
                if (Car) Car->Destroy();
                Bay.Car.Reset();
                if (!bLoaded) It.RemoveCurrent();
                continue;
            }
            // Preload beyond the 166 m render limit. The authored transform
            // already includes the road or raised parking slab elevation.
            if (Car || DistanceSq > FMath::Square(20500.)) continue;
            FActorSpawnParameters Params;
            Params.ObjectFlags |= RF_Transient;
            Params.OverrideLevel = World.PersistentLevel;
            Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
            Params.CustomPreSpawnInitialization = [](AActor* Spawned)
            {
                Spawned->Tags.AddUnique(TEXT("SDB.Hanbit.Parked"));
            };
            const FRotator Facing(0,Bay.At.Rotator().Yaw + 90.,0);
            Car = World.SpawnActor<ASDBDrivableVehicle>(Asset<UClass>(Bay.Model),Base,Facing,Params);
            if (Car)
            {
                Car->GetMesh()->SetCullDistance(16600.f);
                Bay.Car = Car;
            }
        }
    }

    void Step(UWorld& World, const APlayerController& PC, float Dt)
    {
        const FVector Eye = PC.GetPawn()->GetActorLocation();
        if (!bBuilt) Build(World);
        if (!bBuilt || !Owner.IsValid()) return;
        ++Frame;
        const double Now = World.GetTimeSeconds();
        if (Now >= NextObservation)
        {
            NextObservation = Now+.22;
            if (!Events.IsValid()) Events=USDBStreetEvents::Find(PC);
            if (Events.IsValid())
                for (auto& Agent : Agents)
                {
                    if (Agent.bWalk || !Agent.Car.IsValid() || Agent.Lane==INDEX_NONE || Agent.Turn==INDEX_NONE ||
                        Lanes[Agent.Lane].Length-Agent.Along>1150. || Agent.Car->GetDistanceTo(PC.GetPawn())>4400.) continue;
                    const double Turn=Lanes[Agent.Lane].Right.Dot(Lanes[Agent.Turn].Forward);
                    if (FMath::Abs(Turn)>.48) Events->Signal(*Agent.Car,Turn>0. ? 1 : -1,1.6);
                }
            const auto* Clock = World.GetSubsystem<USDBHanbitTimeSubsystem>();
            const double Hour = Clock ? Clock->Hour : 15.;
            const bool Rain = Clock && Clock->Weather==ESDBWeather::Rain;
            // Keep the daytime budget. Only retire surplus agents out of sight.
            const bool Night = Hour<5.5 || Hour>=23.;
            const bool Quiet = Hour<7. || Hour>=20.5;
            CarLimit = Night ? 4 : Quiet ? 6 : CarSlots;
            WalkerLimit = Night ? 4 : Quiet ? 8 : 12;
            for (const FAgent& A : Agents)
            {
                auto* Walker=A.Person.Get();
                if (!A.bWalk || !Walker) continue;
                const FVector Here = Walker->GetActorLocation();
                ASDBTrafficCitizen* Neighbor=nullptr;
                double NearD=FMath::Square(225.), CarD=FMath::Square(520.);
                TOptional<FVector> Car;
                for (const FAgent& B : Agents)
                {
                    if (&A==&B || !B.Person.IsValid() || B.Person->IsDown()) continue;
                    const FVector Other=B.Person->GetActorLocation();
                    const double D=FVector::DistSquared2D(Here,Other);
                    if (B.bWalk && D<NearD) { Neighbor=B.Person.Get(); NearD=D; }
                    if (!B.bWalk && D<CarD && B.Car.IsValid() && B.Car->GetVelocity().SizeSquared2D()>40000.)
                    {
                        CarD=D;
                        Car=Other;
                    }
                }
                Walker->ObserveStreet(Eye,Car.IsSet() ? &Car.GetValue() : nullptr,Neighbor,Rain,Now);
            }
        }
        UpdateParking(World,Eye);
        UpdateSignals(Eye,World.GetTimeSeconds(),Dt);
        for (FAgent& A : Agents)
            if (!A.bWalk && A.Lane!=INDEX_NONE) PrepareCar(A,Dt);
        AssignPriority();
        for (FAgent& A : Agents)
        {
            if (A.Lane==INDEX_NONE) continue;
            UpdateDetail(A,Eye);
            if (A.bWalk) Pedestrian(A,Dt);
            else Drive(A,Eye,Dt);
        }
        Refresh -= Dt;
        if (Refresh<=0)
        {
            Populate(Eye,PC);
            Refresh=.45f;
        }
        else if (bRefill) ServiceCars(Eye,PC);
        ServiceWalkers(Eye);
    }
};
} // namespace HanbitRoad

bool USDBHanbitTrafficSubsystem::DoesSupportWorldType(EWorldType::Type WorldType) const
{
    return WorldType==EWorldType::Game || WorldType==EWorldType::PIE;
}

void USDBHanbitTrafficSubsystem::OnWorldBeginPlay(UWorld& World)
{
    Super::OnWorldBeginPlay(World);
    if (World.GetNetMode()==NM_Standalone && HanbitRoad::Enabled.GetValueOnGameThread() &&
        UWorld::RemovePIEPrefix(World.GetPackage()->GetName())==TEXT("/Game/Maps/L_SDB_HanbitOpenWorld"))
    {
        Traffic=MakeShared<HanbitRoad::FHanbitTraffic>();
        Traffic->ParkingWorld = &World;
        FWorldDelegates::LevelAddedToWorld.AddSP(Traffic.ToSharedRef(), &HanbitRoad::FHanbitTraffic::RegisterParking);
        for (ULevel* Level : World.GetLevels()) Traffic->RegisterParking(Level, &World);
    }
}

void USDBHanbitTrafficSubsystem::Tick(float DeltaTime)
{
    if (!Traffic) return;
    UWorld* World=GetWorld();
    const auto* PC=World->GetFirstPlayerController();
    if (PC && PC->GetPawn()) Traffic->Step(*World,*PC,FMath::Min(DeltaTime,.08f));
}

void USDBHanbitTrafficSubsystem::OnWorldEndPlay(UWorld& World)
{
    if (Traffic && Traffic->bBuilt)
    {
        UE_LOG(LogTemp, Display, TEXT("Hanbit traffic pairs: spawned=%d recycled=%d retired=%d"),
            Traffic->Spawned,Traffic->Recycled,Traffic->Retired);
        UE_LOG(LogTemp, Display, TEXT("Hanbit pedestrians reused: %d"), Traffic->ReusedWalkers);
        UE_LOG(LogTemp, Display, TEXT("Hanbit traffic LOD: near=%d mid=%d far=%d skippedProbes=%d"),
            Traffic->NearFrames,Traffic->MidFrames,Traffic->FarFrames,Traffic->SkippedProbes);
    }
    if (Traffic) FWorldDelegates::LevelAddedToWorld.RemoveAll(Traffic.Get());
    Traffic.Reset();
    Super::OnWorldEndPlay(World);
}

TStatId USDBHanbitTrafficSubsystem::GetStatId() const
{
    RETURN_QUICK_DECLARE_CYCLE_STAT(USDBHanbitTrafficSubsystem,STATGROUP_Tickables);
}
