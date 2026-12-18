"""Measure actual Mover speed and camera FOV in CombatArena with and without aim input."""
import json
from pathlib import Path
import time
import traceback
import unreal as u

G = u.GameplayStatics
EDITOR = u.get_editor_subsystem(u.UnrealEditorSubsystem)
LEVEL = u.get_editor_subsystem(u.LevelEditorSubsystem)
OUT = Path(u.Paths.project_dir()).resolve().parent / ".setup"
BASELINE = globals().get("BASELINE", False)
NAME = "AimWalkBefore" if BASELINE else "AimWalk"
REPORT = {"passed": False, "samples": {}}
GAIT = "Gait_5_13BB29FB446593C2412547A541C4C00B"


def run():
    perf = u.get_default_object(u.load_class(None, "/Script/UnrealEd.EditorPerformanceSettings"))
    setting = "bThrottleCPUWhenNotForeground"
    previous = perf.get_editor_property(setting)
    try:
        perf.set_editor_property(setting, False)
        yield from play()
    finally:
        perf.set_editor_property(setting, previous)


def play():
    while not (world := EDITOR.get_game_world()) or G.get_time_seconds(world) < 1:
        yield
    groups = "ViewDistance AntiAliasing Shadow GlobalIllumination Reflection PostProcess Texture Effects Foliage Shading Landscape"
    REPORT["groups"] = {n: u.SystemLibrary.get_console_variable_int_value("sg." + n + "Quality") for n in groups.split()}
    assert set(REPORT["groups"].values()) == {2}
    pc = G.get_player_controller(world, 0)
    pawn = pc.get_controlled_pawn()
    mover = pawn.get_component_by_class(u.CharacterMoverComponent)
    weapon = pc.get_component_by_class(u.SDBWeaponComponent)
    assert weapon and weapon.get_owner() == pc and mover, "Invalid player component after module reload"
    camera = pc.player_camera_manager
    for other in G.get_all_actors_of_class(world, u.Pawn):
        if enemy := other.get_component_by_class(u.SDBEnemyComponent):
            enemy.set_component_tick_enabled(False)
            other.get_controller().stop_movement()

    def key(name, down):
        u.SDBWeaponEditorLibrary.send_test_key(pc, name, down)

    def tap(name):
        key(name, True)
        key(name, False)

    def wait(seconds):
        end = G.get_time_seconds(world) + seconds
        while G.get_time_seconds(world) < end:
            yield

    def sample(label, delay=.72, capture=False):
        yield from wait(delay)
        inputs = pawn.get_editor_property("MoverCustomInputs_PostSim")
        vel = mover.get_velocity()
        REPORT["samples"][label] = dict(gait=inputs.get_editor_property(GAIT).value,
            speed=round((vel.x**2 + vel.y**2)**.5, 1), fov=round(camera.get_fov_angle(), 2),
            aiming=weapon.is_aiming(), shots=weapon.shots_fired)
        if capture:
            path = OUT / f"{NAME}-{label}.png"
            u.SystemLibrary.execute_console_command(world, f'HighResShot 1440x810 filename="{path.as_posix()}"', pc)
            yield from wait(.25)

    def reset_lane():
        assert pawn.set_actor_location(u.Vector(-1450, -985, 94), False, True)
        pc.set_control_rotation(u.Rotator())
        yield from wait(.55)

    weapon.equip_weapon(1)
    while weapon.weapon_state != u.SDBWeaponState.READY:
        yield
    yield from reset_lane()
    yield from sample("idle", capture=True)
    key("RightMouseButton", True)
    yield from sample("aim", capture=True)
    key("RightMouseButton", False)
    yield from sample("released", 1.2)
    key("W", True)
    yield from sample("walk")
    tap("LeftShift")
    yield from sample("jog")
    key("LeftMouseButton", True)
    yield from sample("hip", .55, capture=True)
    key("LeftMouseButton", False)
    key("RightMouseButton", True)
    yield from sample("aim_from_jog", .35)
    key("LeftShift", True)
    yield from sample("aim_hold")
    key("LeftShift", False)
    tap("LeftShift")
    yield from sample("aim_tap")
    key("RightMouseButton", False)
    yield from sample("resume")
    key("LeftMouseButton", True)
    yield from sample("hip_after_aim", .55)
    key("LeftMouseButton", False)
    key("W", False)
    yield from wait(.45)
    yield from reset_lane()
    key("W", True)
    yield from wait(.2)
    key("LeftShift", True)
    yield from sample("sprint", 1.)
    key("RightMouseButton", True)
    yield from sample("aim_from_sprint", .35)
    key("LeftShift", False)
    key("RightMouseButton", False)
    yield from sample("walk_again")
    key("Gamepad_LeftTrigger", True)
    yield from wait(.3)
    tap("Gamepad_LeftThumbstick")
    yield from sample("pad_aim")
    key("Gamepad_LeftTrigger", False)
    yield from sample("pad_release")
    key("W", False)
    s = REPORT["samples"]
    assert s["hip"]["shots"] > 0 and not s["hip"]["aiming"]
    assert s["jog"]["gait"] == 1 and s["sprint"]["gait"] == 2
    if not BASELINE:
        for name in ("aim_from_jog", "aim_hold", "aim_tap", "aim_from_sprint", "pad_aim"):
            assert s[name]["aiming"] and s[name]["gait"] == 0 and 70 < s[name]["speed"] < 200, name
            assert abs(s[name]["fov"] - s["aim"]["fov"]) < .5, name
        assert s["resume"]["gait"] == s["hip"]["gait"] == 1
        assert s["walk_again"]["gait"] == s["pad_release"]["gait"] == 0
        for name in ("idle", "released", "walk", "jog", "sprint"):
            assert abs(s[name]["fov"] - 70.) < .1, name
        assert abs(s["hip"]["fov"] - 60.) < .5 and abs(s["aim"]["fov"] - 45.) < .1
        assert abs(s["hip"]["speed"] - s["jog"]["speed"]) < 10
        assert s["hip_after_aim"]["shots"] > s["resume"]["shots"]
        assert abs(s["hip_after_aim"]["fov"] - s["hip"]["fov"]) < .5
        assert abs(s["hip_after_aim"]["speed"] - s["hip"]["speed"]) < 10
    REPORT["passed"] = True


def tick(_dt):
    try:
        if time.monotonic() > deadline:
            raise TimeoutError("Aim walk PIE timed out")
        next(scenario)
        return
    except StopIteration:
        pass
    except Exception:
        REPORT["error"] = traceback.format_exc()
        u.log_error(REPORT["error"])
    scenario.close()
    u.unregister_slate_post_tick_callback(handle)
    (OUT / f"{NAME}.json").write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    if LEVEL.is_in_play_in_editor():
        LEVEL.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


assert not LEVEL.is_in_play_in_editor()
assert EDITOR.get_editor_world().get_name() == "L_SDB_CombatArena"
deadline = time.monotonic() + 75
u.EditorPythonScripting.set_keep_python_script_alive(True)
scenario = run()
handle = u.register_slate_post_tick_callback(tick)
LEVEL.editor_request_begin_play()
