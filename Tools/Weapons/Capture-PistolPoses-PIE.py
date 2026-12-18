"""Capture actual PIE arm transitions without changing the player's camera."""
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
        until = now()+seconds
        while now() < until:
            yield
    yield from wait(4)
    pc = unreal.GameplayStatics.get_player_controller(world, 0)
    def key(name, down=True):
        unreal.SDBWeaponEditorLibrary.send_test_key(pc, name, down)
    def capture(name):
        path = str(ROOT / ".setup" / "PoseCaptures" / (name+".png"))
        if not unreal.SDBWeaponEditorLibrary.capture_weapon_test_pose(pc, path):
            raise RuntimeError("Could not capture actual pose: " + name)
        REPORT["images"].append({"name": name, "path": path})
    key("One")
    yield
    key("One", False)
    yield from wait(3)
    pc.set_control_rotation(unreal.Rotator(pitch=0, yaw=0, roll=0))
    unreal.GameplayStatics.set_global_time_dilation(world, .2)
    capture("Pistol-Relaxed")
    start = now()
    key("LeftMouseButton")
    yield
    key("LeftMouseButton", False)
    for at, label in ((.07, "Pistol-Entry-070ms"), (.15, "Pistol-Entry-150ms"), (.28, "Pistol-Firing-280ms")):
        while now()-start < at:
            yield
        capture(label)
    yield from wait(1)
    key("RightMouseButton")
    yield from wait(.4)
    capture("Pistol-ADS")
    key("LeftMouseButton")
    yield
    key("LeftMouseButton", False)
    yield from wait(.08)
    capture("Pistol-ADS-Recoil")
    key("RightMouseButton", False)
    unreal.GameplayStatics.set_global_time_dilation(world, 1.)
    REPORT["passed"] = True


def tick(delta):
    try:
        if time.monotonic()-START > 90:
            raise TimeoutError("Pose capture timed out")
        next(TEST)
        return
    except StopIteration:
        unreal.log("SDB_PISTOL_POSE_CAPTURE_PASSED")
    except Exception:
        REPORT["error"] = traceback.format_exc()
        unreal.log_error(REPORT["error"])
    if EDITOR.get_game_world():
        world = EDITOR.get_game_world()
        unreal.GameplayStatics.set_global_time_dilation(world, 1.)
        pc = unreal.GameplayStatics.get_player_controller(world, 0)
        for name in ("RightMouseButton", "LeftMouseButton"):
            unreal.SDBWeaponEditorLibrary.send_test_key(pc, name, False)
    unreal.unregister_slate_post_tick_callback(HANDLE)
    (ROOT / ".setup" / "PistolPoseCapture.json").write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    LEVEL.editor_request_end_play()


if LEVEL.is_in_play_in_editor():
    raise RuntimeError("Stop PIE before capturing weapon poses")
LEVEL.load_level("/Game/Maps/L_SDB_Integration")
TEST = run()
HANDLE = unreal.register_slate_post_tick_callback(tick)
LEVEL.editor_request_begin_play()
