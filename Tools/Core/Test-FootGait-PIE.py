"""Run in the combat arena. Older modules can only preview the GASP gait flags."""

import json
import math
import statistics
import time
import traceback
from pathlib import Path

import unreal as u


LEVEL = u.get_editor_subsystem(u.LevelEditorSubsystem)
EDITOR = u.get_editor_subsystem(u.UnrealEditorSubsystem)
OUT = Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir())).parent / ".setup"
G = u.GameplayStatics
TEST = u.SDBWeaponEditorLibrary
WALK = "WantsToWalk_3_78963B154975E3BDE244A3BE438473E3"
SPRINT = "WantsToSprint_1_840C190D4B23289C5C46E0B5A4C5C936"
GAIT = "Gait_5_13BB29FB446593C2412547A541C4C00B"
REPORT = dict(passed=False, samples={})


def run():
    while not (world := EDITOR.get_game_world()) or G.get_time_seconds(world) < 1:
        yield
    pc = G.get_player_controller(world, 0)
    pawn = pc.get_controlled_pawn()
    mover = pawn.get_component_by_class(u.CharacterMoverComponent)
    for other in G.get_all_actors_of_class(world, u.Pawn):
        if enemy := other.get_component_by_class(u.SDBEnemyComponent):
            enemy.set_component_tick_enabled(False)
            other.get_controller().stop_movement()
    try:
        hold = pc.get_editor_property("SprintHoldSeconds")
    except Exception:
        hold = None
    REPORT.update(native=hold is not None, hold_seconds=hold)
    now = lambda: G.get_time_seconds(world)
    key = lambda name, down: TEST.send_test_key(pc, name, down)
    stick = lambda value: TEST.send_test_axis(pc, "Gamepad_LeftY", u.Vector2D(value, 0))
    start = u.Vector(-1470, -925, 125)

    def wait(seconds, pad=False):
        end = now() + seconds
        while now() < end:
            if pad:
                stick(1)
            yield

    def flags():
        state = pawn.get_editor_property("PlayerInputState")
        return state.get_editor_property(WALK), state.get_editor_property(SPRINT)

    def measure(label, expected, pad=False, capture=False):
        if hold is None:
            state = pawn.get_editor_property("PlayerInputState")
            state.set_editor_property(WALK, expected == 0)
            state.set_editor_property(SPRINT, expected == 2)
            pawn.set_editor_property("PlayerInputState", state)
        yield from wait(.6, pad)
        speeds = []
        end = now() + .3
        while now() < end:
            if pad:
                stick(1)
            velocity = mover.get_velocity()
            speeds.append(math.hypot(velocity.x, velocity.y))
            yield
        gait = pawn.get_editor_property("MoverCustomInputs_PostSim").get_editor_property(GAIT)
        sample = dict(gait=str(gait), cm_s=round(statistics.median(speeds), 1), flags=flags())
        REPORT["samples"][label] = sample
        assert sample["flags"] == (expected == 0, expected == 2) and gait.value == expected, sample
        if capture:
            frame = OUT / f"FootGait-{label}-{time.time_ns()}.png"
            u.SystemLibrary.execute_console_command(world, f"Shot ShowUI -nosuffix filename={frame.as_posix()}", pc)
            while not frame.exists():
                yield
            sample["picture"] = frame.name
        return sample["cm_s"]

    def reposition():
        assert pawn.set_actor_location(start, False, True)
        pc.set_control_rotation(u.Rotator())
        yield from wait(.6)
        assert mover.is_on_ground()

    # The first offscreen Shot can still read the editor viewport.
    warmup = OUT / f"FootGait-warmup-{time.time_ns()}.png"
    u.SystemLibrary.execute_console_command(world, f"Shot ShowUI -nosuffix filename={warmup.as_posix()}", pc)
    while not warmup.exists():
        yield
    for _ in range(12):
        yield
    yield from reposition()
    key("W", True)
    walk = yield from measure("walk", 0, capture=True)
    if hold is not None:
        key("LeftShift", True)
        key("LeftShift", False)
    jog = yield from measure("jog", 1, capture=True)
    if hold is not None:
        key("D", True)
        yield from wait(.1)
        key("D", False)
        yield from wait(.1)
        assert flags() == (False, False), "Releasing only D canceled jogging with W down"
        key("LeftShift", True)
        yield from wait(hold + .1)
    sprint = yield from measure("sprint", 2, capture=True)
    assert 70 < walk < 200 and jog > 1.5 * walk and sprint > 1.12 * jog, REPORT
    if hold is None:
        key("W", False)
        yield from wait(.5)
        yield from reposition()
        yield from measure("stick_walk", 0, pad=True)
        yield from measure("stick_jog", 1, pad=True)
        yield from measure("stick_sprint", 2, pad=True)
        stick(0)
        yield from wait(.4)
        yield from measure("stick_resume", 0, pad=True)
        stick(0)
        REPORT["preview_passed"] = True
        return

    key("W", False)
    yield from wait(.1)
    assert flags() == (True, False), "Stopping with Shift held did not reset the gait"
    key("LeftShift", False)
    yield from reposition()
    key("W", True)
    yield from measure("keyboard_resume", 0)
    key("LeftShift", True)
    yield from wait(hold + .1)
    yield from measure("hold_from_walk", 2)
    key("LeftShift", False)
    yield from measure("release_hold", 0)
    key("W", False)
    yield from wait(.4)
    yield from reposition()
    yield from measure("stick_walk", 0, pad=True)
    for label, expected in (("stick_jog", 1), ("stick_sprint", 2)):
        key("Gamepad_LeftThumbstick", True)
        yield from wait(.08, pad=True)
        key("Gamepad_LeftThumbstick", False)
        yield from measure(label, expected, pad=True)
    stick(0)
    yield from wait(.15)
    assert flags() == (True, False), "Centering the stick did not reset the gait"
    yield from measure("stick_resume", 0, pad=True)
    stick(0)
    REPORT["passed"] = True


def tick(_dt):
    try:
        if time.monotonic() > deadline:
            raise TimeoutError("Foot gait PIE timed out")
        next(scenario)
        return
    except StopIteration:
        pass
    except Exception:
        REPORT["error"] = traceback.format_exc()
        u.log_error(REPORT["error"])
    u.unregister_slate_post_tick_callback(handle)
    (OUT / "FootGaitPIE.json").write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    if LEVEL.is_in_play_in_editor():
        LEVEL.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


assert not LEVEL.is_in_play_in_editor()
assert EDITOR.get_editor_world().get_package().get_name() == "/Game/Maps/L_SDB_CombatArena"
OUT.mkdir(exist_ok=True)
deadline = time.monotonic() + 120
u.EditorPythonScripting.set_keep_python_script_alive(True)
scenario = run()
handle = u.register_slate_post_tick_callback(tick)
LEVEL.editor_request_begin_play()
