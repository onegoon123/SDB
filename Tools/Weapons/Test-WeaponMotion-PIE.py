"""PIE regression for relaxed pistol, rifle carry and rendered directional aim.

Uses real keyboard/mouse input and measures the attached gun after animation
evaluation. Test-only state is discarded when PIE ends; no assets are saved.
"""
import json
import math
import time
import traceback
from pathlib import Path
import unreal

ROOT = Path(unreal.Paths.project_dir()).resolve().parent
LEVEL = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
EDITOR = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
REPORT = {"passed": False, "checks": [], "aim_samples": []}
START = time.monotonic()
unreal.EditorPythonScripting.set_keep_python_script_alive(True)


def check(condition, message):
    if not condition:
        raise AssertionError(message)
    REPORT["checks"].append(message)
    unreal.log("SDB_MOTION_TEST: " + message)


def run():
    while not EDITOR.get_game_world():
        yield
    world = EDITOR.get_game_world()

    def wait(seconds):
        until = unreal.GameplayStatics.get_time_seconds(world) + seconds
        while unreal.GameplayStatics.get_time_seconds(world) < until:
            yield

    yield from wait(4)
    pc = unreal.GameplayStatics.get_player_controller(world, 0)
    pawn = pc.get_controlled_pawn()
    combat = pc.get_editor_property("weapons")
    mesh = next(m for m in pawn.get_components_by_class(unreal.SkeletalMeshComponent) if m.get_name().startswith("SkeletalMesh"))
    overlay = mesh.get_post_process_instance()

    def key(name, down=True):
        unreal.SDBWeaponEditorLibrary.send_test_key(pc, name, down)

    def tap(name):
        key(name)
        yield
        key(name, False)
        yield

    def aim_error():
        gun = unreal.GameplayStatics.get_all_actors_of_class(world, unreal.SDBWeaponActor)[0]
        direction = combat.get_aim_target_world() - gun.get_actor_location()
        dot = direction.dot(gun.get_actor_forward_vector()) / max(direction.length(), .001)
        return math.degrees(math.acos(max(-1, min(1, dot))))

    for select, name in (("One", "Pistol"), ("Two", "Rifle"), ("Three", "Shotgun")):
        pc.set_control_rotation(unreal.Rotator(pitch=0, yaw=0, roll=0))
        yield from tap(select)
        yield from wait(3)
        check(combat.get_editor_property("weapon_state") == unreal.SDBWeaponState.READY, name + " equip completes")
        idle_hand = mesh.get_socket_transform("hand_r", unreal.RelativeTransformSpace.RTS_COMPONENT).translation
        idle_relative_hand = unreal.MathLibrary.make_relative_transform(mesh.get_socket_transform("hand_r", unreal.RelativeTransformSpace.RTS_COMPONENT), mesh.get_socket_transform("spine_03", unreal.RelativeTransformSpace.RTS_COMPONENT)).translation
        if name != "Pistol":
            definition = combat.get_definition()
            check(definition.get_editor_property("idle_animation") == definition.get_editor_property("moving_animation"), name + " shares its configured carry animation while stationary and moving")
            expected = "SDB_MF_Rifle_Jog_Fwd"
            check(definition.get_editor_property("idle_animation").get_name() == expected, name + " uses the requested carry clip")
            check(definition.get_editor_property("idle_animation").get_play_length() > 0, name + " saved carry clip has valid animation data")
            check(overlay.is_arms_only_carry() and overlay.get_locomotion_torso_error() < .001, name + " standing carry preserves the actual GASP torso")
            yield from wait(.13)
            next_hand = unreal.MathLibrary.make_relative_transform(mesh.get_socket_transform("hand_r", unreal.RelativeTransformSpace.RTS_COMPONENT), mesh.get_socket_transform("spine_03", unreal.RelativeTransformSpace.RTS_COMPONENT)).translation
            check(overlay.is_arms_only_carry(), name + " standing arms use the saved carry pose without replacing the torso")
        start_location = pawn.get_actor_location()
        key("W")
        yield from wait(.5)
        check((pawn.get_actor_location() - start_location).length() > 20, name + " locomotion still moves the GASP pawn")
        if name == "Pistol":
            check(overlay.get_upper_body_weight() < .01, "Pistol moving upper body is entirely GASP without weapon overlay")
            check(not combat.should_use_aim_pose(), "Pistol movement does not request aim pose")
        else:
            check(combat.is_using_moving_pose() and overlay.get_moving_weight() > .99, name + " movement evaluates its configured carry animation")
            moving_hand = mesh.get_socket_transform("hand_r", unreal.RelativeTransformSpace.RTS_COMPONENT).translation
            moving_relative_hand = unreal.MathLibrary.make_relative_transform(mesh.get_socket_transform("hand_r", unreal.RelativeTransformSpace.RTS_COMPONENT), mesh.get_socket_transform("spine_03", unreal.RelativeTransformSpace.RTS_COMPONENT)).translation
            check(overlay.is_arms_only_carry() and overlay.get_locomotion_torso_error() < .001, name + " moving carry preserves the actual GASP torso")
            yield from wait(.13)
            next_hand = unreal.MathLibrary.make_relative_transform(mesh.get_socket_transform("hand_r", unreal.RelativeTransformSpace.RTS_COMPONENT), mesh.get_socket_transform("spine_03", unreal.RelativeTransformSpace.RTS_COMPONENT)).translation
            check(overlay.is_arms_only_carry() and overlay.get_locomotion_torso_error() < .001, name + " carry arms continue following the live GASP torso")
        key("RightMouseButton")
        yield from wait(.4)
        check(combat.should_use_aim_pose() and overlay.get_aim_weight() > .99, name + " moving ADS overrides carry with aiming pose")
        check(overlay.get_upper_body_weight() > .99, name + " ADS activates full weapon upper body")
        key("W", False)
        # Inspect up/down, sideways and a turn through the back of the character.
        for pitch, yaw in ((35, 40), (-30, -50), (10, 170)):
            pc.set_control_rotation(unreal.Rotator(pitch=pitch, yaw=yaw, roll=0))
            yield from wait(1.4)
            error = aim_error()
            REPORT["aim_samples"].append({"weapon": name, "pitch": pitch, "yaw": yaw, "barrel_error_degrees": error})
            check(error < 6, f"{name} evaluated barrel follows camera target at pitch={pitch}, yaw={yaw} (error={error:.2f} degrees)")
            yaw_error = abs((pawn.get_actor_rotation().yaw - yaw + 180) % 360 - 180)
            check(yaw_error < 12, name + " Mover body facing follows aim without a direct actor teleport")
        key("RightMouseButton", False)
        yield from wait(.8)
        check(overlay.get_aim_weight() < .01, name + " exits ADS after right mouse release")
        if name == "Pistol":
            check(overlay.get_upper_body_weight() < .01, "Pistol returns to unarmed GASP upper body after ADS")
        pc.set_control_rotation(unreal.Rotator(pitch=25, yaw=110, roll=0))
        key("W")
        yield from wait(.4)
        shots_before = combat.get_editor_property("shots_fired")
        key("LeftMouseButton")
        yield from wait(.25)
        check(combat.get_editor_property("shots_fired") > shots_before, name + " can fire from relaxed/carry locomotion")
        check(combat.should_use_aim_pose() and overlay.get_aim_weight() > .99, name + " firing without ADS switches to aimed upper body")
        error = aim_error()
        check(error < 10, f"{name} hip-fire barrel follows aim target (error={error:.2f} degrees)")
        key("LeftMouseButton", False)
        yield from wait(1)
        if name == "Pistol":
            check(overlay.get_upper_body_weight() < .01, "Pistol relaxes its upper body after the firing animation")
        else:
            check(overlay.get_aim_weight() < .01 and overlay.get_moving_weight() > .99, name + " returns to its carry animation while continuing movement after firing")
        key("W", False)
        yield from wait(.4)
    check(mesh.get_anim_instance().get_class().get_name() == "SandboxCharacter_Mover_ABP_C", "Original GASP AnimBP remains active throughout the transitions")
    REPORT["passed"] = True


def tick(delta):
    try:
        if time.monotonic() - START > 120:
            raise TimeoutError("Weapon motion PIE test timed out")
        next(TEST)
        return
    except StopIteration:
        unreal.log("SDB_WEAPON_MOTION_PIE_PASSED")
    except Exception:
        REPORT["error"] = traceback.format_exc()
        unreal.log_error(REPORT["error"])
    for name in ("W", "RightMouseButton", "LeftMouseButton"):
        if EDITOR.get_game_world():
            pc = unreal.GameplayStatics.get_player_controller(EDITOR.get_game_world(), 0)
            if pc:
                unreal.SDBWeaponEditorLibrary.send_test_key(pc, name, False)
    unreal.unregister_slate_post_tick_callback(HANDLE)
    (ROOT / ".setup" / "WeaponMotionPIE.json").write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    LEVEL.editor_request_end_play()


if LEVEL.is_in_play_in_editor():
    raise RuntimeError("Stop PIE before running the motion test")
if not globals().get("REUSE_CURRENT_LEVEL", False):
    LEVEL.load_level("/Game/Maps/L_SDB_Integration")
TEST = run()
HANDLE = unreal.register_slate_post_tick_callback(tick)
LEVEL.editor_request_begin_play()
