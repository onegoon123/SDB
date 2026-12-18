#include "Player/SDBNavigationComponent.h"
#include "Player/SDBFreeRoam.h"
#include "AI/SDBCityAI.h"

#include "Engine/World.h"
#include "GameFramework/HUD.h"
#include "InputKeyEventArgs.h"
#include "Player/SDBPlayerController.h"
#include "Vehicles/SDBDrivableVehicle.h"
#include "Vehicles/SDBVehicleDriverComponent.h"
#include "World/SDBHanbitRoads.h"
#include "World/SDBHanbitTimeSubsystem.h"

namespace
{
using HanbitRoad::FNetwork;
constexpr double ArrivalRadius = 1050.;

int32 SnapToStreet(const FVector& Location, FVector& Out, const TBitArray<>* Reachable = nullptr)
{
    const auto& Lanes = FNetwork::Get().Lanes;
    double Best = TNumericLimits<double>::Max();
    int32 Result = INDEX_NONE;
    for (int32 Id = 0; Id < Lanes.Num(); Id += 2)
    {
        const auto& Lane = Lanes[Id];
        if (Reachable && !(*Reachable)[Lane.From]) continue;
        const FVector Point = Lane.Origin + Lane.Forward * FMath::Clamp(Lane.Project(Location), 0., Lane.Length);
        const double Error = FVector::DistSquared2D(Location, Point);
        if (Error < Best)
        {
            Best = Error;
            Result = Id;
            Out = Point;
        }
    }
    return Result;
}

FVector2D ClampXY(FVector2D Point, FVector2D Extent)
{
    return {FMath::Clamp(Point.X, -Extent.X, Extent.X), FMath::Clamp(Point.Y, -Extent.Y, Extent.Y)};
}
}

USDBNavigationComponent::USDBNavigationComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.bTickEvenWhenPaused = true;
    PrimaryComponentTick.TickGroup = TG_PostPhysics;
}

void USDBNavigationComponent::BeginPlay()
{
    Super::BeginPlay();
    const auto* PC = Cast<ASDBPlayerController>(GetOwner());
    bAvailable = PC && PC->IsLocalController() && GetNetMode() == NM_Standalone &&
        UWorld::RemovePIEPrefix(GetWorld()->GetPackage()->GetName()) == TEXT("/Game/Maps/L_SDB_HanbitOpenWorld");
    SetComponentTickEnabled(bAvailable);
}

const ASDBDrivableVehicle* USDBNavigationComponent::DrivingCar() const
{
    const auto* PC = Cast<ASDBPlayerController>(GetOwner());
    if (!PC || PC->IsDefeated() || !PC->VehicleDriver ||
        !PC->VehicleDriver->IsSeated()) return nullptr;
    return PC->VehicleDriver->Vehicle.Get();
}

bool USDBNavigationComponent::IsGuiding() const
{
    return bHasDestination && Route.Num() > 1 && DrivingCar();
}

bool USDBNavigationComponent::HasArrived() const
{
    return DrivingCar() && ArrivedUntil > GetWorld()->GetTimeSeconds();
}

bool USDBNavigationComponent::IsApproachOnly() const
{
    return IsGuiding() && FVector::Dist2D(DrivingGoal, Destination) > ArrivalRadius;
}

void USDBNavigationComponent::StopGuidance()
{
    GoalLane = INDEX_NONE;
    DrivingGoal = FVector::ZeroVector;
    Route.Reset();
    Costs.Reset();
    NextLane.Reset();
    Turn = ETurn::Finish;
    RemainingMeters = TurnMeters = 0.f;
    NextUpdate = ArrivedUntil = 0.;
}

void USDBNavigationComponent::ClearDestination()
{
    StopGuidance();
    bReachedApproach = false;
    Destination = FVector::ZeroVector;
    bHasDestination = false;
}

void USDBNavigationComponent::SetDestination(FVector Location)
{
    if (!bAvailable || Location.ContainsNaN()) return;
    StopGuidance();
    Destination = Location;
    bHasDestination = true;
    bReachedApproach = false;
    if (const auto* Car = DrivingCar()) UpdateRoute(*Car);
}

