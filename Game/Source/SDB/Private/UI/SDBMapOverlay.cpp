#include "UI/SDBHUDLayout.h"
#include "AI/SDBCityAI.h"
#include "Algo/BinarySearch.h"
#include "Camera/PlayerCameraManager.h"
#include "GameFramework/Pawn.h"
#include "Player/SDBNavigationComponent.h"
#include "Player/SDBFreeRoam.h"
#include "Player/SDBPlayerController.h"
#include "Vehicles/SDBDrivableVehicle.h"
#include "World/SDBHanbitRoads.h"
#include "World/SDBHanbitTimeSubsystem.h"

namespace SDBHUD
{
namespace
{
const FLinearColor Paper(.962f, .971f, .993f);
const FLinearColor Land(.009f, .018f, .031f);
const FLinearColor Road(.25f, .336f, .42f);
const FLinearColor Ink(.009f, .016f, .034f);
const FLinearColor Secondary(.112f, .139f, .192f);
const FLinearColor MapBlue(.0f, .43f, 1.f);
const FLinearColor Coral(.98f, .046f, .063f);
const FLinearColor Mint(.008f, .46f, .185f);
const FLinearColor MapWhite(1.f, 1.f, 1.f);
const FLinearColor ArmedYard(.88f, .106f, .035f);
const FLinearColor UnarmedYard(.39f, .111f, .89f);

EGlyph GuardIcon(const ASDBHideout& Site)
{
    return Site.bHasRifles ? EGlyph::Rifle : Site.bHasFirearms ? EGlyph::Pistol : EGlyph::Shield;
}

EGlyph WeatherIcon(const USDBHanbitTimeSubsystem& Clock)
{
    if (Clock.Weather==ESDBWeather::Rain) return EGlyph::Rain;
    if (Clock.Weather==ESDBWeather::Cloudy) return EGlyph::Cloud;
    return Clock.Hour<6 || Clock.Hour>=19 ? EGlyph::Moon : EGlyph::Sun;
}

enum EMapLayer : int32
{
    Scrim = 2, Surface, Terrain, Casing, Street, RouteCasing, RouteFill,
    Marker, Symbol, Frame, Hint, HintText
};
static_assert(HintText == MapTopLayer);

struct FFootprint { int16 X, Y, Width, Depth, Yaw; };
#include "HanbitFootprints.inl"

FText DistanceText(float Meters)
{
    return FText::AsNumber(FMath::Max(0,FMath::RoundToInt(Meters)));
}

void Box(const FHUDLayout& UI, int32 Layer, float X, float Y, float W, float H, float Radius,
         FLinearColor Color, FLinearColor Border = FLinearColor::Transparent, float Weight = 0.f)
{
    const FSlateRoundedBoxBrush Brush(MapWhite, Radius, Border, Weight);
    FSlateDrawElement::MakeBox(UI.Elements, UI.Layer + Layer, UI.At(X, Y, W, H).ToPaintGeometry(),
        &Brush, ESlateDrawEffect::None, Color);
}

void Stroke(const FHUDLayout& UI, int32 Layer, TArray<FVector2f> Path, FLinearColor Color, float Width)
{
    FSlateDrawElement::MakeLines(UI.Elements, UI.Layer + Layer, UI.At(0, 0, UI.Width, UI.Height).ToPaintGeometry(),
        MoveTemp(Path), ESlateDrawEffect::None, Color, true, Width);
}

void Dot(const FHUDLayout& UI, int32 Layer, FVector2D P, float Radius, FLinearColor Color)
{
    Box(UI, Layer, P.X - Radius, P.Y - Radius, Radius * 2, Radius * 2, Radius, Color);
}

struct FMapView
{
    const FHUDLayout& UI;
    FVector2D Origin;
    FVector2D Half;
    FVector2D Center;
    FVector2D Right;
    double Scale;

    FVector2D Project(FVector2D World) const
    {
        const FVector2D D = (World - Center) * Scale;
        return Origin + FVector2D(D.X * Right.X + D.Y * Right.Y, D.Y * Right.X - D.X * Right.Y);
    }

