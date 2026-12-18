"""Rendered integration PIE. Older modules preview only the GASP gait input."""

import json
from pathlib import Path
import time
import traceback

import unreal as u


LEVEL = u.get_editor_subsystem(u.LevelEditorSubsystem)
EDITOR = u.get_editor_subsystem(u.UnrealEditorSubsystem)
OUT = Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir())).parent / ".setup"
G, V = u.GameplayStatics, u.Vector
AMOUNT = "SmoothedAnalogInputAmount"
GAIT = "Gait_5_13BB29FB446593C2412547A541C4C00B"
REPORT = dict(passed=False)


def until(predicate, message, timeout=30):
    deadline = time.monotonic() + timeout
    while not predicate():
        if time.monotonic() > deadline:
            raise AssertionError(message)
        yield


def run():
    editor_world = EDITOR.get_editor_world()
    marker = next(a for a in G.get_all_actors_of_class(editor_world, u.TargetPoint) if a.actor_has_tag("SDB.EnemyStart"))
    yield from until(lambda: u.NavigationSystemV1.project_point_to_navigation(
        editor_world, marker.get_actor_location(), None, None, V(100, 100, 300)) is not None, "Navigation missing", 60)
    mode = u.get_default_object(u.EditorAssetLibrary.load_blueprint_class(
        "/Game/Blueprints/MovementModes/BP_MovementMode_Walking"))
    REPORT["speeds"] = {name: str(mode.get_editor_property(name)) for name in ("WalkSpeed", "RunSpeed", "SprintSpeed")}
    LEVEL.editor_request_begin_play()
    yield from until(EDITOR.get_game_world, "No PIE world")
    world = EDITOR.get_game_world()
    now = lambda: G.get_time_seconds(world)
    yield from until(lambda: G.get_player_pawn(world, 0) and now() >= 2, "Player missing", 60)
    pc = G.get_player_controller(world, 0)
    player = pc.get_controlled_pawn()
    for other in G.get_all_actors_of_class(world, u.Pawn):
        if other.get_component_by_class(u.SDBEnemyComponent):
            other.destroy_actor()
    wanted = pc.get_component_by_class(u.SDBWantedComponent)
    preview = not hasattr(wanted, "is_report_pending")
    REPORT["preview"] = preview
    wanted.report_crime(u.SDBCrime.VEHICLE_THEFT)
    officers = lambda: G.get_all_actors_with_tag(world, "SDB.Police")
    yield from until(officers, "No arrest officer")
    officer = officers()[0]
    ai = officer.get_component_by_class(u.SDBEnemyComponent)
    yield from until(lambda: ai.get_enemy_state() == u.SDBEnemyState.PURSUING, "No foot pursuit")
    u.SystemLibrary.execute_console_command(world, "Summon /Script/Engine.CameraActor", pc)
    camera = G.get_actor_of_class(world, u.CameraActor)
    pc.set_view_target_with_blend(camera, 0)
    u.SystemLibrary.execute_console_command(world, "DisableAllScreenMessages", pc)

    def measure(label):
        start = now()
        sample = None
        frame = OUT / f"Police-{label}-{time.time_ns()}.png"
        shot = False
        while now() - start < 1.65:
            p = officer.get_actor_location()
            direction = u.MathLibrary.find_look_at_rotation(p, player.get_actor_location())
            eye = p + u.MathLibrary.get_right_vector(direction) * 360 + V(0, 0, 35)
            camera.set_actor_location_and_rotation(eye, u.MathLibrary.find_look_at_rotation(eye, p), False, True)
            if now() - start >= .75 and sample is None:
                sample = now(), p
            if not shot and now() - start >= 1.1:
                u.SystemLibrary.execute_console_command(world, f'Shot ShowUI -nosuffix filename={frame.as_posix()}', pc)
                shot = True
            yield
        delta = officer.get_actor_location() - sample[1]
        inputs = officer.get_editor_property("MoverCustomInputs_PostSim")
        REPORT[label] = dict(cm_s=round((delta.x**2 + delta.y**2)**.5 / (now() - sample[0]), 1),
                             gait=str(inputs.get_editor_property(GAIT)), picture=frame.name,
                             player_amount=player.get_editor_property(AMOUNT))
        yield from until(frame.exists, "Missing capture")

    style = "DDCvar.AnalogInputStyle"
    original = u.SystemLibrary.get_console_variable_int_value(style)
    try:
        if preview:
            yield from measure("Walk")
            # In a dedicated editor the sample's digital setting selects the same
            # Run gait without requiring a new module. Restore it even on failure.
            u.SystemLibrary.execute_console_command(world, style + " 0", pc)
        yield from measure("Jog")
    finally:
        if preview:
            u.SystemLibrary.execute_console_command(world, f"{style} {original}", pc)
        u.SystemLibrary.execute_console_command(world, "EnableAllScreenMessages", pc)
    assert "E_Gait.RUN" in REPORT["Jog"]["gait"] and REPORT["Jog"]["cm_s"] > 280, REPORT
    assert REPORT["Jog"]["player_amount"] < .1 and officer.get_editor_property(AMOUNT) < .1, REPORT
    if preview:
        assert REPORT["Walk"]["gait"] != REPORT["Jog"]["gait"], REPORT
        REPORT["preview_passed"] = True
    else:
        yield from until(lambda: pc.is_arrested(), "Police did not stop and arrest", 30)
        REPORT["passed"] = True


def tick(_dt):
    try:
        next(scenario)
        return
    except StopIteration:
        pass
    except Exception:
        REPORT["error"] = traceback.format_exc()
        u.log_error(REPORT["error"])
    u.unregister_slate_post_tick_callback(handle)
    (OUT / "PoliceJogPIE.json").write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    if LEVEL.is_in_play_in_editor():
        LEVEL.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


assert not LEVEL.is_in_play_in_editor() and EDITOR.get_editor_world().get_package().get_name() == "/Game/Maps/L_SDB_Integration"
OUT.mkdir(parents=True, exist_ok=True)
u.EditorPythonScripting.set_keep_python_script_alive(True)
scenario = run()
handle = u.register_slate_post_tick_callback(tick)
