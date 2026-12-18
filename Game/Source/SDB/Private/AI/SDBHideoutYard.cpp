#include "AI/SDBCityAI.h"

#include "Components/InstancedSkinnedMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/PointLightComponent.h"
#include "Engine/Level.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Materials/MaterialInterface.h"

namespace
{
// Batch each mesh/material once per compound. All dimensions are local centimetres.
struct FYardBuilder
{
    ASDBHideout& Site;
    TMap<FString, UInstancedStaticMeshComponent*> Batches;

    UInstancedStaticMeshComponent* Batch(const FString& Path, const FString& Finish = {}, bool Solid = true)
    {
        auto& Part = Batches.FindOrAdd(Path + Finish + (Solid ? TEXT("+") : TEXT("-")));
        if (!Part)
        {
            Part = NewObject<UInstancedStaticMeshComponent>(&Site);
            Part->SetupAttachment(Site.GetRootComponent());
            Part->SetStaticMesh(LoadObject<UStaticMesh>(nullptr, *Path));
            Part->SetCanEverAffectNavigation(false);
            Part->SetGenerateOverlapEvents(false);
            Part->SetCollisionProfileName(Solid ? TEXT("BlockAll") : TEXT("NoCollision"));
            Part->SetCullDistances(35000, 42000);
            if (!Finish.IsEmpty())
            {
                const FString Material = TEXT("/Game/World/Hanbit/City/P1/Shared/MI_P1_") + Finish;
                Part->SetMaterial(0, LoadObject<UMaterialInterface>(nullptr, *Material));
            }
        }
        return Part;
    }

    void Mesh(const FString& Path, double X, double Y, double Yaw = 0., double Z = 0.)
    {
        Batch(Path)->AddInstance(FTransform(FRotator(0,Yaw,0), FVector(X,Y,Z)));
    }

    void Box(const TCHAR* Finish, double X, double Y, double Z, double W, double D, double H, bool Solid = false)
    {
        Batch(TEXT("/Engine/BasicShapes/Cube.Cube"), Finish, Solid)->AddInstance(
            FTransform(FQuat::Identity, FVector(X,Y,Z), FVector(W,D,H) * .01));
    }

    void Container(double X, double Y, double Z, const TCHAR* Finish)
    {
        Box(Finish,X,Y,Z+126,605,244,252,true);
        for (int Side : {-1,1})
        {
            for (int I = -10; I <= 10; ++I)
                Box(Finish,X+I*28,Y+Side*123,Z+126,12,6,237);
            for (int I : {-1,1})
            {
                Box(TEXT("Frame"),X+I*301,Y+Side*121,Z+126,9,10,252);
                Box(TEXT("Steel"),X+I*305,Y+Side*45,Z+126,6,5,234);
            }
            for (int H : {5,247}) Box(TEXT("Frame"),X,Y+Side*123,Z+H,608,8,10);
        }
    }

    void Lamp(double X, double Y)
    {
        Box(TEXT("Steel"),X,Y,300,15,15,600,true);
        Box(TEXT("Frame"),X,Y,601,118,62,16);
        Box(TEXT("Ivory"),X,Y,591,106,52,6);
        auto* Light = NewObject<UPointLightComponent>(&Site);
        Light->SetupAttachment(Site.GetRootComponent());
        Light->SetRelativeLocation(FVector(X,Y,552));
        Light->SetLightColor(FLinearColor(1.f,.76f,.46f));
        Light->SetCastShadows(false);
        Light->SetIntensity(2800.f);
        Light->SetAttenuationRadius(1700.f);
        Light->MaxDrawDistance = 14500.f;
        Light->RegisterComponent();
    }
    // X and Y are in the fenced yard's frame. Infill models include an apron
    // at their origin, so raise it slightly clear of the common asphalt.
    void Building(const TCHAR* Name, int X, int Y, int Yaw = 0)
    {
        Mesh(FString(TEXT("/Game/World/Hanbit/City/Infill/Buildings/SM_IF_")) + Name,X,Y,Yaw,3);
    }

    void Court(const TCHAR* Name, int X, int Y, int Yaw = 0, int Z = 3)
    {
        Mesh(FString(TEXT("/Game/World/Hanbit/City/Infill/Courts/SM_IF_")) + Name,X,Y,Yaw,Z);
    }