void USDBNavigationComponent::BuildRoutes(int32 StartNode)
{
    const auto& Net = FNetwork::Get();
    // Hanbit roads are bidirectional. Only project onto the car's connected component.
    TBitArray<> Reachable(false, Net.Exits.Num());
    TArray<int32> Pending;
    Pending.Add(StartNode);
    Reachable[StartNode] = true;
    while (!Pending.IsEmpty())
    {
        const int32 Node = Pending.Pop(EAllowShrinking::No);
        for (int32 Id : Net.Exits[Node])
        {
            const int32 Next = Net.Lanes[Id].To;
            if (Reachable[Next]) continue;
            Reachable[Next] = true;
            Pending.Add(Next);
        }
    }
    GoalLane = SnapToStreet(Destination, DrivingGoal, &Reachable);
    if (GoalLane == INDEX_NONE) return;

    // Seed both ends of the chosen segment. Reuse this tree after missed turns.
    Costs.Init(TNumericLimits<double>::Max(), Net.Exits.Num());
    NextLane.Init(INDEX_NONE, Net.Exits.Num());
    struct FStep
    {
        double Cost;
        int32 Node;
        bool operator<(const FStep& Other) const { return Cost < Other.Cost; }
    };
    TArray<FStep> Queue;
    for (int32 Id : {GoalLane, GoalLane ^ 1})
    {
        const auto& Lane = Net.Lanes[Id];
        Costs[Lane.From] = FVector::Dist2D(Lane.Origin, DrivingGoal);
        Queue.HeapPush(FStep{Costs[Lane.From], Lane.From});
    }
    while (!Queue.IsEmpty())
    {
        FStep Step;
        Queue.HeapPop(Step, EAllowShrinking::No);
        if (Step.Cost > Costs[Step.Node]) continue;
        for (int32 Id : Net.Exits[Step.Node])
        {
            const auto& Lane = Net.Lanes[Id];
            const double Cost = Step.Cost + Lane.Length;
            if (Cost >= Costs[Lane.To]) continue;
            Costs[Lane.To] = Cost;
            NextLane[Lane.To] = Id ^ 1;
            Queue.HeapPush(FStep{Cost, Lane.To});
        }
    }
}

void USDBNavigationComponent::UpdateRoute(const ASDBDrivableVehicle& Car)
{
    const double Now = GetWorld()->GetTimeSeconds();
    const FVector Position = Car.GetActorLocation();
    if (FVector::Dist2D(Position, Destination) <= ArrivalRadius)
    {
        ClearDestination();
        ArrivedUntil = Now + 3.;
        return;
    }
    NextUpdate = Now + .1;
    const auto& Net = FNetwork::Get();
    FVector Start;
    const int32 Id = SnapToStreet(Position, Start);
    if (Id == INDEX_NONE) return;
    const auto& Lane = Net.Lanes[Id];
    if (Costs.IsEmpty() || Costs[Lane.From] == TNumericLimits<double>::Max())
        BuildRoutes(Lane.From);
    if (GoalLane == INDEX_NONE) return;
    if (FVector::Dist2D(Position, DrivingGoal) <= ArrivalRadius)
    {
        if (FVector::Dist2D(DrivingGoal, Destination) > ArrivalRadius)
        {
            // Keep the exact pin for the walk from the road. Don't restart every tick.
            StopGuidance();
            bReachedApproach = true;
        }
        else ClearDestination();
        ArrivedUntil = Now + 3.;
        return;
    }
    const double Offset = FVector::Dist2D(Position, Start);
    Route.Reset();
    Route.Add(Start);
    if (Id != GoalLane)
    {
        const double Along = Lane.Project(Start);
        int32 Node = Along + Costs[Lane.From] < Lane.Length - Along + Costs[Lane.To] ? Lane.From : Lane.To;
        if (Costs[Node] == TNumericLimits<double>::Max()) return;
        const FVector First = Net.Lanes[Node == Lane.From ? Id : Id ^ 1].Origin;
        if (FVector::Dist2D(First, Start) > 1.) Route.Add(First);
        while (NextLane[Node] != INDEX_NONE)
        {
            const int32 Next = NextLane[Node];
            Route.Add(Net.Lanes[Next ^ 1].Origin);
            Node = Net.Lanes[Next].To;
        }
    }
    if (FVector::Dist2D(DrivingGoal, Route.Last()) > 1.) Route.Add(DrivingGoal);
    else Route.Last() = DrivingGoal;

    Turn = ETurn::Finish;
    TurnMeters = 0.f;
    double Distance = 0.;
    if (Offset > Lane.Half + 400.)
    {
        Turn = ETurn::Join;
        Distance = Offset;
        TurnMeters = Offset / 100.;
        Route.Insert(Position, 0);
    }
    FVector Previous = Car.GetActorForwardVector().GetSafeNormal2D();
    for (int32 I = Turn == ETurn::Join ? 2 : 1; I < Route.Num(); ++I)
    {
        const FVector Delta = Route[I] - Route[I - 1];
        const FVector Direction = Delta.GetSafeNormal2D();
        const double Dot = FVector::DotProduct(Previous, Direction);
        if (Turn == ETurn::Finish && Dot < .77)
        {
            Turn = Dot < -.72 ? ETurn::Reverse :
                (FVector::CrossProduct(Previous, Direction).Z > 0. ? ETurn::Right : ETurn::Left);
            TurnMeters = Distance / 100.;
        }
        Previous = Direction;
        Distance += Delta.Size2D();
    }
    RemainingMeters = Distance / 100.;
}

void USDBNavigationComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* TickFunction)
{
    Super::TickComponent(DeltaTime, TickType, TickFunction);
    if (bMapOpen)
    {
        const auto* PC = CastChecked<ASDBPlayerController>(GetOwner());
        const AHUD* HUD = PC->GetHUD();
        if (!PC->IsPaused() || !HUD || !HUD->bShowHUD || HUD->bShowDebugInfo || PC->IsDefeated())
        {
            CloseMap();
            return;
        }
        const double Now = FPlatformTime::Seconds();
        if (Stick.SizeSquared() > .05)
            MoveCursor(Stick * (Stick.Size() * 520. * FMath::Clamp(Now - LastInputTime, 0., .05)));
        LastInputTime = Now;
        return;
    }
    const auto* Car = DrivingCar();
    if (!Car)
    {
        if (!Costs.IsEmpty() || ArrivedUntil > 0.) StopGuidance();
        return;
    }
    if (bHasDestination && !bReachedApproach && GetWorld()->GetTimeSeconds() >= NextUpdate) UpdateRoute(*Car);
}

void USDBNavigationComponent::MoveCursor(FVector2D Delta)
{
    const FVector2D Bounds = MapSize() * 180.;
    const FVector2D Half = Bounds / Zoom;
    Cursor = ClampXY(Cursor + Delta * CmPerUnit(), Bounds);
    Center = ClampXY(Cursor - ClampXY(Cursor - Center, Half * .88), Bounds - Half);
}

void USDBNavigationComponent::CloseMap()
{
    if (!bMapOpen) return;
    bMapOpen = false;
    Stick = FVector2D::ZeroVector;
    auto* PC = CastChecked<ASDBPlayerController>(GetOwner());
    if (PC->IsPaused()) PC->SetPause(false);
}

bool USDBNavigationComponent::IsPointingAtHideout(FVector2D Anchor) const
{
    const FVector2D Relative = (Anchor - Center) / CmPerUnit();
    if (Relative != ClampXY(Relative, MapSize() * .5)) return false;
    const FVector2D Pointer = (Cursor - Center) / CmPerUnit();
    return (Pointer - HideoutBadge(Relative)).Size() <= 17. || (Pointer - Relative).Size() <= 6.;
}

