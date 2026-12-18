#include "AI/SDBPursuit.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "World/SDBHanbitRoads.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSDBPatrolRoadTest, "SDB.NPC.Pursuit.RoadIndex",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FSDBPatrolRoadTest::RunTest(const FString& Parameters)
{
    const auto& Roads = HanbitRoad::FNetwork::Get();
    const auto& Lanes = Roads.Lanes;
    if (!TestTrue(TEXT("Baked roads exist"), !Lanes.IsEmpty())) return false;
    int32 Queries = 0;
    int64 Visits = 0;
    for (int32 Id = 0; Id < Lanes.Num(); Id += 43)
    {
        // Sample signed cell boundaries as well as ordinary street positions.
        const FVector P = Id % 2 ? Lanes[Id].Origin : Lanes[Id].Origin.GridSnap(5000.);
        for (double Radius : {2850., 6600., 11600., 13800., 16000. + Roads.MaxMidpointReach})
        {
            ++Queries;
            TBitArray<> Seen(false, Lanes.Num());
            bool bDuplicate = false;
            Roads.VisitOrigins(P, Radius, [&](int32 I)
            {
                bDuplicate |= Seen[I];
                Seen[I] = true;
                ++Visits;
            });
            if (bDuplicate) { AddError(TEXT("Duplicate lane in road index")); return false; }
            for (int32 I = 0; I < Lanes.Num(); ++I)
            {
                if (Seen[I]) continue;
                const auto& L = Lanes[I];
                if (FVector::DistSquared2D(P, L.Origin) <= Radius * Radius ||
                    (Radius > 16000. && FVector::Dist2D(P, L.Sample(L.Length * .5, false)) <= 16000.))
                {
                    AddError(FString::Printf(TEXT("Lane %d missing at %s, radius %.1f"), I, *P.ToString(), Radius));
                    return false;
                }
            }
        }
    }
    AddInfo(FString::Printf(TEXT("%d queries, %.1f of %d lanes visited on average"),
        Queries, double(Visits) / Queries, Lanes.Num()));
    return TestTrue(TEXT("Spatial queries inspect less than 10 percent of lanes on average"),
        Visits * 10 < int64(Queries) * Lanes.Num());
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSDBPursuitClockTest, "SDB.NPC.Pursuit.Clocks",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FSDBPursuitClockTest::RunTest(const FString& Parameters)
{
    FSDBPursuit Track;
    Track.Report(FVector(100,0,0),3.);
    TestFalse(TEXT("Travel time is not search time"),Track.Advance(70.,60.));
    Track.Arrive(70.);
    Track.Arrive(80.);
    TestFalse(TEXT("First search before timeout"),Track.Advance(129.99,60.));
    TestTrue(TEXT("First search expires once at 60 seconds"),Track.Advance(130.,60.));
    const FVector Origin(-10000,0,0);
    Track.See(FVector(333,0,0),true,135.,FVector(2400,0,120));
    TestTrue(TEXT("Lead follows actual position"), Track.Intercept(Origin,0).Equals(Track.Lead));
    TestTrue(TEXT("First backup leads by speed"), Track.Intercept(Origin,1).Equals(FVector(3333,0,0)));
    TestTrue(TEXT("Cutoff is bounded and planar"), Track.Intercept(Origin,2).Equals(FVector(5533,0,0)));
    TestTrue(TEXT("Close cars stop leading"), Track.Intercept(FVector::ZeroVector,2).Equals(Track.Lead));
    Track.Report(FVector(1,2,3),134.);
    TestTrue(TEXT("Old reports cannot overwrite a sighting"),Track.Lead.X==333 && Track.bVehicle);
    TestFalse(TEXT("Lost contact"),Track.Advance(136.,60.));
    TestTrue(TEXT("Independent vehicle sectors"),!Track.SearchPoint(150.,0,true).Equals(Track.SearchPoint(150.,1,true)));
    TestTrue(TEXT("Search forgets prediction"), Track.Intercept(Origin,2).Equals(Track.Lead));
    for (const int32 Count : {3,6})
        for (int32 I=0; I<Count; ++I)
            for (int32 J=0; J<I; ++J)
                TestFalse(TEXT("Distinct patrol sectors"), Track.SearchPoint(150.,I,Count==3,Count).Equals(
                    Track.SearchPoint(150.,J,Count==3,Count)));
    Track.See(FVector(333,0,0),false,166.);
    TestTrue(TEXT("No car projection on foot"), Track.Intercept(Origin,2).Equals(Track.Lead));
    TestFalse(TEXT("Reacquisition resets search"),Track.Advance(195.,60.));
    TestTrue(TEXT("Gang search expiration"),Track.Advance(196.,30.));
    TestFalse(TEXT("Police timeout not rounded up"),Track.Advance(225.999,60.));
    TestTrue(TEXT("Police expiration"),Track.Advance(226.,60.));
    return true;
}
#endif
