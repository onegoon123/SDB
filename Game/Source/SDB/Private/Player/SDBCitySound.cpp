#include "Player/SDBCitySound.h"
#include "Player/SDBPlayerController.h"
#include "Player/SDBFreeRoam.h"
#include "AI/SDBCityAI.h"
#include "Components/AudioComponent.h"
#include "Engine/World.h"
#include "Sound/SoundWaveProcedural.h"
#include "World/SDBTrafficCitizen.h"
#include "World/SDBHanbitTimeSubsystem.h"
#include "EngineUtils.h"
#include "Vehicles/SDBDrivableVehicle.h"
#include "Vehicles/SDBVehicleDriverComponent.h"

namespace
{
constexpr int32 Rate = 16000;
constexpr float Tau = 2.f * UE_PI;

UAudioComponent* CityChannel(ASDBPlayerController& PC)
{
    auto* Audio = NewObject<UAudioComponent>(&PC, NAME_None, RF_Transient);
    auto* Wave = NewObject<USoundWaveProcedural>(Audio);
    Wave->SetSampleRate(Rate);
    Wave->NumChannels = 1;
    Wave->Duration = INDEFINITELY_LOOPING_DURATION;
    Audio->SetAutoActivate(false);
    Audio->bAutoDestroy = false;
    Audio->bAllowSpatialization = false;
    Audio->bStopWhenOwnerDestroyed = true;
    Audio->SetSound(Wave);
    Audio->RegisterComponent();
    return Audio;
}

// Original 96 BPM instrumental. Reuse the same bar clock for bass, pad, keys and drums.
float NightDrive(int64 Frame, float Noise)
{
    constexpr int32 Beat = Rate*5/8;
    constexpr float Chords[][4] = {
        {65.41f,261.63f,329.63f,440.f},{55.f,220.f,261.63f,329.63f},
        {73.42f,261.63f,349.23f,440.f},{49.f,246.94f,293.66f,392.f}
    };
    constexpr int32 Notes[] = {1,0,2,3,0,2,1,0, 3,2,0,1,2,0,1,0};
    const auto& Chord = Chords[(Frame/(Beat*4))%4];
    const float T = float(Frame%(Beat*4))/Rate;
    const float B = float(Frame%Beat)/Rate;
    const float H = float(Frame%(Beat/2))/Rate;
    const int32 Note = Notes[(Frame/(Beat/2))%16];
    float Out = (FMath::Sin(Tau*Chord[1]*T)+FMath::Sin(Tau*Chord[2]*T)+FMath::Sin(Tau*Chord[3]*T)) *
        FMath::Min(1.f,T*5.f) * FMath::Min(1.f,(2.5f-T)*6.f) * .075f;
    Out += .34f * FMath::Sin(Tau*Chord[0]*B) * FMath::Exp(-5.f*B);
    if (Note) Out += .22f * FMath::Sin(Tau*2.f*Chord[Note]*H) * FMath::Exp(-12.f*H);
    Out += (Frame/Beat)%2 ? Noise*.21f*FMath::Exp(-26.f*B) :
        .45f*FMath::Sin(Tau*52.f*B+4.f*(1.f-FMath::Exp(-50.f*B)))*FMath::Exp(-16.f*B);
    return Out + .095f*Noise*FMath::Exp(-65.f*H);
}
}

void FSDBCitySound::Render(int16* Samples, int32 Count, float TargetSpeed, bool Driving)
{
    for (int32 I=0; I<Count; ++I, ++Frame)
    {
        const float N = Noise.FRand()*2.f-1.f;
        Rumble += .021f*(N-Rumble);
        Hiss += .17f*(N-Hiss);
        Speed += .00042f*(TargetSpeed-Speed);
        Motor += .0007f*((Driving ? 1.f : 0.f)-Motor);
        Music += .00036f*((Driving && bRadio ? 1.f : 0.f)-Music);
        const float Pass = FMath::Sin(Tau * float(Frame%(Rate*13))/(Rate*13));
        float Mix = .13f*Rumble + (.014f+.009f*Pass+Speed*.065f)*Hiss;
        // Distant station bell, road wash and residential birds/crickets.
        const float T = float(Frame%(Rate*18))/Rate;
        const float Pulse = FMath::Fmod(T, Night ? 1.15f : 6.f);
        const float Bell = FMath::Fmod(T,.46f);
        StationMix += .0004f*(Station-StationMix);
        RoadMix += .0004f*(Avenue-RoadMix);
        Mix += (Night ? .07f : .21f)*RoadMix*Rumble;
        if (T<.92f)
            Mix += StationMix*.043f*FMath::Sin(Tau*(T<.46f ? 784.f : 587.f)*Bell)*
                FMath::Min(1.f, Bell*200.f)*FMath::Exp(-8.f*Bell);
        if (Pulse<.33f)
        {
            const float Chirp = FMath::Sin(Tau*Pulse*(Night ? 3680.f : 1760.f+780.f*Pulse));
            Mix += (1.f-StationMix)*.021f*Chirp*FMath::Sin(UE_PI*Pulse/.33f)*
                FMath::Square(FMath::Sin(Tau*Pulse*(Night ? 12.f : 4.f)));
        }
        if (Motor>.001f)
        {
            Phase += Tau*(39.f+96.f*Speed)/Rate;
            if (Phase>Tau) Phase -= Tau;
            Mix += Motor*(.038f+.05f*Speed) * (FMath::Sin(Phase)+.52f*FMath::Sin(Phase*2)+.25f*FMath::Sin(Phase*4));
        }
        if (Music>.001f) Mix += .28f*Music*NightDrive(Frame,N);
        Samples[I] = int16(32767.f*FMath::Clamp(Mix,-1.f,1.f));
    }
}