    void DrawTerrain() const
    {
        // Solmaru hillside and river stations from HanbitStreets.py, in metres.
        const FVector2D Park = Project({-110000., 77800.});
        const float R = 29700. * Scale;
        Box(UI, Terrain, Park.X - R * 1.28f, Park.Y - R, R * 2.56f, R * 2, R,
            FLinearColor(.014f, .103f, .077f));

        static const FVector2D River[] = {{834,-1250},{869,-1120},{834,-957},{779,-700},{794,-520},
            {850,-320},{868,-155},{834,0},{799,160},{818,350},{876,555},{834,739},{786,925},{772,1150},{789,1250}};
        TArray<FVector2f> Water;
        Water.Add(FVector2f(Project(River[0] * 100.)));
        for (int32 I = 1; I < UE_ARRAY_COUNT(River); ++I)
        {
            const FVector2D A = River[I-1], B = River[I];
            for (int32 J = 1; J <= 8; ++J)
            {
                const double T = J / 8.;
                Water.Add(FVector2f(Project({FMath::Lerp(A.X, B.X, T*T*(3.-2.*T)) * 100.,
                    FMath::Lerp(A.Y, B.Y, T) * 100.})));
            }
        }
        Stroke(UI, Terrain, MoveTemp(Water), FLinearColor(.014f, .113f, .235f), 9600. * Scale);
    }

    void DrawBuildings() const
    {
        if (Scale < .006) return;
        // The baked survey is sorted by X. Don't query streamed actors or touch distant blocks.
        const double Range = (Half.Size() / Scale + 6000.) / 10.;
        const double X = Center.X / 10.;
        const double Angle = FMath::Atan2(Right.Y, Right.X);
        static const FSlateRoundedBoxBrush Lot(MapWhite, 1.5f);
        static const FLinearColor Building(.043f, .079f, .115f);
        for (int32 I = Algo::LowerBoundBy(Footprints, X - Range, &FFootprint::X);
             I < UE_ARRAY_COUNT(Footprints) && Footprints[I].X <= X + Range; ++I)
        {
            const auto& B = Footprints[I];
            if (FMath::Abs(B.Y * 10. - Center.Y) > Range * 10.) continue;
            const FVector2D P = Project({B.X * 10., B.Y * 10.});
            const double W = B.Width * 10. * Scale;
            const double H = B.Depth * 10. * Scale;
            const double Extent = (W + H) * .5;
            if (FMath::Abs(P.X - Origin.X) > Half.X + Extent || FMath::Abs(P.Y - Origin.Y) > Half.Y + Extent) continue;
            FSlateDrawElement::MakeRotatedBox(UI.Elements, UI.Layer + Terrain,
                UI.At(P.X - W * .5, P.Y - H * .5, W, H).ToPaintGeometry(), &Lot, ESlateDrawEffect::None,
                FMath::DegreesToRadians(B.Yaw * .1) - Angle, TOptional<FVector2f>(),
                FSlateDrawElement::RelativeToElement, Building);
        }
    }

    void DrawStreets() const
    {
        const auto& Lanes = HanbitRoad::FNetwork::Get().Lanes;
        const double RangeSq = FMath::Square(Half.Size() / Scale + 2600.);
        TArray<FVector2f> Points;
        int32 Last = INDEX_NONE;
        auto Flush = [&]()
        {
            if (Points.Num() < 2) return;
            const int32 Width = Lanes[Last].Half;
            const bool Main = Width >= 600;
            const float Weight = FMath::Max(Main ? 4. : 2., Width * Scale * 2.);
            Stroke(UI, Casing, Points, Land, Weight + 2.f);
            Stroke(UI, Street, MoveTemp(Points), Main ? Road : FLinearColor(.091f, .145f, .205f), Weight);
            Points.Reset();
        };
        for (int32 Id = 0; Id < Lanes.Num(); Id += 2)
        {
            const auto& Lane = Lanes[Id];
            if ((FVector2D(Lane.Origin) - Center).SizeSquared() > RangeSq) continue;
            if (Last == INDEX_NONE || Lanes[Last].To != Lane.From || Lanes[Last].Street != Lane.Street)
            {
                Flush();
                Points.Add(FVector2f(Project(FVector2D(Lane.Origin))));
            }
            Points.Add(FVector2f(Project(FVector2D(Lanes[Id ^ 1].Origin))));
            Last = Id;
        }
        Flush();
    }

