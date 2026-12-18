"""Unattended Standalone or PIE smoke test starting on /Engine/Maps/Entry."""
import json
from pathlib import Path
import time
import traceback

import unreal as u


flags = u.SystemLibrary.get_command_line().lower().split()
assert "-unattended" in flags and "-renderoffscreen" in flags
standalone = "-game" in flags
root = Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir())).parent
folder = "Settings" if "-sdbsettings" in flags else "FrontEnd"
demo = "-sdbdemotest" in flags
if demo:
    folder = "DemoAudio" if "-sdbdriveaudio" in flags else "Demo"
if "-sdbfeedbackbuild" in flags:
    folder = "Feedback" if "-sdbfeedbacktest" in flags else "FeedbackDemo"
if "-sdbpedestriantest" in flags:
    folder = "CityImpact"
if "-sdbeventstest" in flags:
    folder = "Events"
if "-sdbstreettest" in flags:
    folder = "Street"
if "-sdbtasertest" in flags:
    folder = "CityTaser"
if "-sdbglasstest" in flags:
    folder = "Glass"
if "-sdbraidtest" in flags:
    folder = "RaidResponse"
out = root / ".setup" / folder / ("Standalone" if standalone else "PIE")
if "-sdbreload" in flags:
    out = out.parent / "Reload"
elif "-sdbsaveonly" in flags:
    out = out.parent / "Save"
out.mkdir(parents=True, exist_ok=True)
report = {"passed": False}
entry = "/Engine/Maps/Entry"
hanbit = "/Game/Maps/L_SDB_HanbitOpenWorld"
if not standalone:
    editor = u.get_editor_subsystem(u.UnrealEditorSubsystem)
    level = u.get_editor_subsystem(u.LevelEditorSubsystem)
    assert not level.is_in_play_in_editor()
    assert editor.get_editor_world().get_package().get_name() == entry


def world(path):
    if standalone:
        return u.find_object(None, path + "." + path.split("/")[-1])
    current = editor.get_game_world()
    if current and current.get_name().endswith(path.split("/")[-1]):
        return current