    void Park(const TCHAR* Name, int X, int Y, int Yaw = 0)
    {
        Mesh(FString(TEXT("/Game/World/Hanbit/City/P2/Park/SM_P2_")) + Name,X,Y,Yaw);
    }

    void Depot(int X, int Y, int Yaw = 0)
    {
        Mesh(TEXT("/Game/World/Hanbit/City/P2/Station/SM_P2_Depot"),X,Y,Yaw);
    }

    void Staff(std::initializer_list<FIntPoint> Positions)
    {
        for (const auto& P : Positions) Site.Posts.Emplace(P.X,P.Y,110);
    }

    // Front opening spans whole 2.4 m panels. The service door is one
    // panel on either side wall. Keep its sill and the paint aligned.
    void Fence(int GateX, int Panels, int Wall, int DoorY, const TCHAR* Color)
    {
        const FString Rail = TEXT("/Game/Missions/Geumhwa/SM_M01_YardFence");
        const int R = Panels*120;
        check((GateX-R)%240 == 0 && (DoorY-120)%240 == 0 && FMath::Abs(Wall) == 1);
        Site.Entrance = FVector(GateX,ASDBHideout::HalfDepth,100);
        for (int X = -2280; X < ASDBHideout::HalfWidth; X += 240)
        {
            Mesh(Rail,X,-ASDBHideout::HalfDepth);
            if (FMath::Abs(X-GateX) > R) Mesh(Rail,X,ASDBHideout::HalfDepth,180);
        }
        for (int Y = -1800; Y < ASDBHideout::HalfDepth; Y += 240)
        {
            Mesh(Rail,-Wall*ASDBHideout::HalfWidth,Y,-Wall*90);
            if (Y != DoorY) Mesh(Rail,Wall*ASDBHideout::HalfWidth,Y,Wall*90);
        }
        Box(TEXT("Concrete"),GateX,2030,-24,2*R+50,120,22,true);
        Box(TEXT("Concrete"),Wall*2510,DoorY,-24,120,310,22,true);
        for (int S : {-1,1})
        {
            Box(TEXT("Frame"),GateX+S*R,1920,246,36,44,492,true);
            Box(Color,GateX+S*R,1920,65,43,51,130);
            Box(TEXT("Frame"),Wall*2400,DoorY+S*120,123,19,19,246,true);
            Box(TEXT("Yellow"),GateX+S*(R-40),1640,1,10,550,2);
        }
        Box(Color,GateX,1920,470,2*R+40,58,68,true);
        for (int X = -R+40; X < R; X += 80) Box(TEXT("Yellow"),GateX+X,1920,441,40,62,10);
    }

    void Shelter(int X, int Y, int W, int D, const TCHAR* Color)
    {
        for (int I : {-1,1})
        {
            for (int J : {-1,1})
            {
                const int PX = X+I*(W/2-50), PY = Y+J*(D/2-50);
                Box(TEXT("Steel"),PX,PY,213,25,25,426,true);
                Box(TEXT("Yellow"),PX,PY,48,35,35,96);
            }
            Box(TEXT("Frame"),X,Y+I*(D/2-50),410,W,26,42);
        }
        Box(Color,X,Y,442,W,D,26,true);
        for (int I = 25; I < W; I += 65) Box(TEXT("Steel"),X-W/2+I,Y,458,6,D,7);
    }

    void Cylinder(const TCHAR* Finish, int X, int Y, int Z, int Diameter, int Height, bool Solid = false)
    {
        Batch(TEXT("/Engine/BasicShapes/Cylinder.Cylinder"),Finish,Solid)->AddInstance(
            FTransform(FQuat::Identity,FVector(X,Y,Z),FVector(Diameter,Diameter,Height)*.01));
    }

    void Silo(int X, int Y, int H)
    {
        Cylinder(TEXT("Concrete"),X,Y,25,548,50,true);
        Cylinder(TEXT("Ivory"),X,Y,H/2,490,H,true);
        for (int Z : {100,H/2,H-30}) Cylinder(TEXT("Steel"),X,Y,Z,502,16);
        Cylinder(TEXT("Red"),X,Y,H-110,498,85);
        Cylinder(TEXT("Frame"),X,Y,H+12,506,24);
        Cylinder(TEXT("Steel"),X,Y,H+42,112,42);
        for (int I : {-1,1}) Box(TEXT("Steel"),X+I*30,Y+258,H/2,8,9,H+120);
        for (int Z = 40; Z < H+60; Z += 34) Box(TEXT("Frame"),X,Y+258,Z,66,8,5);
    }