    void DrawRoute(const TArray<FVector>& Route) const
    {
        // Merge straight road samples so their spacing doesn't limit the turn radius.
        TArray<FVector2D, TInlineAllocator<64>> Points;
        for (const FVector& Location : Route)
        {
            const FVector2D P = Project(FVector2D(Location));
            if (!Points.IsEmpty() && P.Equals(Points.Last(), .01)) continue;
            if (Points.Num() >= 2)
            {
                const FVector2D A = Points.Last() - Points.Last(1);
                const FVector2D B = P - Points.Last();
                if (FVector2D::DotProduct(A, B) > 0. &&
                    FMath::Abs(FVector2D::CrossProduct(A, B)) < .12 * (A + B).Size())
                {
                    Points.Last() = P;
                    continue;
                }
            }
            Points.Add(P);
        }
        if (Points.Num() < 2) return;

        TArray<FVector2f> Path;
        Path.Reserve(Points.Num() * 3);
        Path.Emplace(Points[0]);
        for (int32 I = 1; I + 1 < Points.Num(); ++I)
        {
            const FVector2D Corner = Points[I];
            const FVector2D In = Corner - Points[I - 1], Out = Points[I + 1] - Corner;
            const double InLength = In.Size(), OutLength = Out.Size();
            // A quadratic Bezier meets both straights tangentially. Leave room for the next turn.
            const double Trim = FMath::Min(16., .48 * FMath::Min(InLength, OutLength));
            const FVector2D Start = Corner - In * (Trim / InLength);
            const FVector2D End = Corner + Out * (Trim / OutLength);
            const int32 Steps = FMath::Clamp(FMath::CeilToInt(Trim * .65), 2, 11);
            for (int32 Step = 0; Step <= Steps; ++Step)
            {
                const double T = double(Step) / Steps;
                Path.Emplace(Start * FMath::Square(1. - T) + Corner * (2. * T * (1. - T)) + End * (T * T));
            }
        }
        Path.Emplace(Points.Last());
        Stroke(UI, RouteFill, MoveTemp(Path), MapBlue, 6.f);
    }

