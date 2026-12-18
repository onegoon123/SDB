"""Verify evaluated-pose gating, quick taps, cadence and interruption in live PIE."""
import json
import math
import time
import traceback
from pathlib import Path
import unreal

ROOT = Path(unreal.Paths.project_dir()).resolve().parent
LEVEL = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
EDITOR = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
REPORT = {"passed": False, "checks": [], "shots": []}
START = time.monotonic()
unreal.EditorPythonScripting.set_keep_python_script_alive(True)


def check(ok, message):
    if not ok:
        raise AssertionError(message)
    REPORT["checks"].append(message)


def run():
    while not EDITOR.get_game_world():
        yield
    world = EDITOR.get_game_world()
    def now():
        return unreal.GameplayStatics.get_time_seconds(world)
    def wait(seconds):
        until = now()+seconds
        while now() < until:
            yield
    yield from wait(4)
    pc = unreal.GameplayStatics.get_player_controller(world, 0)
    pawn = pc.get_controlled_pawn()
    combat = pc.get_editor_property("weapons")
    mesh = next(m for m in pawn.get_components_by_class(unreal.SkeletalMeshComponent) if m.get_name().startswith("SkeletalMesh"))
    overlay = mesh.get_post_process_instance()
    def key(name, down=True):
        unreal.SDBWeaponEditorLibrary.send_test_key(pc, name, down)
    def shots():
        return combat.get_editor_property("shots_fired")
    def ready():
        deadline = now()+6
        while combat.get_editor_property("weapon_state") != unreal.SDBWeaponState.READY:
            if now() > deadline:
                raise TimeoutError("Weapon action did not finish")
            yield
        yield from wait(1)
    def relax():
        key("RightMouseButton", False)
        yield from wait(1.2)
        check(not combat.should_use_aim_pose(), "Released weapon returns to carry")
    def pose_sample():
        gun = unreal.GameplayStatics.get_all_actors_of_class(world, unreal.SDBWeaponActor)[0]
        direction = combat.get_aim_target_world()-gun.get_actor_location()
        dot = direction.dot(gun.get_actor_forward_vector()) / max(direction.length(), .001)
        return {"ready": overlay.is_fire_pose_ready(), "body": overlay.get_upper_body_weight(),
                "aim": overlay.get_aim_weight(), "error": math.degrees(math.acos(max(-1, min(1, dot))))}
    def first_shot(before, start, label):
        previous = pose_sample()
        frames = 0
        while shots() == before:
            if now()-start > 3:
                raise TimeoutError(label + " did not fire after preparing: " + str(previous))
            yield
            frames += 1
            if shots() == before:
                previous = pose_sample()
        check(previous["ready"], label + " first shot follows a completed ready pose")
        check(previous["body"] >= .99 and previous["aim"] >= .99, label + " first shot waits for aim layer completion")
        check(previous["error"] < 8, label + " barrel aligns with target before the first shot")
        REPORT["shots"].append({"case": label, "delay": now()-start, "frames": frames, "previous_pose": previous})

    for index, name in enumerate(("Pistol", "Rifle", "Shotgun")):
        combat.equip_weapon(index)
        yield from ready()
        pc.set_control_rotation(unreal.Rotator(pitch=0, yaw=90, roll=0))
        # Settle reference facing before measuring a stationary posture rise.
        # Target-change latency is independently checked by the timing test.
        key("RightMouseButton")
        yield from wait(1)
        yield from relax()
        for trigger in ("LeftMouseButton", "Gamepad_RightTrigger"):
            before, ammo, start = shots(), combat.get_ammo(), now()
            key(trigger)
            yield
            check(shots() == before and combat.get_ammo() == ammo, name + " blocks immediate fire/ammo use from carry via " + trigger)
            check(combat.should_use_aim_pose(), name + " requests aiming before shooting")
            key(trigger, False)
            yield from first_shot(before, start, name + " " + trigger)
            yield from wait(1.1)
            check(shots() == before+1 and combat.get_ammo() == ammo-1, name + " quick tap fires exactly one round after release")
            yield from relax()

        # Already evaluated ADS does not add a second artificial delay.
        key("RightMouseButton")
        yield from wait(1)
        check(overlay.is_fire_pose_ready(), name + " ADS posture becomes ready")
        before = shots()
        key("LeftMouseButton")
        yield
        key("LeftMouseButton", False)
        check(shots() == before+1, name + " settled ADS fires immediately")
        yield from relax()

        # Every interruption cancels the unconsumed tap, including reload.
        for interruption in ("reload", "holster", "switch"):
            before = shots()
            key("LeftMouseButton")
            yield
            key("LeftMouseButton", False)
            check(shots() == before, name + " interruption starts with an unfired request")
            if interruption == "reload":
                combat.reload()
            elif interruption == "holster":
                combat.holster_weapon()
                yield from wait(1)
                combat.equip_weapon(index)
            else:
                combat.equip_weapon((index+1)%3)
            yield from ready()
            check(shots() == before, name + " " + interruption + " cancels the reserved shot")
            if interruption == "switch":
                combat.equip_weapon(index)
                yield from ready()
            yield from relax()

    combat.equip_weapon(1)
    yield from ready()
    yield from relax()
    before, start = shots(), now()
    key("LeftMouseButton")
    yield
    check(shots() == before, "Held rifle also waits for the first ready pose")
    yield from first_shot(before, start, "Rifle held trigger")
    first = now()
    times = [first]
    previous = shots()
    while now()-first < .7:
        yield
        if shots() > previous:
            times.append(now())
            previous = shots()
    key("LeftMouseButton", False)
    check(len(times) >= 5, "Prepared rifle continues automatic fire")
    interval = combat.get_definition().get_editor_property("fire_interval")
    check(all(b-a >= interval-.025 for a, b in zip(times, times[1:])), "Automatic fire respects configured cadence")
    before = shots()
    yield from wait(.6)
    check(shots() == before, "Releasing prepared rifle stops automatic continuation")
    REPORT["automatic_intervals"] = [b-a for a, b in zip(times, times[1:])]
    REPORT["passed"] = True


def tick(delta):
    try:
        if time.monotonic()-START > 180:
            raise TimeoutError("Fire pose gate test timed out")
        next(TEST)
        return
    except StopIteration:
        unreal.log("SDB_FIRE_POSE_GATE_PIE_PASSED")
    except Exception:
        REPORT["error"] = traceback.format_exc()
        unreal.log_error(REPORT["error"])
    if EDITOR.get_game_world():
        pc = unreal.GameplayStatics.get_player_controller(EDITOR.get_game_world(), 0)
        for name in ("LeftMouseButton", "RightMouseButton", "Gamepad_RightTrigger"):
            unreal.SDBWeaponEditorLibrary.send_test_key(pc, name, False)
    unreal.unregister_slate_post_tick_callback(HANDLE)
    output = Path(globals().get("REPORT_PATH_OVERRIDE", ROOT / ".setup/FirePoseGatePIE.json"))
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    LEVEL.editor_request_end_play()


if LEVEL.is_in_play_in_editor():
    raise RuntimeError("Stop PIE before validating fire readiness")
if not globals().get("REUSE_CURRENT_LEVEL", False):
    LEVEL.load_level("/Game/Maps/L_SDB_Integration")
TEST = run()
HANDLE = unreal.register_slate_post_tick_callback(tick)
LEVEL.editor_request_begin_play()
