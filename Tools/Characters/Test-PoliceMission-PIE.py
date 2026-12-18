"""Mission and cutscene police controls in the integration map, using two PIE-only sources."""

import json
from pathlib import Path
import time
import traceback

import unreal as u


ED = u.get_editor_subsystem(u.UnrealEditorSubsystem)
LEVEL = u.get_editor_subsystem(u.LevelEditorSubsystem)
OUT = Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir())).parent / ".setup"
G = u.GameplayStatics
POLICE = getattr(u, "SDBPoliceLibrary", None)
REPORT = dict(passed=False, controls_loaded=bool(POLICE), checks=[])


def check(value, message):
    if not value:
        raise AssertionError(message)
    REPORT["checks"].append(message)


def run():
    LEVEL.editor_request_begin_play()
    while not (world := ED.get_game_world()) or not G.get_player_pawn(world, 0) or G.get_time_seconds(world) < 2:
        yield
    pc = G.get_player_controller(world, 0)
    wanted = pc.get_component_by_class(u.SDBWantedComponent)
    mission, cutscene = G.get_all_actors_of_class(world, u.TargetPoint)[:2]
    officers = lambda: G.get_all_actors_with_tag(world, "SDB.Police")
    clear = lambda: (wanted.level == u.SDBWantedLevel.CLEAR and not wanted.is_report_pending()
                     and not wanted.is_stunned() and wanted.capture_progress == 0
                     and wanted.active_patrols == 0 and not officers())

    def wait(seconds):
        end = G.get_time_seconds(world) + seconds
        while G.get_time_seconds(world) < end:
            yield

    def disable():
        if POLICE:
            POLICE.set_police_enabled(mission, False)
            check(not POLICE.is_police_enabled(world), "Mission disabled police")
        else:
            wanted.clear_wanted()

    check(clear() and (not POLICE or POLICE.is_police_enabled(world)), "Clear at startup")
    wanted.report_crime(u.SDBCrime.VEHICLE_THEFT)
    check(wanted.is_report_pending(), "Initial report queued")
    disable()
    check(clear(), "Pending crime cancelled")
    if POLICE:
        disable()
        POLICE.set_police_enabled(cutscene, False)
        POLICE.set_police_enabled(mission, True)
        POLICE.set_police_enabled(mission, True)
        check(not POLICE.is_police_enabled(world), "Cutscene still blocks after repeated mission calls")
        for crime in (u.SDBCrime.VEHICLE_THEFT, u.SDBCrime.PUBLIC_GUNFIRE, u.SDBCrime.INJURE_CITIZEN,
                      u.SDBCrime.KILL_CITIZEN, u.SDBCrime.INJURE_OFFICER, u.SDBCrime.KILL_OFFICER):
            wanted.report_crime(crime)
        check(clear(), "All six reports ignored while blocked")
        cutscene.destroy_actor()
        yield
        check(POLICE.is_police_enabled(world), "EndPlay releases final blocker")
        yield from wait(5.5)
        check(clear(), "No delayed reports leaked into free play")

    wanted.report_crime(u.SDBCrime.VEHICLE_THEFT)
    check(wanted.is_report_pending(), "Fresh crime accepted after release")
    while not officers():
        yield
    check(wanted.level == u.SDBWantedLevel.ARREST, "Foot pursuit dispatched")
    wanted.report_crime(u.SDBCrime.INJURE_CITIZEN)
    check(wanted.is_report_pending(), "Escalation queued during pursuit")
    disable()
    yield from wait(.3)
    check(clear(), "Pursuit and escalation cancelled together")
    if not POLICE:
        REPORT.update(baseline_passed=True, skipped="Loaded module supports one-time ClearWanted only")
        return
    wanted.clear_wanted()
    wanted.report_crime(u.SDBCrime.PUBLIC_GUNFIRE)
    check(clear() and not POLICE.is_police_enabled(world), "ClearWanted preserves mission suppression")
    POLICE.set_police_enabled(mission, True)
    check(POLICE.is_police_enabled(world), "Mission explicitly restored police")
    REPORT["passed"] = True


def tick(_dt):
    try:
        if time.monotonic() >= deadline:
            raise TimeoutError("Police mission PIE timed out")
        next(scenario)
        return
    except StopIteration:
        pass
    except Exception:
        REPORT["error"] = traceback.format_exc()
        u.log_error(REPORT["error"])
    u.unregister_slate_post_tick_callback(handle)
    (OUT / "PoliceMissionPIE.json").write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    if LEVEL.is_in_play_in_editor():
        LEVEL.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


assert not LEVEL.is_in_play_in_editor() and ED.get_editor_world().get_name() == "L_SDB_Integration"
OUT.mkdir(parents=True, exist_ok=True)
u.EditorPythonScripting.set_keep_python_script_alive(True)
scenario = run()
deadline = time.monotonic() + 100
handle = u.register_slate_post_tick_callback(tick)
