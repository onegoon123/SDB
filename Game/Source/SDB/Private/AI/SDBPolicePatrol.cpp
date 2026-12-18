#include "AI/SDBPolicePatrol.h"

#include "AI/SDBEnemyComponent.h"
#include "Combat/SDBHealthComponent.h"
#include "World/SDBGameplayView.h"
#include "AI/SDBWantedComponent.h"
#include "Animation/AnimSequence.h"
#include "Components/AudioComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/AssetManager.h"
#include "Engine/StaticMesh.h"
#include "Engine/StreamableManager.h"
#include "Engine/World.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Player/SDBPlayerController.h"
#include "Sound/SoundAttenuation.h"
#include "Sound/SoundWaveProcedural.h"
#include "Vehicles/SDBDrivableVehicle.h"
#include "Vehicles/SDBVehicleDriverComponent.h"
#include "Weapons/SDBWeaponComponent.h"
#include "Weapons/SDBWeaponOverlayAnimInstance.h"
#include "World/SDBHanbitRoads.h"

namespace HanbitPatrol
{
using HanbitRoad::FLane;
using HanbitRoad::FNetwork;

// The saved vehicle13 (black and white patrol car) and vehicle12 (yellow cab) have swapped SDB labels.
const FSoftObjectPath Sedan(TEXT("/Game/Vehicles/Taxi/BP_SDBTaxi.BP_SDBTaxi_C"));
const FSoftObjectPath Lens(TEXT("/Engine/BasicShapes/Sphere.Sphere"));
const FSoftObjectPath Lamp(TEXT("/Game/World/Hanbit/City/P6/M_HB6_Signal.M_HB6_Signal"));

// On two-lane approaches civilian traffic uses the outer lane. Keep patrols in the inner lane.
FVector PatrolPoint(const FLane& Lane, double Along)
{
    const double Offset = Lane.Half * (Lane.Half >= 700 ? .25 : .5);
    return Lane.Origin + Lane.Forward * Along + Lane.Right * Offset;
}

int32 NearestLane(const FVector& Position, const FVector& Heading, double Radius = 750.)
{
    const auto& Lanes = FNetwork::Get().Lanes;
    int32 Result = INDEX_NONE;
    double Best = FMath::Square(Radius);
    FNetwork::Get().VisitOrigins(Position, Radius + 2100., [&](int32 I)
    {
        const auto& Lane = Lanes[I];
        if (FVector::DistSquared2D(Lane.Origin, Position) > FMath::Square(Radius + 2100.)) return;
        const double Alignment = FVector::DotProduct(Lane.Forward, Heading);
        if (Alignment < -.15) return;
        const FVector P = PatrolPoint(Lane, FMath::Clamp(Lane.Project(Position), 0., Lane.Length));
        const double Score = FVector::DistSquared2D(Position, P) +
            (Heading.IsNearlyZero() ? 0. : (1. - Alignment) * FMath::Square(420.));
        if (Score < Best || (Score == Best && I < Result)) { Best = Score; Result = I; }
    });
    return Result;
}

// Search directed lanes, not just intersections: the incoming direction determines legal exits.
bool RouteTo(int32 Start, int32 Goal, const FVector& Target, TArray<FVector>& Route)
{
    Route.Reset();
    const auto& Roads = FNetwork::Get();
    const auto& Lanes = Roads.Lanes;
    if (Start == INDEX_NONE || Goal == INDEX_NONE) return false;
    struct FStep
    {
        int32 Id;
        double Cost;
        double Estimate;
        bool operator<(const FStep& Other) const { return Estimate < Other.Estimate; }
    };
    struct FVisit { double Cost; int32 Parent; };
    TMap<int32, FVisit> Visited;
    TArray<FStep> Open;
    Visited.Add(Start, FVisit{0., INDEX_NONE});
    Open.HeapPush(FStep{Start, 0., 0.});
    TArray<int32> Path;
    while (!Open.IsEmpty() && Visited.Num() < 256)
    {
        FStep Step;
        Open.HeapPop(Step, EAllowShrinking::No);
        if (Visited.FindChecked(Step.Id).Cost < Step.Cost) continue;
        if (Step.Id == Goal || Step.Id == (Goal ^ 1))
        {
            for (int32 I = Step.Id; I != INDEX_NONE; I = Visited.FindChecked(I).Parent) Path.Add(I);
            break;
        }
        const FLane& Lane = Lanes[Step.Id];
        for (int32 Id : Roads.Exits[Lane.To])
        {
            const FLane& Next = Lanes[Id];
            const double Dot = FVector::DotProduct(Lane.Forward, Next.Forward);
            if (Dot < -.52 || Next.To == Lane.From) continue;
            const double Cost = Step.Cost + Lane.Length + (1. - Dot) * 410.;
            if (const auto* Prev = Visited.Find(Id); Prev && Prev->Cost <= Cost) continue;
            Visited.Add(Id, FVisit{Cost, Step.Id});
            Open.HeapPush(FStep{Id, Cost, Cost + FVector::Dist2D(Next.Origin, Target)});
        }
    }
    if (Path.IsEmpty()) return false;
    Route.Add(PatrolPoint(Lanes[Start], 0.));
    for (int32 I = Path.Num() - 1; I > 0; --I)
    {
        const FLane& A = Lanes[Path[I]];
        const FLane& B = Lanes[Path[I - 1]];
        if (FVector::DotProduct(A.Forward, B.Forward) > .94)
        {
            Route.Add((PatrolPoint(A, A.Length) + PatrolPoint(B, 0.)) * .5);
            continue;
        }
        const double Span = A.CornerSpan(B);
        const FVector Begin = PatrolPoint(A, A.Length - Span);
        const FVector End = PatrolPoint(B, Span);
        const double Arm = FVector::Dist2D(Begin, End) * .38;
        const FVector P = Begin + A.Forward * Arm;
        const FVector Q = End - B.Forward * Arm;
        for (int32 K = 0; K <= 8; ++K)
        {
            const double T = K / 8., U = 1. - T;
            Route.Add(Begin * (U*U*U) + P * (3.*U*U*T) + Q * (3.*U*T*T) + End * (T*T*T));
        }
    }
    const FLane& Last = Lanes[Path[0]];
    const double EndDistance = FMath::Clamp(Last.Project(Target), 0., Last.Length);
    if (EndDistance > Last.Project(Route.Last()) + 1.)
        Route.Add(PatrolPoint(Last, EndDistance));
    return Route.Num() >= 2;
}

// Follow the actual vehicle pose after a turn or collision. Look farther ahead on straights.
FVector Follow(const TArray<FVector>& Route, FVector Position, double Speed, double& Limit)
{
    Position.Z = 0.;
    double Best = TNumericLimits<double>::Max();
    FVector Point = Position;
    int32 Next = 1;
    for (int32 I = 1; I < Route.Num(); ++I)
    {
        if (FVector::DistSquared(Route[I-1], Route[I]) < 1.) continue;
        const FVector P = FMath::ClosestPointOnSegment(Position, Route[I - 1], Route[I]);
        const double D = FVector::DistSquared(Position, P);
        if (D < Best) { Best = D; Point = P; Next = I; }
    }
    const FVector Tangent = (Route[Next] - Route[Next - 1]).GetSafeNormal2D();
    double Ahead = FMath::Clamp(305. + Speed * .37, 335., 1040.);
    const FVector Nearest = Point;
    double Distance = 0.;
    for (int32 I = Next; I < Route.Num() && Distance < 5500.; ++I)
    {
        const FVector Segment = Route[I] - Point;
        const double Length = Segment.Size();
        if (Length < 1.) continue;
        if (FVector::DotProduct(Segment / Length, Tangent) < .85)
        {
            Limit = FMath::Min(Limit, FMath::Sqrt(410.*410. + 1050.*FMath::Max(0., Distance - 420.)));
            if (Distance < 800.) Ahead = FMath::Min(Ahead, 355.);
            break;
        }
        Distance += Length;
        Point = Route[I];
    }
    Point = Nearest;
    for (int32 I = Next; I < Route.Num(); ++I)
    {
        const double Length = FVector::Dist(Point, Route[I]);
        if (Length >= Ahead) return FMath::Lerp(Point, Route[I], Ahead / Length);
        Ahead -= Length;
        Point = Route[I];
    }
    return Route.Last();
}

bool SpawnTransform(ASDBPlayerController& PC, bool bBackup, FTransform& Out, const FVector& Target, bool bRival = false,
                    FVector PreferredSide = FVector::ZeroVector)
{
    UWorld& World = *PC.GetWorld();
    const FVector Player = PC.GetPawn()->GetActorLocation();
    const FSDBGameplayView SpawnView(PC);
    FVector Eye;
    FRotator View;
    PC.GetPlayerViewPoint(Eye, View);
    const FVector Forward = View.Vector().GetSafeNormal2D();
    const int32 Goal = NearestLane(Target, FVector::ZeroVector, 4500.);
    const auto& Lanes = FNetwork::Get().Lanes;
    struct FCandidate { int32 Id; double Score; };
    TArray<FCandidate> Options;
    const double MaxDistance = bRival ? 10000. : 16000.;
    FNetwork::Get().VisitOrigins(Player, MaxDistance + FNetwork::Get().MaxMidpointReach, [&](int32 I)
    {
        const auto& Lane = Lanes[I];
        const double Mid = Lane.Length * .5;
        const FVector P = PatrolPoint(Lane, Mid);
        const FVector Delta = Target - P;
        const double Distance = FVector::Dist2D(Player, P);
        if (Distance < (bRival ? 3200. : 6600.) || Distance > MaxDistance || Lane.bDeadEnd ||
            (Lane.Approach != INDEX_NONE && Mid + Lane.ToJunction < 1350.) ||
            (Lanes[I ^ 1].Approach != INDEX_NONE && Mid + Lanes[I ^ 1].ToJunction < 1250.)) return;
        const double Alignment = FVector::DotProduct(Delta.GetSafeNormal2D(), Lane.Forward);
        if (Alignment < .25) return;
        const double InView = FVector::DotProduct((P - Eye).GetSafeNormal2D(), Forward);
        const double Score = FMath::Abs(Distance - (bRival ? 4700. : (bBackup ? 10200. : 8200.))) +
            (1. - Alignment) * 3000. + FMath::Max(0., InView) * 8500. +
            FVector::DotProduct(Delta.GetSafeNormal2D(), PreferredSide) * 3800.;
        Options.Add({I, Score});
    });
    Options.Sort([](const FCandidate& A, const FCandidate& B)
    {
        return A.Score == B.Score ? A.Id < B.Id : A.Score < B.Score;
    });
    const FCollisionObjectQueryParams Ground(ECC_WorldStatic);
    TOptional<FTransform> Fallback;
    int32 Trials = 0;
    for (const auto& Option : Options)
    {
        const auto& Lane = Lanes[Option.Id];
        const FVector P = PatrolPoint(Lane, Lane.Length * .5);
        double Z = 0.;
        bool bLoaded = true;
        for (double Along : {0., -165., 165.})
        {
            const FVector Test = P + Lane.Forward * Along;
            FHitResult Hit;
            if (!World.LineTraceSingleByObjectType(Hit, Test + FVector(0,0,48), Test - FVector(0,0,10), Ground) ||
                Hit.ImpactNormal.Z < .8 || (Along != 0. && FMath::Abs(Hit.ImpactPoint.Z - Z) > 18.))
            {
                bLoaded = false;
                break;
            }
            if (Along == 0.) Z = Hit.ImpactPoint.Z;
        }
        const FRotator Facing = Lane.Forward.Rotation();
        // Covers the whole sedan, roof lights and driver's initial placement.
        // Both the routed and the fallback spawn must pass this check.
        const FVector Center = P + FVector(0,0,Z + 100.);
        // Reserve a free approach, including room to start rolling. Never displace traffic.
        if (!bLoaded || !SpawnView.IsOutside(Center, 430.f) ||
            !SpawnView.IsOutside(Center + Lane.Forward * 900., 430.f) ||
            World.OverlapBlockingTestByChannel(Center + Lane.Forward * 250., Facing.Quaternion(),
            ECC_Vehicle, FCollisionShape::MakeBox(FVector(795, 145, 84)))) continue;
        Out = FTransform(Facing, P + FVector(0,0,Z + 36.));
        TArray<FVector> Trial;
        if (Goal == INDEX_NONE || RouteTo(Option.Id, Goal, Target, Trial)) return true;
        // Unreachable road projection (e.g. a disconnected lot). Local steering
        // still works, but only start from a fully streamed and clear road.
        if (!Fallback.IsSet()) Fallback = Out;
        if (++Trials >= 8) break;
    }
    if (!Fallback.IsSet()) return false;
    Out = Fallback.GetValue();
    return true;
}

// A road route only gets us to the edge of a lot. Probe the actual surface
// and body clearance for the last stretch, including when both cars leave the road.
FVector LocalAim(UWorld& World, const FVector& Position, const FVector& Desired, double Range,
    const FCollisionQueryParams& Query, float& TurnSide, double& SpeedLimit)
{
    const FVector Start = Position + FVector(0,0,100);
    const FCollisionObjectQueryParams Ground(ECC_WorldStatic);
    const FCollisionShape Body = FCollisionShape::MakeBox(FVector(70,108,57));
    const double Look = FMath::Clamp(Range - 440., 440., 1550.);
    FVector Best = Desired;
    double BestScore = -1.;
    float Side = 0.f;
    for (float Yaw : {0.f, 28.f, -28.f, 55.f, -55.f, 82.f, -82.f})
    {
        const FVector Dir = Desired.RotateAngleAxis(Yaw, FVector::UpVector);
        FHitResult Hit;
        const bool bHit = World.SweepSingleByChannel(Hit, Start, Start + Dir * Look,
            Dir.Rotation().Quaternion(), ECC_Vehicle, Body, Query);
        const double Free = bHit ? Hit.Distance : Look;
        if (Free < 400.) continue;
        const FVector Sample = Position + Dir * FMath::Min(Free, 600.);
        FHitResult Floor;
        if (!World.LineTraceSingleByObjectType(Floor, Sample + FVector(0,0,100), Sample - FVector(0,0,150),
            Ground, Query) || Floor.ImpactNormal.Z < .75) continue;
        const double Score = Free - FMath::Abs(Yaw) * 4. + (Yaw * TurnSide > 0 ? 100. : 0.);
        if (Score > BestScore)
        {
            BestScore = Score;
            Best = Dir;
            Side = FMath::Sign(Yaw);
        }
        if (!bHit && Yaw == 0.f) break;
    }
    TurnSide = Side;
    SpeedLimit = FMath::Min(SpeedLimit, BestScore < 0. ? 0. : (Side == 0.f ? 1250. : 540.));
    return Best;
}

constexpr int32 SirenRate = 24000;

void QueueSiren(USoundWaveProcedural& Wave)
{
    // Two-second sweep with an integral number of cycles, seamless at the wrap.
    static const TArray<int16> Samples = []()
    {
        TArray<int16> PCM;
        PCM.SetNumUninitialized(SirenRate * 2);
        for (int32 I = 0; I < PCM.Num(); ++I)
        {
            const double T = double(I) / SirenRate;
            const double Phase = 2. * UE_DOUBLE_PI * 810. * T - 460. * FMath::Sin(UE_DOUBLE_PI * T);
            PCM[I] = int16(9800. * FMath::Sin(Phase) + 1700. * FMath::Sin(Phase * 2.));
        }
        return PCM;
    }();
    Wave.QueueAudio(reinterpret_cast<const uint8*>(Samples.GetData()), Samples.Num() * sizeof(int16));
}

UAudioComponent* StartSiren(ASDBDrivableVehicle& Car, bool bBackup)
{
    if (!Car.GetWorld()->AllowAudioPlayback()) return nullptr;
    auto* Audio = NewObject<UAudioComponent>(&Car, NAME_None, RF_Transient);
    auto* Wave = NewObject<USoundWaveProcedural>(Audio);
    Wave->SetSampleRate(SirenRate);
    Wave->NumChannels = 1;
    Wave->Duration = INDEFINITELY_LOOPING_DURATION;
    QueueSiren(*Wave);
    Audio->SetAutoActivate(false);
    Audio->bStopWhenOwnerDestroyed = true;
    Audio->bAutoDestroy = true;
    Audio->SetupAttachment(Car.GetMesh());
    Audio->SetRelativeLocation(FVector(0, 0, 150));
    Audio->SetSound(Wave);
    Audio->SetPitchMultiplier(bBackup ? 1.06f : 1.f);
    Audio->bOverrideAttenuation = true;
    FSoundAttenuationSettings Attenuation;
    Attenuation.bSpatialize = true;
    Attenuation.bAttenuate = true;
    Attenuation.AttenuationShapeExtents = FVector(600, 0, 0);
    Attenuation.FalloffDistance = 16000.f;
    Audio->SetAttenuationOverrides(Attenuation);
    Audio->RegisterComponent();
    Audio->FadeIn(1.2f, .34f);
    return Audio;
}

UStaticMeshComponent* Beacon(ASDBDrivableVehicle& Car, double Side, const FLinearColor& Color)
{
    auto* Sphere = Cast<UStaticMesh>(Lens.ResolveObject());
    auto* Material = Cast<UMaterialInterface>(Lamp.ResolveObject());
    if (!Sphere || !Material) return nullptr;
    auto* Light = NewObject<UStaticMeshComponent>(&Car, NAME_None, RF_Transient);
    Light->SetupAttachment(Car.GetMesh());
    Light->SetMobility(EComponentMobility::Movable);
    Light->SetStaticMesh(Sphere);
    Light->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Light->SetGenerateOverlapEvents(false);
    Light->SetCanEverAffectNavigation(false);
    Light->SetCastShadow(false);
    Light->SetRelativeLocation(FVector(-12, Side * 34., 157));
    Light->SetRelativeScale3D(FVector(.20, .58, .095));
    Light->RegisterComponent();
    if (auto* MID = Light->CreateDynamicMaterialInstance(0, Material))
        MID->SetVectorParameterValue(TEXT("LightColor"), Color);
    return Light;
}
}

