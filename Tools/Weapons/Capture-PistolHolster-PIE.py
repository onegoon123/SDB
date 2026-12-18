"""Capture longer draw entry and reverse holster poses in the actual PIE pawn."""
import json
import time
import traceback
from pathlib import Path
import unreal

ROOT = Path(unreal.Paths.project_dir()).resolve().parent
LEVEL = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
EDITOR = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
REPORT = {"passed": False, "images": []}
START = time.monotonic()
unreal.EditorPythonScripting.set_keep_python_script_alive(True)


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
    combat = pc.get_editor_property("weapons")
    def key(name, down=True):
        unreal.SDBWeaponEditorLibrary.send_test_key(pc, name, down)
    def capture(label):
        path = str(ROOT / ".setup" / "PistolHolsterCaptures" / (label+".png"))
        if not unreal.SDBWeaponEditorLibrary.capture_weapon_test_pose(pc, path):
            raise RuntimeError("Could not capture " + label)
        REPORT["images"].append({"name": label, "path": path, "state": str(combat.get_editor_property("weapon_state")), "playback": combat.get_action_playback_time()})
    unreal.GameplayStatics.set_global_time_dilation(world, .25)
    key("One")
    yield
    key("One", False)
    yield from wait(.2)
    capture("Pistol-Draw-Blend-200ms")
    yield from wait(.17)
    capture("Pistol-Draw-Blend-370ms")
    yield from wait(1)
    capture("Pistol-Neutral-Before-Holster")
    key("Q")
    yield
    key("Q", False)
    yield from wait(.15)
    capture("Pistol-Neutral-Holster-Blend")
    while combat.get_action_time() < .08:
        yield
    capture("Pistol-Neutral-Holster-Reverse")
    yield from wait(.7)
    key("One")
    yield
    key("One", False)
    yield from wait(1.1)
    key("RightMouseButton")
    yield from wait(.4)
    capture("Pistol-Before-Holster")
    key("Q")
    yield
    key("Q", False)
    yield from wait(.15)
    capture("Pistol-Holster-Blend")
    while combat.get_action_time() < .06:
        yield
    capture("Pistol-Holster-Reverse-Early")
    while combat.get_editor_property("weapon_state") == unreal.SDBWeaponState.HOLSTERING and combat.get_action_time() < .18:
        yield
    capture("Pistol-Holster-Reverse-Late")
    yield from wait(.6)
    capture("Pistol-Holstered")
    key("RightMouseButton", False)
    unreal.GameplayStatics.set_global_time_dilation(world, 1.)
    REPORT["passed"] = True


def tick(delta):
    try:
        if time.monotonic()-START > 90:
            raise TimeoutError("Pistol holster capture timed out")
        next(TEST)
        return
    except StopIteration:
        unreal.log("SDB_PISTOL_HOLSTER_CAPTURE_PASSED")
    except Exception:
        REPORT["error"] = traceback.format_exc()
        unreal.log_error(REPORT["error"])
    if EDITOR.get_game_world():
        world = EDITOR.get_game_world()
        unreal.GameplayStatics.set_global_time_dilation(world, 1.)
        pc = unreal.GameplayStatics.get_player_controller(world, 0)
        for name in ("Q", "One", "RightMouseButton"):
            unreal.SDBWeaponEditorLibrary.send_test_key(pc, name, False)
    unreal.unregister_slate_post_tick_callback(HANDLE)
    (ROOT / ".setup" / "PistolHolsterCapture.json").write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    LEVEL.editor_request_end_play()


if LEVEL.is_in_play_in_editor():
    raise RuntimeError("Stop PIE before capturing pistol holstering")
LEVEL.load_level("/Game/Maps/L_SDB_Integration")
TEST = run()
HANDLE = unreal.register_slate_post_tick_callback(tick)
LEVEL.editor_request_begin_play()
