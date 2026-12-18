"""Sample rendered arm continuity around equip/reload and common rifle/shotgun carry."""
import json
import math
import time
import traceback
from pathlib import Path
import unreal

ROOT = Path(unreal.Paths.project_dir()).resolve().parent
LEVEL = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
EDITOR = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
REPORT = {"passed": False, "checks": [], "transitions": []}
START = time.monotonic()
unreal.EditorPythonScripting.set_keep_python_script_alive(True)


def check(condition, message):
    if not condition:
        raise AssertionError(message)
    REPORT["checks"].append(message)
    unreal.log("SDB_TRANSITION_TEST: " + message)


def run():
    while not EDITOR.get_game_world():
        yield
    world = EDITOR.get_game_world()

    def now():
        return unreal.GameplayStatics.get_time_seconds(world)

    def wait(seconds):
        end = now() + seconds
        while now() < end:
            yield

    yield from wait(4)
    pc = unreal.GameplayStatics.get_player_controller(world, 0)
    pawn = pc.get_controlled_pawn()
    combat = pc.get_editor_property("weapons")
    mesh = next(m for m in pawn.get_components_by_class(unreal.SkeletalMeshComponent) if m.get_name().startswith("SkeletalMesh"))

    def key(name, pressed=True):
        unreal.SDBWeaponEditorLibrary.send_test_key(pc, name, pressed)

    def sample():
        return {bone: mesh.get_socket_transform(bone, unreal.RelativeTransformSpace.RTS_COMPONENT)
                for bone in ("hand_r", "hand_l", "upperarm_r", "upperarm_l")}

    def observe(seconds, label, outgoing=None):
        previous = outgoing or sample()
        previous_time = now()
        start = now()
        max_step = 0
        max_angle = 0
        frames = 0
        while now() - start < seconds:
            yield
            current = sample()
            dt = now() - previous_time
            # Normalize to 60 fps so editor rendering speed doesn't relax the
            # continuity check; look only at entry/exit, not authored fast motion.
            boundary = now() - start < .35 or now() - start > seconds - .65
            for bone, transform in current.items():
                if boundary and dt > .001:
                    step = (transform.translation - previous[bone].translation).length() / (dt * 60)
                    a = transform.rotation
                    b = previous[bone].rotation
                    dot = abs(a.x*b.x + a.y*b.y + a.z*b.z + a.w*b.w)
                    angle = math.degrees(2 * math.acos(min(1, max(-1, dot)))) / (dt * 60)
                    max_step = max(max_step, step)
                    max_angle = max(max_angle, angle)
            previous = current
            previous_time = now()
            frames += 1
        REPORT["transitions"].append({"name": label, "frames": frames,
            "max_boundary_step_cm_at_60fps": max_step, "max_boundary_rotation_degrees_at_60fps": max_angle})
        check(frames > 10, label + " samples live evaluated arm poses")
        check(max_step < 15, f"{label} has no large arm-position jump at entry/exit ({max_step:.2f} cm/60fps frame)")
        check(max_angle < 40, f"{label} has no large arm-rotation jump at entry/exit ({max_angle:.2f} degrees/60fps frame)")

    for selection, name in (("One", "Pistol"), ("Two", "Rifle"), ("Three", "Shotgun")):
        # The neutral camera can orbit the actor without changing carry posture.
        pc.set_control_rotation(unreal.Rotator(pitch=0, yaw=90, roll=0))
        before = sample()
        destination = {"One": 0, "Two": 1, "Three": 2}[selection]
        target_definition = combat.get_editor_property("weapon_definitions")[destination]
        key(selection)
        yield
        key(selection, False)
        yield from observe(target_definition.get_editor_property("equip_animation").get_play_length() + 1.0, name + " draw", before)
        definition = combat.get_definition()
        check(combat.get_editor_property("weapon_state") == unreal.SDBWeaponState.READY, name + " draw returns to ready state")
        if name != "Pistol":
            check(definition.get_editor_property("idle_animation") == definition.get_editor_property("moving_animation"), name + " stationary and moving carry share Jog Lean Center")
            idle = sample()
            idle_relative_hand = unreal.MathLibrary.make_relative_transform(idle["hand_r"], mesh.get_socket_transform("spine_03", unreal.RelativeTransformSpace.RTS_COMPONENT)).translation
            key("W")
            yield from wait(.45)
            moving = sample()
            moving_relative_hand = unreal.MathLibrary.make_relative_transform(moving["hand_r"], mesh.get_socket_transform("spine_03", unreal.RelativeTransformSpace.RTS_COMPONENT)).translation
            check((moving_relative_hand - idle_relative_hand).length() < 2, name + " keeps its torso-relative carry posture when starting movement")
            key("W", False)
            yield from wait(.4)
        key("LeftMouseButton")
        yield
        key("LeftMouseButton", False)
        yield from wait(.7)
        check(combat.get_ammo() < definition.get_editor_property("magazine_size"), name + " can fire before reload")
        # Reload from ADS exercises cancellation of procedural aiming on arms.
        key("RightMouseButton")
        yield from wait(.35)
        before = sample()
        key("R")
        yield
        key("R", False)
        yield from observe(definition.get_editor_property("reload_animation").get_play_length() + .65, name + " ADS-to-reload", before)
        check(combat.get_ammo() == definition.get_editor_property("magazine_size"), name + " reload still refills magazine")
        key("RightMouseButton", False)
        yield from wait(.5)

    # Interrupting a reload with a different weapon must not snap to its first pose.
    key("Two")
    yield
    key("Two", False)
    yield from wait(2.5)
    key("LeftMouseButton")
    yield
    key("LeftMouseButton", False)
    yield from wait(.6)
    key("R")
    yield
    key("R", False)
    yield from wait(.35)
    before = sample()
    key("Three")
    yield
    key("Three", False)
    yield from observe(2.5, "Rifle reload interrupted by shotgun draw", before)
    check(combat.get_editor_property("selected_index") == 2 and combat.get_editor_property("weapon_state") == unreal.SDBWeaponState.READY, "Reload interruption completes the shotgun draw")
    REPORT["passed"] = True


def tick(delta):
    try:
        if time.monotonic() - START > 150:
            raise TimeoutError("Transition PIE test timed out")
        next(TEST)
        return
    except StopIteration:
        unreal.log("SDB_WEAPON_TRANSITIONS_PIE_PASSED")
    except Exception:
        REPORT["error"] = traceback.format_exc()
        unreal.log_error(REPORT["error"])
    if EDITOR.get_game_world():
        pc = unreal.GameplayStatics.get_player_controller(EDITOR.get_game_world(), 0)
        for name in ("One", "Two", "Three", "W", "R", "RightMouseButton", "LeftMouseButton"):
            unreal.SDBWeaponEditorLibrary.send_test_key(pc, name, False)
    unreal.unregister_slate_post_tick_callback(HANDLE)
    (ROOT / ".setup" / "WeaponTransitionsPIE.json").write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    LEVEL.editor_request_end_play()


if LEVEL.is_in_play_in_editor():
    raise RuntimeError("Stop PIE before running the transition test")
LEVEL.load_level("/Game/Maps/L_SDB_Integration")
TEST = run()
HANDLE = unreal.register_slate_post_tick_callback(tick)
LEVEL.editor_request_begin_play()