    // Each layout returns the cash box centre with a free approach from +Y.
    FVector Terminal()
    {
        Fence(0,4,1,840,TEXT("Blue"));
        Depot(-1650,-1380);
        for (int X : {-670,670})
        {
            Box(TEXT("Steel"),X,-670,4,32,1960,8);
            for (int Y : {-1280,-60})
            {
                Box(TEXT("Yellow"),X,Y,405,56,66,810,true);
                Box(TEXT("Frame"),X,Y,50,92,128,100);
                Box(TEXT("Yellow"),0,Y,823,1570,76,88);
            }
            Box(TEXT("Yellow"),X,-670,815,56,1220,72);
        }
        Box(TEXT("Frame"),0,-670,805,94,1230,42);
        Box(TEXT("Steel"),0,-610,757,170,206,64);
        Box(TEXT("Yellow"),-588,-60,674,189,165,176);
        Box(TEXT("Glass"),-588,-60,703,193,169,80);
        Container(-1620,-395,0,TEXT("Blue"));
        Container(-1620,-395,252,TEXT("Copper"));
        Container(-1620,320,0,TEXT("Green"));
        Container(-1320,1260,0,TEXT("Red"));
        for (int Y : {-1370,-560,255})
        {
            Container(1550,Y,0,TEXT("Green"));
            Container(1550,Y,252,Y < 0 ? TEXT("Blue") : TEXT("Copper"));
        }
        Court(TEXT("Van"),1700,1310,90);
        Lamp(-2160,1570); Lamp(2060,-1050); Lamp(860,1360);
        Staff({{-600,1580},{550,1540},{2010,810},{-1960,1100},{140,-1250},{-1160,760},
               {920,-920},{-1010,-870},{880,540},{-2110,-220},{2160,-270},{-370,-380},
               {520,570},{-1790,1650}});
        return {-1650,-1000,90};
    }

    FVector TwinGarages()
    {
        Fence(-120,3,-1,1080,TEXT("Green"));
        Building(TEXT("Workshop"),-1330,-530,-90);
        Building(TEXT("Workshop"),1330,-530,90);
        Box(TEXT("Green"),0,-1080,507,1940,250,32);
        for (int S : {-1,1})
        {
            Box(TEXT("Steel"),0,-1080+S*105,574,1940,12,106);
            Box(TEXT("Yellow"),S*540,-350,1,10,2180,2);
            Court(TEXT("Parking3"),S*1540,1110);
            Court(TEXT("Wagon"),S*1540,1030,0,7);
            Court(TEXT("Sedan"),S*1540+254,1030,0,7);
        }
        Court(TEXT("Van"),-470,-320,-12);
        Lamp(-2090,520); Lamp(2020,1590); Lamp(460,-1570);
        Staff({{-610,1410},{390,1540},{-2150,1180},{740,620},{-880,590},{490,-810},
               {-510,-1070},{0,270},{-1430,-1630},{1620,-1590},{-2030,1700},{990,1630}});
        return {0,-1550,90};
    }

    FVector PrintWorks()
    {
        Fence(960,4,1,-1080,TEXT("Copper"));
        Mesh(TEXT("/Game/World/Hanbit/City/P1/Buildings/SM_P1_Print_3"),-1050,-120,-90);
        Shelter(1390,-920,1280,1050,TEXT("Copper"));
        for (int X : {1010,1340,1670})
            for (int Y : {-1150,-780})
            {
                Cylinder(TEXT("Ivory"),X,Y,83,155,166,true);
                Cylinder(TEXT("Frame"),X,Y,166,36,4);
                Cylinder(TEXT("Copper"),X,Y,71,158,10);
            }
        Court(TEXT("Van"),1420,270,76);
        Mesh(TEXT("/Game/World/Hanbit/City/Infill/Details/SM_IF_Bins"),-1520,1520);
        Lamp(-2030,-1610); Lamp(340,1030); Lamp(2030,1170);
        Staff({{340,1590},{1590,1550},{2120,-1090},{-1090,380},{-2190,670},{310,-1250},
               {-440,-1620},{-1660,-1590},{-710,1460},{-90,400},{1140,910},{2010,230},
               {970,-220},{-2080,1490},{510,130},{1850,-1610}});
        return {140,-500,90};
    }

