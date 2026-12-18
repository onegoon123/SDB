"""Check project references and the benchmark action in a dedicated Integration PIE process."""
import json
from pathlib import Path
import runpy
import time
import traceback

import unreal as u


root = Path(u.Paths.project_dir()).resolve().parent
out = root / ".setup/Benchmarks/PIE"
out.mkdir(parents=True, exist_ok=True)
editor = u.get_editor_subsystem(u.UnrealEditorSubsystem)
level = u.get_editor_subsystem(u.LevelEditorSubsystem)
assert "-renderoffscreen" in u.SystemLibrary.get_command_line().lower()
assert not editor.get_game_world()
assert editor.get_editor_world().get_package().get_name() == "/Game/Maps/L_SDB_Integration"
high = runpy.run_path(str(root/"Tools/World/HanbitCity/P75/Quality.py"))["high"]
report = {"passed": False}


def test():
    report["editor"] = high(editor.get_editor_world())
    runpy.run_path(str(root/"Tools/Core/Check-Editor.py"))
    report["references"] = True
    level.editor_request_begin_play()
    while not (world := editor.get_game_world()) or u.GameplayStatics.get_time_seconds(world) < 2:
        yield
    report["game"] = high(world)
    pc = u.GameplayStatics.get_player_controller(world, 0)
    pawn = pc.get_controlled_pawn()
    assert pawn
    for key in ("F10", "E", "B"):
        u.SystemLibrary.execute_console_command(world, "sdb.TestTitleKey " + key)
        yield
        yield
    assert u.GameplayStatics.is_game_paused(world)
    u.SystemLibrary.execute_console_command(world, f"Shot ShowUI -nosuffix filename={(out/'Graphics.png').as_posix()}")
    for _ in range(5):
        yield
    u.SystemLibrary.execute_console_command(world, "sdb.TestTitleKey Escape")
    for _ in range(10):
        yield
    assert not u.GameplayStatics.is_game_paused(world) and pc.get_controlled_pawn() == pawn
    report["passed"] = True


def tick(dt):
    try:
        assert time.monotonic() < deadline
        next(scenario)
        return
    except StopIteration:
        pass
    except Exception:
        report["error"] = traceback.format_exc()
    u.unregister_slate_post_tick_callback(handle)
    (out/"Result.json").write_text(json.dumps(report, indent=2))
    if editor.get_game_world():
        level.editor_request_end_play()

    def after(_):
        if editor.get_game_world():
            return
        u.unregister_slate_post_tick_callback(cleanup)
        utils = u.EditorLoadingAndSavingUtils
        if not (utils.get_dirty_map_packages() or utils.get_dirty_content_packages()):
            u.EditorPythonScripting.set_keep_python_script_alive(False)

    cleanup = u.register_slate_post_tick_callback(after)


scenario = test()
deadline = time.monotonic()+180
u.EditorPythonScripting.set_keep_python_script_alive(True)
handle = u.register_slate_post_tick_callback(tick)