TSharedPtr<FStreamableHandle> FSDBPolicePatrol::RequestAssets()
{
    const TArray<FSoftObjectPath> Assets{HanbitPatrol::Sedan, HanbitPatrol::Lens, HanbitPatrol::Lamp};
    return UAssetManager::GetStreamableManager().RequestAsyncLoad(Assets);
}

FSDBPolicePatrol::EDispatch FSDBPolicePatrol::PrepareDispatch(ASDBPlayerController& PC, int32 Unit, const FVector& FirstApproach)
{
    APawn& Player = *PC.GetPawn();
    UClass* SedanClass = Cast<UClass>(HanbitPatrol::Sedan.ResolveObject());
    if (!SedanClass || !SedanClass->IsChildOf(ASDBDrivableVehicle::StaticClass())) return EDispatch::Failed;
    FTransform Transform;
    const bool bBackup = Unit > 0;
    // Prefer cross streets for the second unit and the escape direction for the third.
    FVector Side = FVector::CrossProduct(FVector::UpVector, FirstApproach);
    if (Unit == 2)
    {
        const FVector Motion = PC.Wanted->Pursuit.ObservedVelocity;
        Side = Motion.SizeSquared2D() > FMath::Square(450.) ? Motion.GetSafeNormal2D() : -Side;
    }
    // Recheck the live camera, road occupancy and pursuit direction at commit.
    if (!HanbitPatrol::SpawnTransform(PC, bBackup, Transform, PC.Wanted->GetLastKnownPosition(), false, Side))
        return EDispatch::Failed;
    const bool bPair = PC.Wanted->Level != ESDBWantedLevel::Arrest;
    const auto Start = [&Transform](bool bRight)
    {
        return FTransform(Transform.GetRotation(), Transform.TransformPosition(FVector(0, bRight ? 210 : -210, 80)));
    };
    // One expensive actor construction per dispatch tick. No hidden vehicle
    // occupies the road and staged pawns cannot be hit or counted as a patrol.
    if (Driver.IsStale() || Passenger.IsStale()) return EDispatch::Failed;
    if (!Driver.IsValid() || (bPair && !Passenger.IsValid()))
    {
        const bool bRight = Driver.IsValid();
        auto& Member = bRight ? Passenger : Driver;
        Member = USDBEnemyComponent::SpawnOfficer(Player, Start(bRight), *PC.Weapons, PC.Wanted->Level, true);
        if (!Member.IsValid()) return EDispatch::Failed;
        auto* Body = CastChecked<APawn>(Member->GetOwner());
        const auto* Sedan = SedanClass->GetDefaultObject<ASDBDrivableVehicle>();
        auto* Idle = bRight ? Sedan->PassengerIdleAnimation.Get() : Sedan->DriveAnimation.Get();
        if (!(bRight ? Right : Left).Rider.PrepareSeated(*Body, Idle)) return EDispatch::Failed;
        Body->Tags.Remove(TEXT("SDB.Police"));
        Body->SetActorHiddenInGame(true);
        Body->SetActorEnableCollision(false);
        return EDispatch::Preparing;
    }
    FActorSpawnParameters Params;
    Params.ObjectFlags |= RF_Transient;
    Params.OverrideLevel = PC.GetWorld()->PersistentLevel;
    Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::DontSpawnIfColliding;
    // Damage components choose their query meshes in BeginPlay.
    Params.CustomPreSpawnInitialization = [](AActor* Vehicle)
    {
        Vehicle->Tags.AddUnique(TEXT("SDB.Police.Patrol"));
    };
    Car = PC.GetWorld()->SpawnActor<ASDBDrivableVehicle>(SedanClass, Transform, Params);
    if (!Car.IsValid()) return EDispatch::Failed;
    // StartSeated snaps directly to the final seat. Don't teleport to a
    // temporary door position or re-enable the standing capsule in between.
    const auto Activate = [](USDBEnemyComponent& Member)
    {
        auto* Body = CastChecked<APawn>(Member.GetOwner());
        Body->SetActorHiddenInGame(false);
        Body->Tags.AddUnique(TEXT("SDB.Police"));
        return Body;
    };
    APawn* Pawn = Activate(*Driver);
    if (!Pawn || !FSDBVehicleRider::CanPlaySeatClips(*Pawn, Car->EnterAnimation, Car->DriveAnimation, Car->ExitAnimation) ||
        !Left.Rider.StartSeated(*Pawn, *Car->GetMesh(), Car->DriverAnimationOrigin, *Car->DriveAnimation))
        return EDispatch::Failed;
    Driver->SetVehicleMode(true);
    Left.State = FSDBNPCSeat::EState::Seated;
    Garage = Transform.GetLocation();
    if (bPair)
    {
        Activate(*Passenger);
        if (!SeatPassenger()) return EDispatch::Failed;
    }
    Red = HanbitPatrol::Beacon(*Car, -1., FLinearColor(20000, 45, 24));
    Blue = HanbitPatrol::Beacon(*Car, 1., FLinearColor(25, 500, 27000));
    if (Red.IsValid()) Red->SetVisibility(false);
    // The first section is already clear. Enter the simulation at road speed,
    // then leave all acceleration, steering and braking to the pursuit controller.
    Car->Drive(.25f, 0.f, 0.f, false);
    Car->GetMesh()->SetPhysicsLinearVelocity(Car->GetActorForwardVector() * 1080.);
    Siren = HanbitPatrol::StartSiren(*Car, bBackup);
    return EDispatch::Ready;
}