    void DrawHideout(const ASDBHideout& Site, const USDBNavigationComponent& Map) const
    {
        const bool Full = Map.bMapOpen;
        const FVector2D Anchor = Project(FVector2D(Site.GetActorLocation()));
        const FVector2D D = Anchor - Origin;
        if (FMath::Abs(D.X) > Half.X || FMath::Abs(D.Y) > Half.Y) return;
        const bool Looted = Site.IsLooted();
        const FLinearColor Accent = Looted ? Secondary : Site.bHasFirearms ? ArmedYard : UnarmedYard;
        if (Scale >= .006)
        {
            TArray<FVector2f> Edges;
            for (const FVector2D Corner : {FVector2D(-1,-1), FVector2D(1,-1), FVector2D(1,1),
                                         FVector2D(-1,1), FVector2D(-1,-1)})
                Edges.Emplace(Project(FVector2D(Site.GetActorLocation()) +
                    Corner * FVector2D(ASDBHideout::HalfWidth, ASDBHideout::HalfDepth)));
            Stroke(UI, Marker, MoveTemp(Edges), Accent.CopyWithNewOpacity(.8f), 2.f);
        }
        FVector2D P = Anchor;
        if (Full) P = Origin + USDBNavigationComponent::HideoutBadge(D);
        else if (D.Size() < 32.) P = Origin + (D.IsNearlyZero() ? FVector2D(0,-1) : D.GetSafeNormal()) * 32.;
        const bool Hover = Full && Map.IsPointingAtHideout(FVector2D(Site.GetActorLocation()));
        const float R = Full ? 17.f : 12.f;
        P.X = FMath::Clamp(P.X, Origin.X-Half.X+R, Origin.X+Half.X-R);
        if (!Full) P.Y = FMath::Clamp(P.Y, Origin.Y-Half.Y+R, Origin.Y+Half.Y-R);
        if (!P.Equals(Anchor))
        {
            Stroke(UI, Marker, {FVector2f(Anchor), FVector2f(P)}, Accent, 1.5f);
            Dot(UI, Marker, Anchor, 3, Accent);
        }
        Dot(UI, Marker, P, R, Hover ? MapWhite : Ink);
        Dot(UI, Marker, P, R-2, Accent);
        UI.Icon(Looted ? EGlyph::Timer : EGlyph::Base,P.X,P.Y,R*1.25f,MapWhite,Symbol);
        if (!Hover) return;
        const float Left = P.X+190 < Origin.X+Half.X ? P.X+28 : P.X-190;
        const double Height = Looted ? 52. : 84.;
        const float Top = FMath::Clamp(P.Y-Height*.5,Origin.Y-Half.Y,Origin.Y+Half.Y-Height);
        Box(UI,Frame,Left,Top,162,Height,18,OpaqueGlassColor,Accent,1.5f);
        FHUDLayout Label=UI;
        Label.Layer+=HintText-5;
        if (Looted)
        {
            const int32 S=FMath::Max(0,FMath::CeilToInt(Site.RemainingSeconds()));
            Label.Icon(EGlyph::Timer,Left+29,Top+26,24,Amber);
            Label.Text(FText::FromString(FString::Printf(TEXT("%02d:%02d"),S/60,S%60)),Left+59,Top+26,16,Paper,true);
            return;
        }
        Label.Icon(Site.IsCleared() ? EGlyph::Chest : GuardIcon(Site),Left+29,Top+25,26,Amber);
        Label.Text(FText::AsNumber(Site.RemainingGuards()),Left+57,Top+25,16,Paper,true);
        const int32 Tier=Site.bHasRifles ? 4 : Site.bHasFirearms ? 3 : Site.Posts.Num()<=5 ? 1 : 2;
        for (int32 I=0; I<4; ++I)
            Label.Capsule(I<Tier ? Amber : RimColor,Left+95+I*12,Top+31-I*4,7,6+I*4);
        Label.Text(FText::FromString(SDBRoam::Won(Site.CashReward)),Left+18,Top+59,16,Aqua,true,126);
    }

    FVector2D DestinationPin(const USDBNavigationComponent& Map) const
    {
        const FVector2D Pin = Project(FVector2D(Map.Destination));
        if (Map.bMapOpen) return Pin;

        // Intersect the bearing with the inset minimap edge, even without a driving route.
        constexpr double Inset = 16.;
        const FVector2D D = Pin - Origin;
        return Origin + D / FMath::Max3(1., FMath::Abs(D.X) / (Half.X - Inset), FMath::Abs(D.Y) / (Half.Y - Inset));
    }