void FSDBCitySound::Tick(ASDBPlayerController& PC)
{
    const double Now = PC.GetWorld()->GetTimeSeconds();
    if (Effect.IsValid() && Now>StopAt && Effect->IsPlaying()) Effect->Stop();
    const int64 Cash = SDBRoam::Wallet(PC).Cash;
    const bool Wanted = PC.Wanted->Level != ESDBWantedLevel::Clear;
    if (!PC.IsDefeated() && LastCash >= 0 && LastCash < Cash) Play(PC,ECue::Cash);
    else if (bWanted && !Wanted && !PC.IsDefeated()) Play(PC,ECue::Clear);
    bWanted = Wanted;
    LastCash = Cash;
    if (!Bed.IsValid()) Bed = CityChannel(PC);
    auto* Wave = CastChecked<USoundWaveProcedural>(Bed->GetSound());
    if (Wave->GetAvailableAudioByteCount() < Rate/3)
    {
        const auto* Car = PC.VehicleDriver->IsSeated() ? PC.VehicleDriver->Vehicle.Get() : nullptr;
        const FVector Point = PC.GetPawn() ? PC.GetPawn()->GetActorLocation() : FVector::ZeroVector;
        const auto* Clock = PC.GetWorld()->GetSubsystem<USDBHanbitTimeSubsystem>();
        const double Hour = Clock ? Clock->Hour : 15.;
        Night = Hour<6. || Hour>=21.;
        Station = 1.-FMath::SmoothStep(1800.,8500.,FVector::Dist2D(Point,FVector(-2125,-1140,0)));
        Avenue = 1.-FMath::SmoothStep(600.,3800.,FMath::Abs(Point.Y));
        int16 Samples[Rate/8];
        Render(Samples,UE_ARRAY_COUNT(Samples),Car ? FMath::Min(1.,Car->GetVelocity().Size()/3200.) : 0.,
            Car && !Car->IsDriveDisabled());
        Wave->QueueAudio(reinterpret_cast<const uint8*>(Samples),sizeof(Samples));
    }
    if (!Bed->IsPlaying()) Bed->Play();
}

void FSDBCitySound::Play(ASDBPlayerController& PC, ECue Cue)
{
    const double Now = PC.GetWorld()->GetTimeSeconds();
    if (Cue == ECue::Horn)
    {
        if (Now-LastHorn < .35) return;
        LastHorn = Now;
        if (auto* Car = PC.VehicleDriver->Vehicle.Get())
        {
            const FVector Origin = Car->GetActorLocation();
            for (TActorIterator<ASDBTrafficCitizen> It(PC.GetWorld()); It; ++It)
                if (It->GetAttachParentActor()!=Car &&
                    (It->GetActorLocation()-Origin).Dot(Car->GetActorForwardVector()) > -80.)
                    It->HearHorn(Origin);
        }
    }
    if (!Effect.IsValid()) Effect = CityChannel(PC);
    Effect->Stop();
    auto* Wave = CastChecked<USoundWaveProcedural>(Effect->GetSound());
    Wave->ResetAudio();
    int16 Samples[Rate/2];
    float Low = 0.f;
    for (int32 I=0; I<UE_ARRAY_COUNT(Samples); ++I)
    {
        const float T = float(I)/Rate;
        float Value;
        if (Cue == ECue::Horn)
            Value = .16f*(FMath::Sin(Tau*393*T)+FMath::Sin(Tau*493*T)+.35f*FMath::Sin(Tau*786*T)) *
                FMath::Clamp((.34f-T)*25.f,0.f,1.f);
        else if (Cue == ECue::Cash || Cue == ECue::Clear)
        {
            const float Freq = Cue==ECue::Cash ? 880.f : 523.25f;
            Value = .14f*FMath::Sin(Tau*Freq*T)*FMath::Exp(-18*T);
            if (T>.085f) Value += .12f*FMath::Sin(Tau*Freq*1.5f*(T-.085f))*FMath::Exp(-12*(T-.085f));
        }
        else
        {
            const float N = Noise.FRand()*2.f-1.f;
            Low += .33f*(N-Low);
            const float Pitch = Cue==ECue::Block ? 142.f : Cue==ECue::Heavy ? 65.f : 87.f;
            Value = (.45f*FMath::Sin(Tau*Pitch*T+5.f*(1-FMath::Exp(-72.f*T)))+.37f*Low)*FMath::Exp(-24.f*T)
                + .24f*N*FMath::Exp(-104.f*T);
        }
        Samples[I] = int16(28500.f*Value*FMath::Min(1.f,T*500.f));
    }
    Wave->QueueAudio(reinterpret_cast<const uint8*>(Samples),sizeof(Samples));
    StopAt = Now+.51;
    Effect->Play();
}