bool FSDBPolicePatrol::SpawnRival(ASDBPlayerController& PC, UClass* SedanClass)
{
    FTransform Pose;
    if (!SedanClass || !HanbitPatrol::SpawnTransform(PC, false, Pose, PC.GetPawn()->GetActorLocation(), true)) return false;
    FActorSpawnParameters Params;
    Params.ObjectFlags |= RF_Transient;
    Params.OverrideLevel = PC.GetWorld()->PersistentLevel;
    Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::DontSpawnIfColliding;
    Car = PC.GetWorld()->SpawnActor<ASDBDrivableVehicle>(SedanClass, Pose, Params);
    if (!Car.IsValid()) return false;
    const FTransform Start(Pose.GetRotation(), Pose.TransformPosition(FVector(0,-210,80)));
    Driver = USDBEnemyComponent::SpawnRival(*PC.GetPawn(), Start, *PC.Weapons, true);
    APawn* Pawn = Driver.IsValid() ? Cast<APawn>(Driver->GetOwner()) : nullptr;
    if (!Pawn || !Car->DriveAnimation || !Left.Rider.StartSeated(*Pawn, *Car->GetMesh(), Car->DriverAnimationOrigin, *Car->DriveAnimation))
    {
        Retire();
        return false;
    }
    Car->Drive(.35f, 0.f, 0.f, false);
    Car->GetMesh()->SetPhysicsLinearVelocity(Car->GetActorForwardVector() * 800.);
    return true;
}