    FVector MotorPool()
    {
        Fence(1080,3,-1,-360,TEXT("Ivory"));
        Depot(-1420,-1250);
        Shelter(-980,530,2040,930,TEXT("Blue"));
        Court(TEXT("Parking6"),-990,510);
        for (int J : {0,1,3,5}) Court(TEXT("Van"),-1625+254*J,425,180,7);
        for (int J = 0; J < 4; ++J)
        {
            const int X = 260+J*435;
            Court(J%2 ? TEXT("Sedan") : TEXT("Wagon"),X,-1130,-28);
            Box(TEXT("Ivory"),X,-570,1,288,10,2);
        }
        Mesh(TEXT("/Game/World/Hanbit/City/P2/Station/SM_P2_ParkingArm"),-670,1310);
        Lamp(-2110,-1410); Lamp(2010,270); Lamp(250,1380);
        Staff({{570,1520},{1560,1390},{-2020,-420},{-1730,1480},{-480,-1100},
               {1010,-280},{1940,-710},{-910,-140},{480,670},{-1000,1140}});
        return {-1440,-929,90};
    }

    FVector TankFarm()
    {
        Fence(360,3,1,1080,TEXT("Red"));
        Building(TEXT("Workshop"),1210,-900);
        for (int X : {-1750,-835})
        {
            for (int Y : {-1280,-330,620}) Silo(X,Y,X == -1750 ? 1070 : 820);
            Box(TEXT("Steel"),X,1150,300,35,35,600,true);
            Box(TEXT("Red"),X,-80,611,58,2520,48);
        }
        Box(TEXT("Red"),-270,1150,611,3030,58,48);
        Box(TEXT("Steel"),1240,1150,300,35,35,600,true);
        Court(TEXT("Wagon"),1730,400,90);
        Lamp(1970,1450); Lamp(-1530,1570); Lamp(-120,-1650);
        Staff({{-90,1590},{870,1520},{2040,1020},{-780,1330},{-1270,190},{-1260,-880},
               {-2190,-460},{-310,250},{60,-860},{-890,-810},{-1910,1090},{-440,-1330},
               {670,190},{1700,-170},{2180,-1150},{420,930},{-1280,1600},{-1570,-1750}});
        return {1100,-345,90};
    }

    FVector ClubCourt()
    {
        Fence(480,2,-1,-120,TEXT("Blue"));
        Court(TEXT("Court"),-1040,-60);
        Building(TEXT("Loft"),1300,-1020);
        Building(TEXT("Brick"),1680,500,90);
        for (int Y : {-810,75,900})
            Mesh(TEXT("/Game/World/Hanbit/City/P2/River/SM_P2_Bench"),-2090,Y,-90);
        Mesh(TEXT("/Game/World/Hanbit/City/P2/Station/SM_P2_Bikes"),1460,1450);
        Lamp(-2110,1570); Lamp(-100,-1520); Lamp(810,810);
        Staff({{80,1500},{890,1480},{-2030,-360},{-1310,-820},{-740,680},{-520,-220},
               {430,-1260},{1940,-270},{70,-650},{840,200},{-1630,980},{-1740,1580},
               {-1200,80},{540,790},{2070,-1460},{-1640,-1630}});
        return {1220,-355,90};
    }

    void Timber(int X, int Y, int Rows)
    {
        Box(TEXT("Frame"),X,Y,12,564,194,24,true);
        for (int I = 0; I < Rows; ++I)
        {
            Box(TEXT("Timber"),X,Y,39+I*31,560-12*(I%3),186,29,true);
            for (int J : {-1,1}) Box(TEXT("Frame"),X+J*171,Y,39+I*31,10,191,31);
        }
    }