    void DrawMarkers(const USDBNavigationComponent& Map, const AActor& Focus, const USDBPursuitSubsystem* Sites) const
    {
        if (Map.IsGuiding()) DrawRoute(Map.GetRoute());
        if (Sites && Map.bMapOpen && Map.CmPerUnit() <= 90.)
        {
            for (const auto& Stop : SDBRoam::Stops)
            {
                const FVector2D P = Project(FVector2D(Stop.Location));
                const FVector2D D = (P-Origin).GetAbs();
                if (D.X > Half.X-13 || D.Y > Half.Y-13) continue;
                const bool Pointed = (Map.GetCursor()-FVector2D(Stop.Location)).Size() <= 13.*Map.CmPerUnit();
                const bool Clinic = Stop.Service == SDBRoam::EService::Clinic;
                const bool Police = Stop.Service == SDBRoam::EService::Precinct;
                const FLinearColor Tint = Clinic ? Coral : Police ? MapBlue : Mint;
                Dot(UI,Marker,P,13,Pointed ? Paper : Ink);
                Dot(UI,Marker,P,11,Tint);
                const EGlyph Place=Clinic ? EGlyph::Aid : Police ? EGlyph::Badge :
                    Stop.Service==SDBRoam::EService::Supply ? EGlyph::Pistol : EGlyph::Food;
                UI.Icon(Place,P.X,P.Y,16,Paper,Symbol);
                if (!Pointed) continue;
                const float L=FMath::Clamp(P.X-63.,Origin.X-Half.X,Origin.X+Half.X-126.);
                const float T=P.Y < Origin.Y-Half.Y+64 ? P.Y+20 : P.Y-62;
                Box(UI,Frame,L,T,126,42,18,OpaqueGlassColor,Tint,1);
                FHUDLayout Tag=UI;
                Tag.Layer+=HintText-5;
                Tag.Icon(Place,L+25,T+21,25,Paper);
                Tag.Text(DistanceText(FVector::Dist2D(Stop.Location,Focus.GetActorLocation())/100.),L+81,T+21,15,Aqua,true,70,HAlign_Center);
            }
        }
        if (Sites)
            for (const auto& Site : Sites->GetHideouts())
                if (Site.IsValid()) DrawHideout(*Site, Map);
        if (Map.bHasDestination)
        {
            const FVector2D Pin = DestinationPin(Map);
            Dot(UI, Marker, Pin + FVector2D(0., 2.), 13.f, FLinearColor(0, 0, 0, .14f));
            Dot(UI, Marker, Pin, 12.f, MapWhite);
            Dot(UI, Marker, Pin, 9.5f, Coral);
            Dot(UI, Marker, Pin, 3.5f, MapWhite);
        }

        const FVector2D Player = Project(FVector2D(Focus.GetActorLocation()));
        const FVector2D Forward = (Project(FVector2D(Focus.GetActorLocation() + Focus.GetActorForwardVector())) - Player).GetSafeNormal();
        const FVector2D Side(-Forward.Y, Forward.X);
        Dot(UI, Marker, Player, 22.f, MapBlue.CopyWithNewOpacity(.14f));
        Dot(UI, Marker, Player, 16.f, MapWhite);
        Dot(UI, Marker, Player, 13.5f, MapBlue);
        Stroke(UI, Symbol, {FVector2f(Player - Forward * 5. - Side * 6.), FVector2f(Player + Forward * 7.),
            FVector2f(Player - Forward * 5. + Side * 6.), FVector2f(Player - Forward * 2.),
            FVector2f(Player - Forward * 5. - Side * 6.)}, MapWhite, 3.f);

        if (!Map.bMapOpen) return;
        const FVector2D Pointer = Project(Map.GetCursor());
        for (int32 I = 0; I < 4; ++I)
        {
            const FVector2D Axis = FVector2D(1., 0.).GetRotated(I * 90.);
            const TArray<FVector2f> Arm = {FVector2f(Pointer + Axis * 18.), FVector2f(Pointer + Axis * 27.)};
            Stroke(UI, Symbol, Arm, Ink, 5.f);
            Stroke(UI, Symbol, Arm, Paper, 2.f);
        }
    }
};

void DrawTurnIcon(const FHUDLayout& UI, FVector2f P, USDBNavigationComponent::ETurn Turn, bool bArrived)
{
    using ETurn = USDBNavigationComponent::ETurn;
    Dot(UI, Terrain, FVector2D(P), 21.f, bArrived ? Mint : MapBlue);
    auto Draw = [&](TArray<FVector2f> Path)
    {
        for (auto& V : Path) V += P;
        Stroke(UI, Street, MoveTemp(Path), MapWhite, 3.4f);
    };
    if (bArrived)
    {
        Draw({{-9,0},{-3,6},{10,-7}});
    }
    else if (Turn == ETurn::Left || Turn == ETurn::Right)
    {
        const float S = Turn == ETurn::Left ? -1.f : 1.f;
        Draw({{-6*S,10},{-6*S,1},{-5*S,-2},{-2*S,-4},{10*S,-4}});
        Draw({{3*S,-11},{10*S,-4},{3*S,3}});
    }
    else if (Turn == ETurn::Reverse)
    {
        Draw({{-7,10},{-7,-3},{-5,-7},{-2,-9},{2,-9},{5,-7},{7,-3},{7,7}});
        Draw({{1,1},{7,7},{13,1}});
    }
    else if (Turn == ETurn::Join)
    {
        Draw({{-9,9},{3,-3},{3,-11}});
        Draw({{-4,-4},{3,-11},{10,-4}});
    }
    else
    {
        Draw({{-6,11},{-6,-10},{9,-10},{6,-4},{9,1},{-6,1}});
    }
}

void DrawDirections(const FHUDLayout& UI, const USDBNavigationComponent& Map, float Top)
{
    const bool bArrived = Map.HasArrived();
    if (!bArrived && !Map.IsGuiding()) return;
    const float X=Margin, Y=Top-76.f;
    const bool Turn=!bArrived && Map.GetTurn()!=USDBNavigationComponent::ETurn::Finish;
    UI.Panel(X,Y,236,66,24);
    DrawTurnIcon(UI,FVector2f(X+34,Y+33),Map.GetTurn(),bArrived);
    if (Turn)
    {
        UI.Text(DistanceText(Map.GetTurnMeters()),X+64,Y+33,18,Paper,true,58);
        UI.Capsule(RimColor,X+126,Y+14,1,38);
        UI.Icon(EGlyph::Flag,X+147,Y+33,20,Aqua);
    }
    if (bArrived) UI.Icon(Map.ReachedApproach() ? EGlyph::Pin : EGlyph::Flag,X+189,Y+33,28,Aqua);
    UI.Text(DistanceText(Map.RemainingMeters),X+(Turn ? 165 : 73),Y+33,Turn ? 15 : 22,
        Turn ? Aqua : Paper,true,Turn ? 62 : 100);
}

void DrawSheet(const FHUDLayout& UI, const ASDBPlayerController& PC, const FMapView& View)
{
    FHUDLayout Overlay=UI;
    Overlay.Layer+=HintText-5;
    Overlay.bBlur=false;
    const float Left=View.Origin.X-View.Half.X, Right=View.Origin.X+View.Half.X;
    const float Top=View.Origin.Y-View.Half.Y-46;
    const float Row=View.Origin.Y+View.Half.Y+46;
    const TCHAR* Keys=!PC.IsUsingGamepad() ? TEXT("좌클릭  표시     우클릭  삭제     휠  확대·축소     M  닫기") :
        PC.IsUsingDualSense() ? TEXT("×  표시     □  삭제     L1 / R1  확대·축소     ○  닫기") :
        TEXT("A  표시     X  삭제     LB / RB  확대·축소     B  닫기");
    Overlay.GlassPill(Right-508,Row-22,508,44);
    Overlay.Text(FText::FromString(Keys),Right-254,Row,15,Paper,true,480,HAlign_Center);
    if (const auto* Clock=USDBHanbitTimeSubsystem::ForWorld(&PC))
    {
        Overlay.GlassPill(Right-154,Top-21,154,42);
        Overlay.Icon(WeatherIcon(*Clock),Right-129,Top,24,Amber);
        Overlay.Text(FText::FromString(Clock->TimeString()),Right-98,Top,16,Paper,true,63);
        Overlay.Icon(Clock->bRunning ? EGlyph::Play : EGlyph::Pause,Right-22,Top,15,Aqua);
    }
    const auto& Map=*PC.CityMap;
    if (Map.bHasDestination && PC.GetPawn())
    {
        Overlay.GlassPill(Left,Top-21,140,42);
        Overlay.Icon(EGlyph::Pin,Left+26,Top,24,Danger);
        Overlay.Text(DistanceText(FVector::Dist2D(PC.GetPawn()->GetActorLocation(),Map.Destination)/100.),
            Left+52,Top,16,Paper,true,76);
    }
    const int32 Meters=View.Scale<.005 ? 500 : View.Scale<.01 ? 200 : View.Scale<.02 ? 100 : 50;
    const float End=Left+Meters*100*View.Scale;
    Stroke(UI,Frame,{{Left,Row-4},{Left,Row+2},{End,Row+2},{End,Row-4}},Paper,1.5f);
    Overlay.Text(DistanceText(Meters),End+13,Row,14,Paper,true);
}

void DrawHideoutPrompt(const FHUDLayout& UI, const ASDBPlayerController& PC, const APawn& Pawn,
    const ASDBHideout& Site)
{
    const float X=UI.Width*.5f;
    const FVector Location=Pawn.GetActorLocation();
    if (!Site.IsLooted() && Site.IsCleared() && FVector::Dist2D(Location,Site.GetActorLocation())<6000.)
    {
        int32 W=0,H=0;
        PC.GetViewportSize(W,H);
        FVector2D P;
        const FVector Goal=Site.LootPosition();
        if (W && H && PC.ProjectWorldLocationToScreen(Goal+FVector(0,0,85),P,true))
        {
            const float Left=FMath::Clamp(float(P.X/W)*UI.Width,60.f,UI.Width-60.f);
            const float Top=FMath::Clamp(float(P.Y/H)*UI.Height,120.f,UI.Height-180.f);
            if (Site.CanLoot(PC)) UI.Interaction(PC,EGlyph::Chest,TEXT("획득"),Left,Top);
            else UI.Badge(EGlyph::Chest,Left,Top,Amber);
        }
        else if (Site.CanLoot(PC)) UI.Interaction(PC,EGlyph::Chest,TEXT("획득"),X,Margin+30);
        else UI.Badge(EGlyph::Chest,X,Margin+30,Amber);
    }
    else if (Site.Inside(Location) && !Site.IsLooted())
    {
        UI.GlassPill(X-75,Margin,150,50);
        UI.Icon(GuardIcon(Site),X-44,Margin+25,30,Site.bHasFirearms ? Danger : Amber);
        UI.Text(FText::FromString(FString::Printf(TEXT("%d / %d"),Site.RemainingGuards(),Site.Posts.Num())),
            X+18,Margin+25,18,Paper,true,88,HAlign_Center);
    }
}

void DrawBackdrop(const FMapView& View)
{
    const auto& UI = View.UI;
    Box(UI,0,0,0,UI.Width,UI.Height,0,Land.CopyWithNewOpacity(.67f));
    // Align the grid with world coordinates as the map pans and zooms.
    const FVector2D Zero = View.Project(FVector2D::ZeroVector);
    const double Step = 25000. * View.Scale;
    const FLinearColor Grid = Road.CopyWithNewOpacity(.065f);
    for (double X = FMath::Fmod(Zero.X, Step); X < UI.Width; X += Step)
        Box(UI, Surface, X, 0, 1, UI.Height, 0, Grid);
    for (double Y = FMath::Fmod(Zero.Y, Step); Y < UI.Height; Y += Step)
        Box(UI, Surface, 0, Y, UI.Width, 1, 0, Grid);
    const float Top = View.Origin.Y - View.Half.Y;
    const float Bottom = View.Origin.Y + View.Half.Y;
    FSlateDrawElement::MakeGradient(UI.Elements, UI.Layer + Surface,
        UI.At(0, 0, UI.Width, UI.Height).ToPaintGeometry(),
        {FSlateGradientStop(FVector2f(0,0), Ink),
         FSlateGradientStop(FVector2f(0,Top), FLinearColor::Transparent),
         FSlateGradientStop(FVector2f(0,Bottom), FLinearColor::Transparent),
         FSlateGradientStop(FVector2f(0,UI.Height), Ink)}, Orient_Horizontal);
}
}

void DrawCityMap(const FHUDLayout& HUD, const ASDBPlayerController& PC, const APawn& Pawn)
{
    const auto& Map = *PC.CityMap;
    const auto* Car = Map.DrivingCar();
    const AActor& Focus = Car ? static_cast<const AActor&>(*Car) : Pawn;
    const bool Full = Map.bMapOpen;
    const auto* Sites = ASDBHideout::IsFreeRoam(PC) ? PC.GetWorld()->GetSubsystem<USDBPursuitSubsystem>() : nullptr;
    if (!Full && Sites)
        if (const auto* Site = Sites->NearestHideout(Pawn.GetActorLocation())) DrawHideoutPrompt(HUD, PC, Pawn, *Site);
    if (!Full && !PC.ShowsMinimap()) return;
    FHUDLayout UI = HUD;
    if (Full)
    {
        const float Fit = FMath::Min(UI.Width / 966.f, UI.Height / 840.f);
        UI.Scale *= Fit;
        UI.Width /= Fit;
        UI.Height /= Fit;
    }
    constexpr float Rim=8.f, Radius=22.f;
    const FVector2D Half = Full ? Map.MapSize() * .5 : FVector2D(118. - Rim, 94. - Rim);
    const FVector2D Origin = Full ? FVector2D(UI.Width, UI.Height) * .5 : FVector2D(Margin + 118, UI.Height - 194);
    const FVector2D Corner = Origin - Half;
    const FVector2D Center = Full ? Map.GetCenter() : FVector2D(Focus.GetActorLocation());
    const double Yaw = PC.PlayerCameraManager ? PC.PlayerCameraManager->GetCameraRotation().Yaw : Focus.GetActorRotation().Yaw;
    const FVector2D Right = Full ? FVector2D(1., 0.) : FVector2D(0., 1.).GetRotated(Yaw);
    const double Scale = Full ? 1. / Map.CmPerUnit() : (Car ? .006 : .0125);
    const FMapView View{UI, Origin, Half, Center, Right, Scale};

    const float X = Corner.X - Rim, Y = Corner.Y - Rim;
    const float W = (Half.X + Rim) * 2., H = (Half.Y + Rim) * 2.;
    if (Full) DrawBackdrop(View);
    else DrawDirections(UI,Map,Y);
    UI.Panel(X,Y,W,H,Radius);
    Box(UI,Surface,Corner.X,Corner.Y,Half.X*2.,Half.Y*2.,0,Land.CopyWithNewOpacity(.47f));
    UI.Elements.PushClip(FSlateClippingZone(UI.At(Corner.X, Corner.Y, Half.X * 2., Half.Y * 2.)));
    View.DrawTerrain();
    View.DrawBuildings();
    View.DrawStreets();
    View.DrawMarkers(Map, Focus, Sites);
    UI.Elements.PopClip();

    Box(UI,Frame,X,Y,W,H,Radius,FLinearColor::Transparent,RimColor,1.f);
    if (Full)
    {
        DrawSheet(UI,PC,View);
        return;
    }
    if (const auto* Clock=USDBHanbitTimeSubsystem::ForWorld(&PC))
    {
        FHUDLayout Overlay=UI;
        Overlay.Layer+=HintText-5;
        const float Left=X+W-92;
        float Top=Y+H-42;
        if (Map.bHasDestination)
        {
            const FVector2D Pin=View.DestinationPin(Map);
            if (Pin.X>=Left-16 && Pin.Y>=Top-16) Top=Y+14;
        }
        Box(UI,Hint,Left,Top,78,26,13,OpaqueGlassColor,RimColor,1);
        Overlay.Icon(WeatherIcon(*Clock),Left+15,Top+13,16,Amber);
        Overlay.Text(FText::FromString(Clock->TimeString()),Left+50,Top+13,11,Paper,true,44,HAlign_Center);
    }
}
}