void FSDBPolicePatrol::FollowRivalTarget(const FVector& Destination, double Now, double SpeedLimit)
{
    if (Car.IsValid()) Drive(Destination, Now, SpeedLimit, 670.);
}

void FSDBPolicePatrol::Drive(const FVector& Destination, double Now, double SpeedLimit, double Gap)
{
    RoadDriver.Drive(*Car, Destination, Now, SpeedLimit, Gap, Left.Rider.Pawn.Get(), Right.Rider.Pawn.Get());
}

void FSDBRoadDriver::Drive(ASDBDrivableVehicle& Vehicle, const FVector& Destination, double Now,
                           double SpeedLimit, double Gap, AActor* Left, AActor* Right)
{
    auto* Car = &Vehicle;
    const FVector Position = Car->GetActorLocation();
    const FVector Heading = Car->GetActorForwardVector().GetSafeNormal2D();
    const double Speed = Car->GetVelocity().Size2D();
    const double Distance = FVector::Dist2D(Position, Destination);
    FCollisionQueryParams Query(SCENE_QUERY_STAT(SDBPatrolBrake), false, Car);
    Query.AddIgnoredActor(Left);
    Query.AddIgnoredActor(Right);
    if (Now >= NextRoute)
    {
        NextRoute = Now + (Distance > 7500. && Car->ActorHasTag(TEXT("SDB.Police.Patrol")) ? .5 : .32);
        const int32 StartLane = HanbitPatrol::NearestLane(Position, Heading);
        const int32 GoalLane = HanbitPatrol::NearestLane(Destination, FVector::ZeroVector, 4500.);
        HanbitPatrol::RouteTo(StartLane, GoalLane, Destination, Route);
        if (!Route.IsEmpty())
        {
            const double Remaining = FVector::Dist2D(Position, Route.Last());
            const double OffRoad = FVector::Dist2D(Route.Last(), Destination);
            if (OffRoad > 620. && (Remaining < 2100. || Distance < OffRoad + 900.)) Route.Reset();
        }
    }
    const bool bLocal = Route.Num() < 2 || Now < BlockedUntil;
    const FVector Goal = bLocal ? Destination : HanbitPatrol::Follow(Route, Position, Speed, SpeedLimit);
    FVector Aim = (Goal - Position).GetSafeNormal2D();
    if (bLocal && Distance > Gap)
    {
        Aim = HanbitPatrol::LocalAim(*Car->GetWorld(), Position, Aim, Distance, Query, TurnSide, SpeedLimit);
    }
    const double Angle = FMath::Atan2(FVector::CrossProduct(Heading, Aim).Z, FVector::DotProduct(Heading, Aim));
    if (FMath::Abs(Angle) > .6) SpeedLimit = FMath::Min(SpeedLimit, 370.);
    const float Steer = float(FMath::Clamp(Angle * 1.9, -1., 1.));
    SpeedLimit = FMath::Min(SpeedLimit, FMath::Sqrt(FMath::Max(0., Distance - Gap) * 1120.));

    // Probe the body corridor, including civilian vehicles and pedestrians. Never ram the target.
    const FVector Start = Position + FVector(0, 0, 98);
    const double Look = FMath::Clamp(660. + Speed * .25 + Speed * Speed / 1050., 800., 5800.);
    FHitResult Hit;
    if (Car->GetWorld()->SweepSingleByChannel(Hit, Start, Start + Heading * Look,
        Heading.Rotation().Quaternion(), ECC_Vehicle, FCollisionShape::MakeBox(FVector(55, 101, 59)), Query))
    {
        const auto* Leader = Cast<ASDBDrivableVehicle>(Hit.GetActor());
        const double Ahead = Leader ? FMath::Max(0., FVector::DotProduct(Heading, Leader->GetVelocity())) : 0.;
        const double Space = Hit.Distance - (Leader ? 420. : 505.) - Speed * .18;
        SpeedLimit = FMath::Min(SpeedLimit, FMath::Sqrt(FMath::Max(0., Ahead*Ahead + Space*970.)));
        if (!Leader && Hit.GetComponent() && Hit.GetComponent()->GetCollisionObjectType() == ECC_WorldStatic &&
            Stopped > 1.5f && Distance > Gap + 450. && Now >= NextReverse)
        {
            ReverseUntil = Now + 1.;
            NextReverse = Now + 5.;
            BlockedUntil = Now + 4.;
        }
    }
    if (Now < ReverseUntil && Distance > Gap + 450.)
    {
        if (!Car->GetWorld()->OverlapBlockingTestByChannel(Start - Heading * 350., Heading.Rotation().Quaternion(),
            ECC_Vehicle, FCollisionShape::MakeBox(FVector(310,155,70)), Query))
        {
            Car->Drive(0.f, Speed < 180. ? .38f : 0.f, -Steer, false);
            return;
        }
        ReverseUntil = 0.;
    }
    if (SpeedLimit < 10. && Speed < 40.) { Car->Park(); return; }
    const double Error = SpeedLimit - Speed;
    const float Brake = float(FMath::Clamp(-Error / 270., 0., 1.));
    // A small simultaneous throttle selects service braking instead of reverse on SDB cars.
    Car->Drive(Brake > 0.f ? .001f : float(FMath::Clamp(Error / 550. + .09, 0., .95)), Brake, Steer, false);
}

