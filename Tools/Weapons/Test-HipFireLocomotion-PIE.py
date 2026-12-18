"""Compare real Mover/AnimBP locomotion during hip-fire against ADS movement."""
import json
import time
import traceback
from pathlib import Path
import unreal

ROOT = Path(unreal.Paths.project_dir()).resolve().parent
LEVEL = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
EDITOR = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
REPORT = {"passed": False, "checks": [], "cases": []}
START = time.monotonic()
unreal.EditorPythonScripting.set_keep_python_script_alive(True)


def check(ok, message):
    if not ok:
        raise AssertionError(message)
    REPORT["checks"].append(message)
    unreal.log("SDB_HIP_FIRE_LOCOMOTION_TEST: " + message)


def run():
    while not EDITOR.get_game_world():
        yield
    world = EDITOR.get_game_world()
    def now():
        return unreal.GameplayStatics.get_time_seconds(world)
    def wait(seconds):
        end = now()+seconds
        while now() < end:
            yield
    yield from wait(4)
    pc = unreal.GameplayStatics.get_player_controller(world, 0)
    pawn = pc.get_controlled_pawn()
    combat = pc.get_editor_property("weapons")
    mesh = next(m for m in pawn.get_components_by_class(unreal.SkeletalMeshComponent) if m.get_name().startswith("SkeletalMesh"))
    def key(name, down=True):
        unreal.SDBWeaponEditorLibrary.send_test_key(pc, name, down)
    def sample():
        inputs = pawn.get_editor_property("MoverCustomInputs_PostSim")
        player_inputs = pawn.get_editor_property("PlayerInputState")
        return {
            "rotation_mode": str(inputs.get_editor_property("RotationMode_11_A4BE1D7943913AA41D3A5BB9A6A7B0A9")),
            "gait": str(inputs.get_editor_property("Gait_5_13BB29FB446593C2412547A541C4C00B")),
            "direction": str(inputs.get_editor_property("MovementDirection_2_19B243824010A37C0D54A7A28A5C6EFA")),
            "animation_rotation_mode": str(mesh.get_anim_instance().get_editor_property("RotationMode")),
            "wants_to_aim": player_inputs.get_editor_property("WantsToAim_7_3A4AA0AA4DE529A3B213E68BECD246F8"),
        }
    def release_fire_pose():
        deadline = now()+4
        while combat.should_use_aim_pose():
            if now() > deadline:
                raise TimeoutError("Hip-fire aim locomotion did not release")
            yield
        yield from wait(.15)
    def wait_for_shot(shots):
        deadline = now()+3
        while combat.get_editor_property("shots_fired") == shots:
            if now() > deadline:
                raise TimeoutError("Hip-fire posture never became ready")
            yield
        yield from wait(.1)

    for index, weapon in enumerate(("Pistol", "Rifle", "Shotgun")):
        combat.equip_weapon(index)
        deadline = now()+6
        while combat.get_editor_property("weapon_state") != unreal.SDBWeaponState.READY:
            if now() > deadline:
                raise TimeoutError("Weapon did not equip")
            yield
        pc.set_control_rotation(unreal.Rotator(pitch=0, yaw=90, roll=0))
        yield from wait(.7)
        for direction in ("W", "A", "S", "D"):
            label = weapon + " " + direction
            key(direction)
            key("RightMouseButton")
            yield from wait(.4)
            ads = sample()
            key("RightMouseButton", False)
            yield from wait(.6)
            relaxed = sample()
            before = pawn.get_actor_location()
            shots = combat.get_editor_property("shots_fired")
            key("LeftMouseButton")
            yield
            key("LeftMouseButton", False)
            yield from wait_for_shot(shots)
            firing = sample()
            REPORT["cases"].append({"weapon": weapon, "direction": direction, "ads": ads, "relaxed": relaxed, "firing": firing})
            check(combat.get_editor_property("shots_fired") > shots, label + " fires without holding ADS")
            check(not combat.is_aiming() and not firing["wants_to_aim"], label + " preserves the real released aim input")
            check(firing["rotation_mode"] == ads["rotation_mode"] and firing["rotation_mode"] != relaxed["rotation_mode"],
                  label + " uses ADS locomotion in the actual Mover custom inputs")
            check(firing["gait"] == ads["gait"] and firing["direction"] == ads["direction"],
                  label + " matches ADS gait and directional movement selection")
            check(firing["animation_rotation_mode"] == ads["animation_rotation_mode"],
                  label + " passes ADS locomotion mode to the live GASP AnimBP")
            check((pawn.get_actor_location()-before).length() > 5, label + " continues moving while firing")
            yield from release_fire_pose()
            check(sample()["rotation_mode"] == relaxed["rotation_mode"], label + " restores ordinary movement after the fire pose")
            key(direction, False)
            yield from wait(.15)

        yield from wait(.3)
        key("D")
        shots = combat.get_editor_property("shots_fired")
        key("Gamepad_RightTrigger")
        yield
        key("Gamepad_RightTrigger", False)
        yield from wait_for_shot(shots)
        gamepad = sample()
        check(combat.get_editor_property("shots_fired") > shots and not combat.is_aiming(), weapon + " supports gamepad hip-fire without ADS")
        check(gamepad["rotation_mode"] == ads["rotation_mode"] and not gamepad["wants_to_aim"],
              weapon + " gamepad hip-fire selects ADS locomotion without latching aim input")
        yield from release_fire_pose()
        if weapon == "Rifle":
            key("LeftMouseButton")
            yield from wait(.8)
            check(combat.should_use_aim_pose() and sample()["rotation_mode"] == ads["rotation_mode"],
                  "Continuous rifle fire keeps ADS locomotion beyond the single-shot hold time")
            key("LeftMouseButton", False)
            yield from release_fire_pose()
        key("D", False)
        yield from wait(.2)
    check(mesh.get_anim_instance().get_class().get_name() == "SandboxCharacter_Mover_ABP_C", "Original GASP locomotion AnimBP remains active")
    REPORT["passed"] = True


def tick(delta):
    try:
        if time.monotonic()-START > 180:
            raise TimeoutError("Hip-fire locomotion test timed out")
        next(TEST)
        return
    except StopIteration:
        unreal.log("SDB_HIP_FIRE_LOCOMOTION_PIE_PASSED")
    except Exception:
        REPORT["error"] = traceback.format_exc()
        unreal.log_error(REPORT["error"])
    if EDITOR.get_game_world():
        pc = unreal.GameplayStatics.get_player_controller(EDITOR.get_game_world(), 0)
        for name in ("W", "A", "S", "D", "LeftMouseButton", "RightMouseButton", "Gamepad_RightTrigger"):
            unreal.SDBWeaponEditorLibrary.send_test_key(pc, name, False)
    unreal.unregister_slate_post_tick_callback(HANDLE)
    output = Path(globals().get("REPORT_PATH_OVERRIDE", ROOT / ".setup/HipFireLocomotionPIE.json"))
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    LEVEL.editor_request_end_play()


if LEVEL.is_in_play_in_editor():
    raise RuntimeError("Stop PIE before running hip-fire locomotion validation")
if not globals().get("REUSE_CURRENT_LEVEL", False):
    LEVEL.load_level("/Game/Maps/L_SDB_Integration")
TEST = run()
HANDLE = unreal.register_slate_post_tick_callback(tick)
LEVEL.editor_request_begin_play()