    FVector LumberMill()
    {
        Fence(-1080,3,1,-600,TEXT("Green"));
        Shelter(-1110,-1080,1760,960,TEXT("Green"));
        Shelter(1460,380,1050,2230,TEXT("Copper"));
        Depot(1160,-1380);
        for (int X : {-1540,-710})
        {
            Timber(X,-1300,6);
            Timber(X,-880,4);
        }
        for (int Y : {-240,410,1060}) Timber(1460,Y,6);
        Timber(-1460,120,5); Timber(0,830,3);
        Court(TEXT("Van"),-90,-50,-32);
        Lamp(-2100,650); Lamp(410,-1510); Lamp(770,1570);
        Staff({{-1600,1500},{-580,1610},{2120,-580},{-1980,-250},{-810,-310},{490,100},
               {450,-1050},{-1970,1010},{-60,1430},{840,830},{2120,770},{-1250,670}});
        return {1240,-990,90};
    }

    FVector Headquarters()
    {
        Fence(-480,4,1,600,TEXT("Frame"));
        Mesh(TEXT("/Game/World/Hanbit/City/P1/Buildings/SM_P1_Office_B"),-1180,-900);
        Building(TEXT("Workshop"),1280,-900);
        // A glazed link overhead leaves the alley to the rear vault open.
        Box(TEXT("Steel"),60,-530,690,840,42,135);
        Box(TEXT("Glass"),60,-470,690,840,286,233);
        for (int Z : {568,813}) Box(TEXT("Frame"),60,-470,Z,860,319,20);
        for (int X = -300; X <= 450; X += 125) Box(TEXT("Steel"),X,-470,690,10,302,235);
        for (int X : {-1450,1450})
        {
            Court(TEXT("Sedan"),X,920,18);
            Box(TEXT("Stone"),X,1360,48,565,86,96,true);
            Box(TEXT("Ivory"),X,1360,100,584,96,10);
        }
        Court(TEXT("Compact"),-1900,830,18);
        Lamp(-2150,170); Lamp(2130,1430); Lamp(115,230);
        Staff({{-1120,1640},{170,1490},{2040,650},{-1730,180},{-890,180},{-410,630},
               {870,1210},{1380,240},{2050,60},{370,780},{-920,1060},{-2170,-720},
               {0,-1130},{760,-180},{-120,-460},{1180,1660},{-1810,1600},{2180,-1320},
               {-1270,-1760},{1870,-1680}});
        return {70,-1540,90};
    }

    FVector Salvage()
    {
        Fence(1320,3,-1,360,TEXT("Copper"));
        Building(TEXT("Studio"),-1630,-1060);
        Mesh(TEXT("/Game/World/Hanbit/City/P2/Station/SM_P2_Recycle"),-1610,-280);
        // Dismantling bays flank a diagonal queue of retired vehicles.
        Shelter(1090,-1200,1940,760,TEXT("Red"));
        for (int X : {540,1180,1720})
        {
            Box(TEXT("Frame"),X,-1170,41,270,515,82,true);
            Court(TEXT("Compact"),X,-1170,180,82);
            for (int S : {-1,1}) Box(TEXT("Yellow"),X+S*130,-1170,117,19,28,234,true);
        }
        for (int I = 0; I < 4; ++I)
            Court(I%2 ? TEXT("Sedan") : TEXT("Wagon"),-820+I*550,580-I*227,56);
        Container(-1660,1420,0,TEXT("Copper"));
        Container(-740,1410,0,TEXT("Blue"));
        Court(TEXT("Van"),1890,730,15);
        Lamp(-2100,900); Lamp(-860,-1580); Lamp(2100,-470);
        Staff({{800,1410},{1810,1520},{-2040,430},{-810,-950},{-60,-1420},{900,-620},
               {-1290,180},{-1700,820},{-580,990},{440,660},{1340,290},{-490,-110},
               {1620,-470},{180,1130}});
        return {-630,-1470,90};
    }

    FVector GardenHouse()
    {
        Fence(-720,2,1,-840,TEXT("Green"));
        Building(TEXT("Terrace"),-870,-1010);
        Building(TEXT("Row"),-1800,480,-90);
        Park(TEXT("Pavilion"),1020,280,22);
        for (int X : {500,1180,1800})
        {
            Park(TEXT("Pine1"),X,-1390,X%167);
            Park(TEXT("Pine2"),X,1420,X%73);
        }
        for (int J = 0; J < 5; ++J)
        {
            Park(TEXT("Hedge"),390+J*300,-540);
            Park(TEXT("Hedge"),240+J*300,970);
        }
        for (int X : {-1180,-260})
            for (int Y : {60,720,1380}) Park(TEXT("PathLight"),X,Y);
        for (int Y : {160,780,1400})
            Mesh(TEXT("/Game/World/Hanbit/City/Infill/Ground/SM_IF_Paving"),-720,Y,0,3);
        Park(TEXT("Pine2"),-1940,1420);
        Lamp(-1980,-1180); Lamp(1790,180); Lamp(40,-400);
        Staff({{-1110,1570},{-260,1600},{2050,-800},{350,390},{1150,-930},{1990,750},
               {-1180,380},{-240,1030},{-1890,-390},{-430,-190},{-2120,1100},{880,-220},
               {1500,540},{-1500,1320},{30,-1350},{-660,680},{150,1390},{1950,-1550}});
        return {-870,-215,90};
    }