def run():
    if not standalone:
        if demo:
            u.SystemLibrary.execute_console_command(editor.get_editor_world(), "LevelEditor.ToggleImmersive")
            ready = time.monotonic() + 2
            while time.monotonic() < ready:
                yield
        level.editor_request_begin_play()
    while not (title := world(entry)) or u.GameplayStatics.get_time_seconds(title) < 1:
        yield
    assert u.GameplayStatics.get_game_mode(title).get_class().get_name() == "SDBTitleGameMode"

    def shot(game, name):
        path = out / (name + ".png")
        u.SystemLibrary.execute_console_command(game, f"Shot ShowUI -nosuffix filename={path.as_posix()}")

    def key(name, target=None):
        u.SystemLibrary.execute_console_command(target or title, "sdb.TestTitleKey " + name)

    groups = "ViewDistance AntiAliasing Shadow GlobalIllumination Reflection PostProcess Texture Effects Foliage Shading Landscape"
    report["groups"] = {g: u.SystemLibrary.get_console_variable_int_value(f"sg.{g}Quality") for g in groups.split()}
    report["display"] = {g: u.SystemLibrary.get_console_variable_float_value(g) for g in
                         ["r.ScreenPercentage", "r.AntiAliasingMethod", "r.VSync", "t.MaxFPS"]}
    shot(title, "Title")
    yield
    yield
    settings = "-sdbsettings" in flags
    reload = "-sdbreload" in flags
    if settings or reload:
        key("Down")
        key("Enter")
        yield
        yield
        shot(title, "Display")
        yield
        yield
        if reload:
            assert report["groups"]["Shadow"] == 1 and report["display"]["r.ScreenPercentage"] == 80, report
            saved = u.GameplayStatics.load_game_from_slot("SDBSettings_Automation", 0)
            values = {str(k): v for k, v in saved.get_editor_property("options").items()}
            report["restored"] = values
            assert values["Volume"] == 85 and values["Mouse"] == 105 and values["Invert"] == 1, values
            key("E")
            yield
            shot(title, "Restored")
            yield
            yield
            report["passed"] = True
            return
        if "-sdbpreview" in flags:
            key("Left")
            key("F")
            yield
            yield
            shot(title, "VideoConfirm")
            yield
            wait = time.monotonic() + 16
            while time.monotonic() < wait:
                yield
            shot(title, "Rollback")
            yield
            yield
        key("Down")
        key("Down")
        key("Right")
        key("Gamepad_RightShoulder")
        key("Down")
        key("Down")
        key("Left")
        yield
        shot(title, "Graphics")
        yield
        yield
        key("E")
        for _ in range(3):
            key("Left")
        key("Down")
        key("Right")
        yield
        shot(title, "Audio")
        yield
        yield
        key("E")
        key("Right")
        key("Down")
        key("Down")
        key("Right")
        key("Gamepad_FaceButton_Left")
        yield
        yield
        shot(title, "Controls")
        yield
        report["changed_shadow"] = u.SystemLibrary.get_console_variable_int_value("sg.ShadowQuality")
        report["changed_scale"] = u.SystemLibrary.get_console_variable_float_value("r.ScreenPercentage")
        assert report["changed_shadow"] == 1 and report["changed_scale"] == 80, report
        if "-sdbsaveonly" in flags:
            report["passed"] = True
            return
        key("Left")
        key("Gamepad_FaceButton_Right")
        yield
        shot(title, "Discard")
        yield
        key("Right")
        key("Enter")
        yield
        yield
        key("Enter")
        yield
        yield
        key("R")
        key("F")
        yield
        yield
        key("Gamepad_FaceButton_Right")
        yield
        yield
        assert u.SystemLibrary.get_console_variable_int_value("sg.ShadowQuality") == 2
        assert u.SystemLibrary.get_console_variable_float_value("r.ScreenPercentage") == 75
        key("Up")
        yield
    key("Gamepad_DPad_Right")
    key("Gamepad_DPad_Down")
    key("Gamepad_FaceButton_Bottom")
    yield
    shot(title, "Confirm")
    yield
    yield
    key("Gamepad_FaceButton_Right")
    key("Enter")
    yield
    shot(title, "Loading")
    title = None
    for _ in range(600):
        yield
        if world(hanbit):
            break
    game = world(hanbit)
    assert game, "Title did not open Hanbit"
    shot(game, "Streaming")
    now = lambda: u.GameplayStatics.get_time_seconds(game)
    while now() < 5 or not (pawn := u.GameplayStatics.get_player_pawn(game, 0)):
        yield
    if demo:
        import runpy
        if "-sdbtasertest" in flags:
            with (root/".setup/Logs/CityTaser.log").open("rb") as log:
                tail = b""
                while b"Hanbit loading removed: inputIgnored=0" not in tail:
                    yield
                    tail = tail[-128:] + log.read()
            probe = runpy.run_path(str(root/"Tools/Characters/Test-Taser-PIE.py"))["exercise"]
            yield from probe(game, u.GameplayStatics.get_player_controller(game,0), pawn,
                             report, lambda name: shot(game,name), city=True)
            return
        script = "Test-Feedback.py" if "-sdbfeedbacktest" in flags else "Test-Demo.py"
        if "-sdbpedestriantest" in flags:
            script = "Test-CityImpact.py"
        if "-sdbeventstest" in flags:
            script = "Test-CityEvents.py"
        if "-sdbstreettest" in flags:
            script = "Test-Street.py"
        if "-sdbraidtest" in flags:
            script = "Test-RaidResponse.py"
        probe = runpy.run_path(str(root / "Tools/Core" / script))["play"]
        yield from probe(game, pawn, now, key, shot, report, root)
        report["passed"] = True
        return
    if settings:
        key("F10", game)
        yield
        yield
        assert u.GameplayStatics.is_game_paused(game)
        key("E", game)
        key("E", game)
        key("Down", game)
        key("Right", game)
        key("F", game)
        yield
        shot(game, "InGameSettings")
        yield
        yield
        key("Gamepad_FaceButton_Right", game)
        yield
        yield
        assert not u.GameplayStatics.is_game_paused(game)
        report["resumed"] = True
    shot(game, "Game")
    origin = pawn.get_actor_location()
    u.SystemLibrary.execute_console_command(game, "Input.+key W")
    finish = now() + 1.35
    while now() < finish:
        yield
    u.SystemLibrary.execute_console_command(game, "Input.-key W")
    delta = pawn.get_actor_location() - origin
    report["movement_cm"] = round((delta.x**2 + delta.y**2)**.5, 1)
    assert report["movement_cm"] > 20, report
    assert set(report["groups"].values()) == {2}, report
    report["passed"] = True


def tick(dt):
    try:
        if time.monotonic() > deadline:
            raise TimeoutError("Title test timed out")
        next(scenario)
        return
    except StopIteration:
        pass
    except Exception:
        report["error"] = traceback.format_exc()
        u.log_error(report["error"])
    u.unregister_slate_post_tick_callback(handle)
    (out / "Result.json").write_text(json.dumps(report, indent=2))
    if standalone:
        u.SystemLibrary.execute_console_command(world(hanbit) or world(entry), "quit")
    else:
        if level.is_in_play_in_editor():
            level.editor_request_end_play()
        u.EditorPythonScripting.set_keep_python_script_alive(False)


deadline = time.monotonic() + (480 if demo else 150)
if not standalone:
    u.EditorPythonScripting.set_keep_python_script_alive(True)
scenario = run()
handle = u.register_slate_post_tick_callback(tick)
