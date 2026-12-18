#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "InputCoreTypes.h"
#include "SDBFightComponent.generated.h"

class ASDBPlayerController;
class UAnimSequence;

UENUM(BlueprintType)
enum class ESDBFightMove : uint8
{
    None, Idle, Guard, Jab, Cross, Hook, Kick, Dodge, Hit,
    Straight, Uppercut, LeftHook, FrontKick, Sweep, LeftRoundhouse, RightRoundhouse, Counter, Tackle, GroundKick
};

struct FSDBFightPose
{
    double Started = 0.;
    float BlendSeconds = .14f;
    const UAnimSequence* Clip = nullptr;
    float Time = 0.f;
    float Weight = 0.f;
    float Legs = 1.f;
    float ShoulderDrive = 0.f;
    float StompAge = -1.f;
    const UAnimSequence* Stance = nullptr;
    float StanceTime = 0.f;
    float StanceWeight = 0.f;
};

/** Unarmed inputs and contact timing on the controlled pawn. AI uses the same clips on demand. */
UCLASS(ClassGroup=(SDB))
class SDB_API USDBFightComponent : public UActorComponent
{
    GENERATED_BODY()

public:
    USDBFightComponent();
    static USDBFightComponent* FindOrAdd(APawn& Pawn);
    void BindPlayer(ASDBPlayerController* Controller);
    void RunAway();
    void EnterStance();
    bool BlocksJump() const;
    void PressAttack(FKey Button);
    void ReleaseAttack(FKey Button);
    void CancelAttackInput();
    void Request(ESDBFightMove Input);
    void PlayEnemyMove(ESDBFightMove Move, FVector Step = FVector::ZeroVector);
    void HoldEnemyStance();
    bool TryBeginStrike(APawn& Attacker, double ContactTime, bool bPunish = false);
    UFUNCTION(BlueprintPure, Category="Fight") APawn* IncomingAttacker() const;
    UFUNCTION(BlueprintPure, Category="Fight") double TimeToImpact() const;
    static constexpr double PerfectGuardSeconds = .16;
    float ReceiveStrike(APawn& Attacker, float Damage, double ContactTime, float Reach);
    UFUNCTION(BlueprintPure, Category="Fight") bool CanCounter() const;
    FSDBFightPose Sample() const;
    bool IsInStance() const { return Move != ESDBFightMove::None; }
    bool LocksMovement() const;
    FVector Facing() const;

    UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category="Fight")
    ESDBFightMove Move = ESDBFightMove::None;

private:
    virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* TickFunction) override;
    UPROPERTY() TMap<ESDBFightMove, TObjectPtr<UAnimSequence>> Clips;
    TWeakObjectPtr<ASDBPlayerController> Player;
    UPROPERTY(EditDefaultsOnly, Category="Fight", meta=(ClampMin="0.05", Units="s"))
    float KickHoldSeconds = .25f;
    UPROPERTY(EditDefaultsOnly, Category="Fight", meta=(ClampMin="0", Units="s"))
    float JumpLockSeconds = 1.f;
    double JumpLockedUntil = 0.;
    FKey AttackButton;
    double PressedAt = 0.;
    enum class EAttackDirection : uint8 { Neutral, Forward, Back, Left, Right };
    EAttackDirection AttackDirection = EAttackDirection::Neutral;
    FVector2D ReadDirection() const;
    FVector2D BufferedDodge = FVector2D::ZeroVector;
    void Step(const FVector& Offset, float Seconds);
    bool bStepping = false;
    struct FWaitingFighter
    {
        TWeakObjectPtr<APawn> Pawn;
        double LastRequest;
    };
    TArray<FWaitingFighter> Waiting;
    TWeakObjectPtr<APawn> Incoming;
    double ImpactAt = 0.;
    double NextImpactAt = 0.;
    TWeakObjectPtr<APawn> GuardTarget;
    double GuardImpactAt = 0.;
    TWeakObjectPtr<APawn> CounterTarget;
    double CounterUntil = 0.;
    FVector DodgeOrigin = FVector::ZeroVector;
    void UpdateAttackInput(bool bReleased);
    ESDBFightMove Buffered = ESDBFightMove::None;
    double Started = 0.;
    double RunningUntil = 0.;
    double StanceUntil = 0.;
    double StanceStart = 0.;
    double DodgeStart = -10.;
    double GuardPressedAt = -10.;
    bool bGuardHeld = false;
    TWeakObjectPtr<APawn> LastOpponent;
    double LastContact = -10.;
    int32 Hits = 0;
    APawn* DownTarget(const FVector& Forward) const;
    double LastPunch = -10.;
    ESDBFightMove NextPunch = ESDBFightMove::Jab;
    FVector Direction = FVector::ZeroVector;
    bool bResolved = false;
    float LegWeight = 1.f;
    bool Available() const;
    void Start(ESDBFightMove NewMove);
    void ResolveContact();
    APawn* SelectOpponent(const FVector& Forward, float Reach, const APawn* Required = nullptr) const;
};