bool FSDBPolicePatrol::SeatPassenger()
{
    if (!Car->PassengerIdleAnimation || !Car->PassengerEnterAnimation || !Car->PassengerExitAnimation) return false;
    auto& Pawn = *CastChecked<APawn>(Passenger->GetOwner());
    if (!Right.Rider.StartSeated(Pawn,*Car->GetMesh(),Car->PassengerAnimationOrigin,*Car->PassengerIdleAnimation))
        return false;
    Passenger->SetVehicleMode(true);
    Right.State = FSDBNPCSeat::EState::Seated;
    return true;
}

bool FSDBNPCSeat::Step(ASDBPlayerController& PC, ASDBDrivableVehicle& Car, USDBEnemyComponent& NPC,
                       bool Passenger, bool Board, double Now, const FVector* Via)
{
    auto& Pawn = *CastChecked<APawn>(NPC.GetOwner());
    auto* Enter = Passenger ? Car.PassengerEnterAnimation.Get() : Car.EnterAnimation.Get();
    auto* Idle = Passenger ? Car.PassengerIdleAnimation.Get() : Car.DriveAnimation.Get();
    auto* Exit = Passenger ? Car.PassengerExitAnimation.Get() : Car.ExitAnimation.Get();
    const auto& Origin = Passenger ? Car.PassengerAnimationOrigin : Car.DriverAnimationOrigin;
    const auto& Door = Passenger ? Car.PassengerDoor : Car.DriverDoor;
    if (Busy() && Rider.IsAnimating(Now)) return true;
    if (State==EState::Entering)
    {
        Rider.Play(*Idle,true,Now);
        State = EState::Seated;
        Deadline = 0.;
    }
    if (State==EState::Foot && !Board) { Deadline=0.; return true; }
    if (State==EState::Seated && Board) return true;
    if (!Car.BrakeForExit(true)) return true;
    if (Deadline==0.) Deadline = Now+12.;
    const auto* Capsule = Pawn.FindComponentByClass<UCapsuleComponent>();
    FVector Floor;
    if (!Capsule || !Enter || !Idle || !Exit ||
        !USDBVehicleDriverComponent::FindDoorFloor(Car,*Capsule,Door,Floor))
    {
        if (State==EState::Exiting)
        {
            Rider.Play(*Idle,true,Now);
            State=EState::Seated;
        }
        return Now < Deadline;
    }
    if (State==EState::Exiting)
    {
        Rider.WalkOut(FTransform(Car.GetActorRotation(),Floor), PC.WeaponOverlayClass,
                      NPC.IsPoliceOfficer() && NPC.IsArmedEnemy());
        State=EState::Foot;
        NPC.SetVehicleMode(false);
        Deadline=0.;
    }
    else if (State==EState::Seated)
    {
        Rider.Play(*Exit,false,Now);
        State=EState::Exiting;
    }
    else
    {
        if (Now>=Deadline) return false;
        if (Via || FVector::Dist2D(Pawn.GetActorLocation(),Floor)>118.)
        {
            NPC.CommandWalk(Via ? *Via : Floor);
            return true;
        }
        if (!FSDBVehicleRider::FindBoardingCapsule(Pawn)) return true;
        NPC.SetVehicleMode(true);
        if (!Rider.Board(Pawn,*Car.GetMesh(),Origin,*Enter))
        {
            NPC.SetVehicleMode(false);
            return false;
        }
        State=EState::Entering;
    }
    return true;
}