bool USDBNavigationComponent::HandleInput(const FInputKeyEventArgs& Input)
{
    if (!bAvailable) return false;
    const FKey& Key = Input.Key;
    const bool Toggle = Key == EKeys::M || Key == EKeys::Gamepad_Special_Left;
    if (!bMapOpen)
    {
        if (!Toggle || Input.Event != IE_Pressed) return false;
        auto* PC = CastChecked<ASDBPlayerController>(GetOwner());
        const AHUD* HUD = PC->GetHUD();
        if (!PC->GetPawn() || PC->IsDefeated() || !HUD || !HUD->bShowHUD || HUD->bShowDebugInfo ||
            PC->IsPaused() || !PC->SetPause(true)) return false;
        PC->FlushPressedKeys();
        bMapOpen = true;
        LastInputTime = FPlatformTime::Seconds();
        Zoom = 1.;
        Cursor = FVector2D(bHasDestination ? Destination : PC->GetPawn()->GetActorLocation());
        MoveCursor(FVector2D::ZeroVector);
        return true;
    }

    if (Input.Event == IE_Axis)
    {
        const double Value = Input.AmountDepressed;
        if (Key == EKeys::MouseX) MoveCursor({Value, 0.});
        if (Key == EKeys::MouseY) MoveCursor({0., -Value});
        if (Key == EKeys::Gamepad_LeftX) Stick.X = Value;
        if (Key == EKeys::Gamepad_LeftY) Stick.Y = -Value;
    }
    if (Input.Event == IE_Pressed || Input.Event == IE_Repeat)
    {
        if (Key == EKeys::Left) MoveCursor({-6., 0.});
        if (Key == EKeys::Right) MoveCursor({6., 0.});
        if (Key == EKeys::Up) MoveCursor({0., -6.});
        if (Key == EKeys::Down) MoveCursor({0., 6.});
    }
    if (Input.Event != IE_Pressed) return true;
    if (auto* Clock = USDBHanbitTimeSubsystem::ForWorld(this))
    {
        if (Key == EKeys::Q || Key == EKeys::Gamepad_DPad_Left) Clock->SetHour(Clock->Hour - 1.);
        else if (Key == EKeys::E || Key == EKeys::Gamepad_DPad_Right) Clock->SetHour(Clock->Hour + 1.);
        else if (Key == EKeys::R || Key == EKeys::Gamepad_RightThumbstick) Clock->CycleWeather();
        else if (Key == EKeys::T || Key == EKeys::Gamepad_FaceButton_Top)
            Clock->SetClockRunning(!Clock->bRunning);
    }
    if (Toggle || Key == EKeys::Gamepad_FaceButton_Right || Key == EKeys::Escape) CloseMap();
    else if (Key == EKeys::LeftMouseButton || Key == EKeys::Enter || Key == EKeys::Gamepad_FaceButton_Bottom)
    {
        FVector2D Target = Cursor;
        if (ASDBHideout::IsFreeRoam(*CastChecked<ASDBPlayerController>(GetOwner())))
        {
            for (const auto& Site : GetWorld()->GetSubsystem<USDBPursuitSubsystem>()->GetHideouts())
            {
                if (!Site.IsValid()) continue;
                const FVector2D Anchor(Site->GetActorLocation());
                if (IsPointingAtHideout(Anchor))
                {
                    Target = Anchor;
                    break;
                }
            }
        }
        if (CmPerUnit() <= 90. && CastChecked<ASDBPlayerController>(GetOwner())->IsFreeRoaming())
            for (const auto& Stop : SDBRoam::Stops)
                if ((Cursor-FVector2D(Stop.Location)).Size() <= 13.*CmPerUnit())
                {
                    Target = FVector2D(Stop.Location);
                    break;
                }
        SetDestination(FVector(Target, 0.));
        CloseMap();
    }
    else if (Key == EKeys::RightMouseButton || Key == EKeys::BackSpace || Key == EKeys::Gamepad_FaceButton_Left)
        ClearDestination();
    else
    {
        const bool In = Key == EKeys::MouseScrollUp || Key == EKeys::Gamepad_RightShoulder || Key == EKeys::Equals;
        const bool Out = Key == EKeys::MouseScrollDown || Key == EKeys::Gamepad_LeftShoulder || Key == EKeys::Hyphen;
        if (In || Out)
        {
            const double OldZoom = Zoom;
            Zoom = FMath::Clamp(Zoom * (In ? 2. : .5), 1., 8.);
            Center = Cursor - (Cursor - Center) * (OldZoom / Zoom);
            MoveCursor(FVector2D::ZeroVector);
        }
    }
    return true;
}
