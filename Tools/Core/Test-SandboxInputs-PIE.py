"""Check SDB controls and the two development shortcuts in the combat arena."""

import json
from pathlib import Path
import time
import traceback

import unreal as u


LEVEL = u.get_editor_subsystem(u.LevelEditorSubsystem)
EDITOR = u.get_editor_subsystem(u.UnrealEditorSubsystem)
OUT = Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir())).parent / ".setup"
G = u.GameplayStatics
REPORT = {"passed": False, "checks": {}}
CAMERA = "DDCvar.CameraStyle"
VISUAL = "DDCvar.VisualOverride"
STRAFE = "WantsToStrafe_5_64E842184F7691CD179DFCBA7158A4D9"
AIM = "WantsToAim_7_3A4AA0AA4DE529A3B213E68BECD246F8"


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
    key = lambda name, down: u.SDBWeaponEditorLibrary.send_test_key(pc, name, down)
    flag = lambda field: pawn.get_editor_property("PlayerInputState").get_editor_property(field)
    flying = lambda: str(mover.get_movement_mode_name()) == "Flying"
    cvar = u.SystemLibrary.get_console_variable_int_value
    original = {name: cvar(name) for name in (CAMERA, VISUAL)}
    checks = REPORT["checks"]

    def wait(duration=.1):
        end = G.get_time_seconds(world) + duration
        while G.get_time_seconds(world) < end:
            yield

    def tap(name):
        key(name, True)
        yield from wait()
        key(name, False)
        yield from wait()

    def restore(name):
        if cvar(name) != original[name]:
            u.SystemLibrary.execute_console_command(world, f"{name} {original[name]}", pc)

    try:
        for name in ("MouseScrollUp", "MouseScrollDown", "Gamepad_DPad_Up", "Gamepad_DPad_Down"):
            yield from tap(name)
            checks[name] = cvar(CAMERA) == original[CAMERA]
            restore(CAMERA)
        for name in ("M", "Gamepad_DPad_Right"):
            yield from tap(name)
            checks[name] = cvar(VISUAL) == original[VISUAL]
            restore(VISUAL)
        for name in ("N", "Gamepad_DPad_Left"):
            yield from tap(name)
            checks[name] = pc.get_controlled_pawn() == pawn
        for name in ("MiddleMouseButton", "Gamepad_RightThumbstick"):
            before = flag(STRAFE)
            yield from tap(name)
            checks[name] = flag(STRAFE) == before
            if not checks[name]:
                yield from tap(name)
        for name in ("RightMouseButton", "Gamepad_LeftTrigger"):
            key(name, True)
            yield from wait()
            held = flag(AIM)
            key(name, False)
            yield from wait()
            checks[name] = held and not flag(AIM)
        for name in ("Z", "Gamepad_LeftThumbstick", "NumPadOne"):
            yield from tap(name)
            entered = flying()
            if entered:
                yield from tap(name)
            checks[name] = entered == (name == "NumPadOne") and not flying()
        REPORT["teleport_cm"] = {}
        for name in ("J", "NumPadTwo"):
            pawn.set_actor_location(u.Vector(-1470, -925, 125), False, True)
            pc.set_control_rotation(u.Rotator(pitch=-22, yaw=0, roll=0))
            yield from wait(.6)
            start = pawn.get_actor_location()
            yield from tap(name)
            distance = (pawn.get_actor_location() - start).length()
            REPORT["teleport_cm"][name] = round(distance, 1)
            checks[name] = distance > 100 if name == "NumPadTwo" else distance < 5
        REPORT["passed"] = all(checks.values())
    finally:
        for name in original:
            restore(name)


def tick(_dt):
    try:
        if time.monotonic() > deadline:
            scenario.close()
            raise TimeoutError("Sandbox input test timed out")
        next(scenario)
        return
    except StopIteration:
        pass
    except Exception:
        REPORT["error"] = traceback.format_exc()
        u.log_error(REPORT["error"])
    u.unregister_slate_post_tick_callback(handle)
    (OUT / "SandboxInputsPIE.json").write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    if LEVEL.is_in_play_in_editor():
        LEVEL.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


assert not LEVEL.is_in_play_in_editor()
assert EDITOR.get_editor_world().get_package().get_name() == "/Game/Maps/L_SDB_CombatArena"
OUT.mkdir(exist_ok=True)
deadline = time.monotonic() + 90
u.EditorPythonScripting.set_keep_python_script_alive(True)
scenario = run()
handle = u.register_slate_post_tick_callback(tick)
LEVEL.editor_request_begin_play()
