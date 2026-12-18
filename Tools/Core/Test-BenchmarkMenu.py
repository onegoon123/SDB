"""Visual smoke test. Screenshots perturb timing, so never use this run as a baseline."""
import json
from pathlib import Path
import time
import traceback
import unreal as u

flags = u.SystemLibrary.get_command_line().lower().split()
assert {"-game", "-unattended", "-renderoffscreen", "-nowrite"} <= set(flags)
assert "-sdbbenchmark" not in flags
out = Path(u.Paths.convert_relative_path_to_full(u.Paths.project_saved_dir())) / "MenuTest"
out.mkdir(parents=True, exist_ok=True)
entry = "/Engine/Maps/Entry.Entry"
hanbit = "/Game/Maps/L_SDB_HanbitOpenWorld.L_SDB_HanbitOpenWorld"
report = {"passed": False}
find = lambda name: u.find_object(None, name)
cmd = u.SystemLibrary.execute_console_command


def keys(world, *names):
    for name in names:
        cmd(world, "sdb.TestTitleKey " + name)
        yield
        yield


def capture(world, name):
    path = out / (name + ".png")
    cmd(world, f"Shot ShowUI -nosuffix filename={path.as_posix()}")
    for _ in range(4):
        yield


def test():
    while not (world := find(entry)) or u.GameplayStatics.get_time_seconds(world) < 1:
        yield
    yield from keys(world, "Down", "Enter", "E")
    yield from capture(world, "Graphics")
    yield from keys(world, "Left", "B")
    yield from capture(world, "Unapplied")
    yield from keys(world, "Right", "B")
    yield from capture(world, "Prompt")
    yield from keys(world, "Escape", "Gamepad_LeftThumbstick", "Gamepad_DPad_Right", "Gamepad_FaceButton_Bottom")
    world = None
    while not (game := find(hanbit)) or u.GameplayStatics.get_time_seconds(game) < 2:
        yield
    clock = u.SDBHanbitTimeSubsystem.for_world(u.GameplayStatics.get_player_controller(game, 0))
    while clock.weather != u.SDBWeather.RAIN:
        yield
    start = time.monotonic()
    while time.monotonic()-start < 15:
        yield
    yield from capture(game, "Rain")
    while clock.weather == u.SDBWeather.RAIN:
        yield
    clock = None
    start = time.monotonic()
    for second, label in [(21, "Dispatch"), (33, "Combat"), (38, "CombatEnd")]:
        while time.monotonic()-start < second and find(hanbit):
            yield
        if not find(hanbit):
            break
        yield from capture(game, label)
    game = None
    while not (world := find(entry)) or u.GameplayStatics.get_time_seconds(world) < 1:
        yield
    yield from capture(world, "Results")
    yield from keys(world, "Enter")
    yield from capture(world, "Returned")
    assert len(list((out.parent/"Benchmarks").glob("*.json"))) == 1
    yield from keys(world, "B", "Right", "Enter")
    world = None
    while not (game := find(hanbit)) or u.GameplayStatics.get_time_seconds(game) < 2:
        yield
    yield from keys(game, "Gamepad_FaceButton_Right")
    game = None
    while not (world := find(entry)) or u.GameplayStatics.get_time_seconds(world) < 1:
        yield
    yield from capture(world, "Cancelled")
    assert len(list((out.parent/"Benchmarks").glob("*.json"))) == 1
    yield from keys(world, "Escape")
    report["passed"] = True


def tick(dt):
    try:
        assert time.monotonic() < deadline, "Menu test timed out"
        next(scenario)
        return
    except StopIteration:
        pass
    except Exception:
        report["error"] = traceback.format_exc()
        u.log_error(report["error"])
    u.unregister_slate_post_tick_callback(handle)
    (out/"Menu.json").write_text(json.dumps(report))
    cmd(find(hanbit) or find(entry), "quit")


deadline = time.monotonic()+335
scenario = test()
handle = u.register_slate_post_tick_callback(tick)
