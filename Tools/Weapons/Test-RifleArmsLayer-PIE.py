"""Confirm rifle carry only replaces arms and retains evaluated GASP torso."""
import json
import time
import traceback
from pathlib import Path
import unreal

ROOT = Path(unreal.Paths.project_dir()).resolve().parent
LEVEL = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
EDITOR = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
REPORT = {"passed": False, "checks": [], "samples": []}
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
        end = now()+seconds
        while now() < end:
            yield
    yield from wait(4)
    pc = unreal.GameplayStatics.get_player_controller(world, 0)
    pawn = pc.get_controlled_pawn()
    combat = pc.get_editor_property("weapons")
    mesh = next(m for m in pawn.get_components_by_class(unreal.SkeletalMeshComponent) if m.get_name().startswith("SkeletalMesh"))
    overlay = mesh.get_post_process_instance()
    def key(name, down=True):
        unreal.SDBWeaponEditorLibrary.send_test_key(pc, name, down)
    key("Two")
    yield
    key("Two", False)
    yield from wait(3.5)
    check(combat.get_definition().get_editor_property("moving_animation").get_name() == "SDB_MF_Rifle_Jog_Fwd", "Requested MF rifle clip remains assigned")
    check(overlay.is_arms_only_carry(), "Stationary rifle uses only the arm branches")
    check(overlay.get_locomotion_torso_error() < .001, "Stationary pelvis, spine, neck and head match GASP input")
    key("W")
    yield from wait(.5)
    start = now()
    max_error = 0
    start_location = pawn.get_actor_location()
    while now()-start < .7:
        yield
        error = overlay.get_locomotion_torso_error()
        max_error = max(max_error, error)
        REPORT["samples"].append({"time": now()-start, "torso_error": error, "arms_only": overlay.is_arms_only_carry()})
    check((pawn.get_actor_location()-start_location).length() > 20, "GASP locomotion moves the armed pawn")
    check(all(s["arms_only"] for s in REPORT["samples"]), "Moving rifle continuously uses the arm branches")
    check(max_error < .001, f"Moving torso remains the actual GASP pose (error {max_error:.6f})")
    key("W", False)
    key("RightMouseButton")
    yield from wait(.7)
    check(combat.is_aiming() and overlay.get_aim_weight() > .99, "Rifle ADS activates")
    check(not overlay.is_arms_only_carry(), "ADS restores the directional upper-body layer")
    key("RightMouseButton", False)
    yield from wait(.7)
    check(overlay.is_arms_only_carry() and overlay.get_locomotion_torso_error() < .001, "Releasing ADS returns to GASP torso and rifle arms")
    key("LeftMouseButton")
    yield
    key("LeftMouseButton", False)
    yield from wait(.1)
    check(not overlay.is_arms_only_carry() and combat.should_use_aim_pose(), "Firing overrides arms-only carry with aimed firing pose")
    yield from wait(1.2)
    check(overlay.is_arms_only_carry(), "Rifle returns to arms-only carry after firing")
    key("R")
    yield
    key("R", False)
    yield from wait(.2)
    check(combat.get_editor_property("weapon_state") == unreal.SDBWeaponState.RELOADING and not overlay.is_arms_only_carry(), "Reload retains the full upper-body action")
    yield from wait(4)
    check(overlay.is_arms_only_carry() and overlay.get_locomotion_torso_error() < .001, "Reload finishes with preserved GASP torso")
    check(mesh.get_anim_instance().get_class().get_name() == "SandboxCharacter_Mover_ABP_C", "Original GASP AnimBP remains active")
    REPORT["passed"] = True


def tick(delta):
    try:
        if time.monotonic()-START > 90:
            raise TimeoutError("Rifle arms layer test timed out")
        next(TEST)
        return
    except StopIteration:
        unreal.log("SDB_RIFLE_ARMS_LAYER_PIE_PASSED")
    except Exception:
        REPORT["error"] = traceback.format_exc()
        unreal.log_error(REPORT["error"])
    if EDITOR.get_game_world():
        pc = unreal.GameplayStatics.get_player_controller(EDITOR.get_game_world(), 0)
        for name in ("W", "RightMouseButton", "LeftMouseButton"):
            unreal.SDBWeaponEditorLibrary.send_test_key(pc, name, False)
    unreal.unregister_slate_post_tick_callback(HANDLE)
    (ROOT / ".setup" / "RifleArmsLayerPIE.json").write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    LEVEL.editor_request_end_play()


if LEVEL.is_in_play_in_editor():
    raise RuntimeError("Stop PIE before running the rifle arm layer test")
LEVEL.load_level("/Game/Maps/L_SDB_Integration")
TEST = run()
HANDLE = unreal.register_slate_post_tick_callback(tick)
LEVEL.editor_request_begin_play()