static bool CrewAlive(const TWeakObjectPtr<USDBEnemyComponent>& Member)
{
    return Member.IsValid() && Member->GetEnemyState()!=ESDBEnemyState::Defeated;
}

void FSDBPolicePatrol::Update(ASDBPlayerController& PC, FSDBPursuit& Case, double Now, float DeltaTime, int32 Unit)
{
    if (!Car.IsValid() || bCarTaken) return;
    using ESeat = FSDBNPCSeat::EState;
    const auto Reacting = [](const FSDBNPCSeat& Seat)
    {
        const auto* Health = Seat.Rider.IsValid() ? Seat.Rider.Pawn->FindComponentByClass<USDBHealthComponent>() : nullptr;
        return Health && Health->IsSeatReactionPlaying();
    };
    if (Reacting(Left) || Reacting(Right))
    {
        if (!CrewAlive(Driver)) { Car->Park(); StopSiren(); }
        return;
    }
    const auto Drop = [&](TWeakObjectPtr<USDBEnemyComponent>& Member, FSDBNPCSeat& Seat)
    {
        if (CrewAlive(Member)) return;
        if (Seat.Rider.IsValid())
        {
            APawn* Body = Seat.Rider.Pawn.Get();
            Seat.Rider.Restore(Body->GetActorTransform());
            Body->SetActorEnableCollision(false);
            if (auto* Health = Body->FindComponentByClass<USDBHealthComponent>()) Health->ReleaseSeatBody();
        }
        Member.Reset();
        Seat = FSDBNPCSeat();
    };
    Drop(Driver,Left);
    Drop(Passenger,Right);
    if (!Driver.IsValid() && Passenger.IsValid())
    {
        if (!Right.Step(PC,*Car,*Passenger,true,false,Now) || Right.State!=ESeat::Foot) return;
        Driver = Passenger;
        Passenger.Reset();
        HoldUntil = 0.;
    }
    if (!Driver.IsValid()) { Car->Park(); StopSiren(); return; }
    if (!bStandingDown && !bGang)
    {
        const bool Flash = FMath::Fmod(Now,.5)<.25;
        if (Red.IsValid()) Red->SetVisibility(Flash);
        if (Blue.IsValid()) Blue->SetVisibility(!Flash);
        if (Siren.IsValid())
            if (auto* Wave=Cast<USoundWaveProcedural>(Siren->GetSound()))
                if (Wave->GetAvailableAudioByteCount()<HanbitPatrol::SirenRate) HanbitPatrol::QueueSiren(*Wave);
    }
    const FVector Position = Car->GetActorLocation();
    if (!bGang)
    {
        // Use the traffic car's cosmetic throttle. Chaos and obstacle checks
        // keep their normal cadence, including during high-speed approaches.
        const double D2 = FVector::DistSquared2D(Position, PC.GetPawn()->GetActorLocation());
        Car->SetTrafficInterval(D2 > FMath::Square(8000.) ? 1.f/15.f : D2 > FMath::Square(4000.) ? 1.f/30.f : 0.f);
    }
    RoadDriver.Stopped = Car->IsStopped() ? RoadDriver.Stopped + DeltaTime : 0.f;
    bOutOfService = Car->IsDriveDisabled() || Car->GetActorUpVector().Z < .5;
    const bool Returning = bStandingDown || bReturningHome;
    // Foot AI has a movement override while searching or walking back to a door.
    // Keep looking even during those commands, without sharing unseen movement.
    if (!Returning && !bGang)
    {
        for (auto Officer : {Driver, Passenger})
        {
            if (Officer.IsValid() && Officer->HasWalkCommand() && !Officer->GetOwner()->GetAttachParentActor() &&
                FVector::DistSquared(Officer->GetOwner()->GetActorLocation(),PC.GetPawn()->GetActorLocation())<FMath::Square(4200.) &&
                Officer->CanSee(*PC.GetPawn()))
            {
                PC.Wanted->Sighted(*PC.GetPawn());
                break;
            }
        }
    }
    if (!Returning && Left.State==ESeat::Seated)
    {
        APawn& Player = *PC.GetPawn();
        FCollisionQueryParams Query(SCENE_QUERY_STAT(SDBPatrolSight),false,Car.Get());
        Query.AddIgnoredActor(Left.Rider.Pawn.Get());
        Query.AddIgnoredActor(Right.Rider.Pawn.Get());
        Query.AddIgnoredActor(&Player);
        if (Player.GetAttachParentActor()) Query.AddIgnoredActor(Player.GetAttachParentActor());
        const FVector Target = Player.GetActorLocation();
        if (FVector::DistSquared(Position,Target)<FMath::Square(15500.) &&
            !PC.GetWorld()->LineTraceTestByChannel(Position+FVector(0,0,128),Target+FVector(0,0,40),ECC_Visibility,Query))
        {
            if (bGang) Case.See(Target,Player.GetAttachParentActor()!=nullptr,Now);
            else PC.Wanted->Sighted(Player);
        }
        if (FVector::Dist2D(Position,Case.Lead)<1550.) Case.Arrive(Now);
    }
    const bool Searching = !Returning && Case.IsSearching();
    const double SearchTime = Now-Case.SearchStarted;
    // Reach the search area before dismounting. Time spent walking to the
    // vehicle or waiting for a passenger must not trigger an immediate exit.
    // Losing sight during a peek must not abort cover or recall the crew.
    const bool LocalSearch = !bGang && Searching && !bWantCar && SearchTime < 12.;
    const bool FootSweep = LocalSearch || (Searching && SearchTime>12. && SearchTime<28. &&
        (!bWantCar || (Left.State==ESeat::Seated && FVector::Dist2D(Position,Case.Lead)<2200.)));
    FVector Goal = Returning ? Garage : Case.SearchPoint(Now, Unit, true, bGang ? 2 : 3);
    if (!Returning && !bGang && !Searching) Goal = Case.Intercept(Position, Unit);
    if (Searching && !FootSweep)
    {
        // Sector changes every eight seconds. The road graph is immutable.
        if (!SearchRoad || !Goal.Equals(LastSearchPoint, 1.))
        {
            LastSearchPoint = Goal;
            SearchRoad = Goal;
            const int32 LaneId = HanbitPatrol::NearestLane(Goal,FVector::ZeroVector,9500.);
            if (LaneId!=INDEX_NONE)
            {
                const auto& Lane = HanbitRoad::FNetwork::Get().Lanes[LaneId];
                SearchRoad = HanbitPatrol::PatrolPoint(Lane,FMath::Clamp(Lane.Project(Goal),0.,Lane.Length));
            }
        }
        Goal = *SearchRoad;
    }
    const double Distance = FVector::Dist2D(Position,Goal);
    const double FootDistance = FVector::Dist2D(Driver->GetOwner()->GetActorLocation(),Goal);
    if (Now>=HoldUntil && !Left.Busy() && !Right.Busy())
    {
        const bool Old = bWantCar;
        if (Returning) bWantCar = bStandingDown || Distance>600.;
        else if (FootSweep) bWantCar = false;
        else if (Searching || Case.bVehicle || Case.Phase==FSDBPursuit::EPhase::Dispatch) bWantCar = true;
        else if (Distance < (!bGang && PC.Wanted->Level == ESDBWantedLevel::Lethal ? 1850. + 300.*Unit : 1500.))
            bWantCar = false;
        else if (FootDistance>4000. && FootDistance>FVector::Dist2D(Driver->GetOwner()->GetActorLocation(),Position)*.6)
            bWantCar = true;
        if (Old!=bWantCar) HoldUntil=Now+3.;
    }
    if (bOutOfService || Now<RetryAt) bWantCar=false;
    if (!bWantCar && !bOutOfService && Left.State==ESeat::Seated && !Right.Busy() &&
        Left.Deadline>0. && Now>=Left.Deadline)
    {
        // A blocked door never detaches a rider through a wall. Move to a new stopping point.
        Left.Deadline=0.;
        RetryAt=0.;
        bWantCar=true;
        HoldUntil=Now+3.;
        ReturnGoal=Position+Car->GetActorForwardVector()*900.;
        RoadDriver.NextRoute=0.;
    }
    auto Step = [&](USDBEnemyComponent& NPC, FSDBNPCSeat& Seat, bool IsPassenger)
    {
        const FVector Here = NPC.GetOwner()->GetActorLocation();
        const FVector* Via = Entrance.IsSet() && FVector::Dist2D(Here,*Entrance)>150. &&
            FVector::DotProduct((Here-*Entrance).GetSafeNormal2D(),(Position-*Entrance).GetSafeNormal2D())<-.3
            ? &Entrance.GetValue() : nullptr;
        if (!Seat.Step(PC,*Car,NPC,IsPassenger,bWantCar,Now,Via))
        {
            Seat.Deadline = 0.;
            if (!IsPassenger && Seat.State==ESeat::Foot) { RetryAt=Now+5.; bWantCar=false; }
            return false;
        }
        if (Seat.State==ESeat::Foot && !bWantCar)
        {
            if (Returning) NPC.CommandWalk(bGang && Entrance ? *Entrance : Position);
            else if (Searching && !LocalSearch) NPC.CommandWalk(bGang ? Case.SearchPoint(Now, Unit + int32(IsPassenger), false)
                : Case.SearchPoint(Now, Unit * 2 + int32(IsPassenger), false, 6));
            else NPC.ReleaseWalk();
        }
        return true;
    };
    const bool Boarding=Left.State==ESeat::Entering || Right.State==ESeat::Entering;
    const auto Previous = Left.State;
    Step(*Driver,Left,false);
    // Stagger the two clip changes and GASP/weapon restores. Never delay
    // a passenger already in the middle of a door animation.
    const bool DriverExiting = !bGang && Previous == ESeat::Seated && Left.State == ESeat::Exiting;
    if (Passenger.IsValid() && !(DriverExiting && Right.State == ESeat::Seated) &&
        !(bWantCar && Right.State==ESeat::Foot && WaitUntil>0. && Now>=WaitUntil))
        Step(*Passenger,Right,true);
    if (Boarding && !Left.Busy() && !Right.Busy() && bWantCar)
        HoldUntil=FMath::Max(HoldUntil,Now+3.);
    if (!bWantCar || Left.State!=ESeat::Seated || Right.Busy())
    {
        Car->BrakeForExit(true);
        if (Left.State==ESeat::Foot) StopSiren();
        WaitUntil=0.;
        return;
    }
    if (Passenger.IsValid() && Right.State==ESeat::Foot)
    {
        if (!WaitUntil) WaitUntil=Now+5.;
        if (Now<WaitUntil) { Car->Park(); return; }
        if (Returning) Passenger->CommandWalk(Passenger->GetOwner()->GetActorLocation());
        else Passenger->ReleaseWalk();
    }
    if (!Returning && !ReturnGoal.IsNearlyZero())
    {
        if (Now<HoldUntil) { Drive(ReturnGoal,Now,320.,120.); return; }
        ReturnGoal=FVector::ZeroVector;
    }
    if (Returning && bStandingDown)
    {
        if (ReturnGoal.IsNearlyZero() || FVector::Dist2D(Position,ReturnGoal)<1100.)
            ReturnGoal=Position+Car->GetActorForwardVector()*9500.;
        Goal=ReturnGoal;
    }
    const double Limit = Returning || Searching ? 680. : bGang ? 1950. :
        PC.Wanted->Level==ESDBWantedLevel::Arrest ? 2180. : PC.Wanted->Level==ESDBWantedLevel::Subdue ? 2640. : 3050.;
    if (Searching && Siren.IsValid()) StopSiren();
    if (!Returning && !bGang && !Siren.IsValid() && !Searching)
        Siren=HanbitPatrol::StartSiren(*Car,Unit!=0);
    const double Gap = Returning || Searching ? 365. : !Case.bVehicle ? 950. : bGang ? 760. : 590. + 200.*Unit;
    Drive(Goal,Now,Limit,Gap);
}