    FVector Layout()
    {
        switch (Site.SiteId)
        {
        case 1: return Terminal();
        case 2: return TwinGarages();
        case 3: return PrintWorks();
        case 4: return MotorPool();
        case 5: return TankFarm();
        case 6: return ClubCourt();
        case 7: return LumberMill();
        case 8: return Headquarters();
        case 9: return Salvage();
        case 10: return GardenHouse();
        default: checkNoEntry(); return FVector::ZeroVector;
        }
    }
};
}

void ASDBHideout::BuildYard()
{
    FYardBuilder Yard{*this, {}};
    auto* Slab = Yard.Batch(TEXT("/Game/World/Hanbit/City/Infill/Ground/SM_IF_Lane"));
    Slab->AddInstance(FTransform(FQuat::Identity,FVector::ZeroVector,FVector(2.45,1.97,1.2)));
    Stash = Yard.Layout();
    check(Posts.Num() >= 10 && Posts.Num() <= 20);
    Yard.Box(TEXT("Frame"),Stash.X,Stash.Y,46,142,78,92,true);
    Yard.Box(TEXT("Yellow"),Stash.X,Stash.Y,93,149,84,18);
    for (int Sign : {-1,1}) Yard.Box(TEXT("Steel"),Stash.X+Sign*45,Stash.Y,54,9,86,98);
    Yard.Box(TEXT("Yellow"),Stash.X,Stash.Y+41,63,38,8,23);
    for (auto& Pair : Yard.Batches) Pair.Value->RegisterComponent();
}

// World Partition can restore a block many times. Prune only the gameplay
// world's surveyed tree instances, including the hidden legacy collision.
void USDBPursuitSubsystem::ClearYardPlanting(ULevel* Level, UWorld* World)
{
    if (!Level || World != GetWorld()) return;
    auto InYard = [this](const FVector& At)
    {
        for (const auto& Site : Hideouts)
        {
            if (!Site.IsValid()) continue;
            const FVector D = (At - Site->GetActorLocation()).GetAbs();
            if (D.X < ASDBHideout::HalfWidth + 190 && D.Y < ASDBHideout::HalfDepth + 190) return true;
        }
        return false;
    };
    for (AActor* Actor : Level->Actors)
    {
        if (!IsValid(Actor) || !Actor->ActorHasTag(TEXT("SDB.HanbitOpenWorld.Generated"))) continue;
        for (auto* Part : TInlineComponentArray<UInstancedSkinnedMeshComponent*>(Actor))
        {
            if (!Part->ComponentHasTag(TEXT("SDB.HanbitCity.P44"))) continue;
            TArray<FPrimitiveInstanceId> Trees;
            for (int32 I = 0; I < Part->GetInstanceCount(); ++I)
            {
                const auto Id = Part->GetInstanceId(I);
                FTransform At;
                if (Part->GetInstanceTransform(Id,At,true) && InYard(At.GetLocation())) Trees.Add(Id);
            }
            if (!Trees.IsEmpty()) Part->RemoveInstances(Trees);
        }
        for (auto* Part : TInlineComponentArray<UInstancedStaticMeshComponent*>(Actor))
        {
            if (!Part->ComponentHasTag(TEXT("IF_Canopy"))) continue;
            TArray<int32> Trees;
            for (int32 I = Part->GetInstanceCount()-1; I >= 0; --I)
            {
                FTransform At;
                if (Part->GetInstanceTransform(I,At,true) && InYard(At.GetLocation())) Trees.Add(I);
            }
            if (!Trees.IsEmpty()) Part->RemoveInstances(Trees,true);
        }
    }
}