void FSDBPolicePatrol::StopSiren()
{
    if (Siren.IsValid()) Siren->FadeOut(.65f, 0.f);
    Siren.Reset();
}

void FSDBPolicePatrol::ReleaseCar()
{
    check(OnFoot() && Car.IsValid());
    bCarTaken = true;
    StopSiren();
    if (Red.IsValid()) Red->SetVisibility(false);
    if (Blue.IsValid()) Blue->SetVisibility(false);
    Car->SetTrafficInterval(0.f);
    Car->Tags.Remove(TEXT("SDB.Police.Patrol"));
    Car->Tags.Remove(TEXT("SDB.Police.StandDown"));
    Car->Tags.AddUnique(TEXT("SDB.Hanbit.Claimed"));
    if (Driver.IsValid()) Driver->ReleaseWalk();
    if (Passenger.IsValid()) Passenger->ReleaseWalk();
}

void FSDBPolicePatrol::StandDown()
{
    if (bStandingDown) return;
    bStandingDown = true;
    if (bCarTaken) return;
    HiddenSince = -1.;
    StopSiren();
    if (Red.IsValid()) Red->SetVisibility(false);
    if (Blue.IsValid()) Blue->SetVisibility(false);
    if (!Car.IsValid()) return;
    Car->Tags.AddUnique(TEXT("SDB.Police.StandDown"));
    Car->BrakeForExit(true);
}

void FSDBPolicePatrol::Retire()
{
    if (Passenger.IsValid()) Passenger->GetOwner()->Destroy();
    Passenger.Reset();
    if (Driver.IsValid()) Driver->GetOwner()->Destroy();
    Driver.Reset();
    if (!bCarTaken && Car.IsValid()) Car->Destroy();
    Car.Reset();
}
