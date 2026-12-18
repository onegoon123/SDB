"""Run in Unreal Editor. Older modules only exercise the shared GASP pursuit baseline."""

import json
import math
import runpy
from pathlib import Path
import time
import traceback

import unreal as u


LEVEL = u.get_editor_subsystem(u.LevelEditorSubsystem)
EDITOR = u.get_editor_subsystem(u.UnrealEditorSubsystem)
MAP = "/Game/Maps/L_SDB_Integration"
OUT = Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir())).parent / ".setup"
VIEW = runpy.run_path(str(OUT.parent / "Tools/Characters/PoliceSpawnView.py"))
REPORT = {"passed": False, "checks": [], "police_loaded": hasattr(u, "SDBWantedComponent")}
G = u.GameplayStatics
V = u.Vector


def until(condition, message, timeout=12):
    deadline = time.monotonic() + timeout
    while not condition():
        if time.monotonic() > deadline:
            raise AssertionError(message)
        yield


def check(condition, message):
    if not condition:
        raise AssertionError(message)
    REPORT["checks"].append(message)


def run():
    editor_world = EDITOR.get_editor_world()
    marker = next(a for a in G.get_all_actors_of_class(editor_world, u.TargetPoint) if a.actor_has_tag("SDB.EnemyStart"))
    yield from until(lambda: u.NavigationSystemV1.project_point_to_navigation(
        editor_world, marker.get_actor_location(), None, None, V(100, 100, 300)) is not None,
        "No editor navigation mesh at the encounter", 60)
    LEVEL.editor_request_begin_play()
    yield from until(lambda: EDITOR.get_game_world(), "No PIE world", 30)
    world = EDITOR.get_game_world()
    yield from until(lambda: G.get_player_pawn(world, 0), "No player")
    yield from until(lambda: G.get_time_seconds(world) > 1, "Mover did not start")
    pc = G.get_player_controller(world, 0)
    player = pc.get_controlled_pawn()
    health = player.get_component_by_class(u.SDBHealthComponent)
    initial = player.get_actor_location()
    now = lambda: G.get_time_seconds(world)
    enemies = [(pawn, brain) for pawn in G.get_all_actors_of_class(world, u.Pawn)
               if (brain := pawn.get_component_by_class(u.SDBEnemyComponent))]
    check(len(enemies) == 2 and health.is_alive(), "Integration map created both AI and a healthy player")
    melee, brain = next((pawn, ai) for pawn, ai in enemies if not ai.is_armed_enemy())
    start = melee.get_actor_location()
    check(isinstance(melee.get_controller(), u.AIController), "GASP Pawn has an AI controller")
    approach = start - V(800, 0, 0)
    player.set_actor_location(approach, False, True)
    pc.set_control_rotation(u.Rotator(yaw=0))
    end = now() + .2
    yield from until(lambda: now() >= end, "No simulation")
    check((player.get_actor_location() - approach).length() < 120, "Mover retained the test location")
    REPORT["navmesh"] = bool(G.get_actor_of_class(world, u.RecastNavMesh))
    yield from until(lambda: brain.get_enemy_state() == u.SDBEnemyState.PURSUING and
                     (melee.get_actor_location() - start).length() > 125, "No GASP pursuit")
    REPORT["chase_cm"] = round((melee.get_actor_location() - start).length(), 1)
    check(health.get_health() == health.get_max_health(), "GASP pursuit started before contact")
    if not REPORT["police_loaded"]:
        photo = OUT / f"PoliceBaseline-{time.time_ns()}.png"
        REPORT["image"] = photo.name
        u.SystemLibrary.execute_console_command(world, f'HighResShot 960x540 filename="{photo.as_posix()}"', pc)
        yield from until(photo.exists, "Missing rendered baseline")
        REPORT["baseline_passed"] = True
        REPORT["skipped"] = "Loaded module predates SDBWantedComponent"
        return

    for pawn, _ in enemies:
        pawn.destroy_actor()
    player.set_actor_location(initial, False, True)
    wanted = pc.get_component_by_class(u.SDBWantedComponent)
    crime, level = u.SDBCrime, u.SDBWantedLevel
    check(wanted.level == level.CLEAR, "Existing encounter did not start a pursuit")

    def officers():
        return [(pawn, ai) for pawn in G.get_all_actors_of_class(world, u.Pawn)
                if (ai := pawn.get_component_by_class(u.SDBEnemyComponent)) and ai.is_police_officer()
                and ai.get_enemy_state() != u.SDBEnemyState.DEFEATED]

    def wait(seconds):
        deadline = now() + seconds
        yield from until(lambda: now() >= deadline, "Game time stopped", 30)

    # Put the entire foot dispatch ring on screen, including the area behind the pawn.
    u.SystemLibrary.execute_console_command(world, "Summon /Script/Engine.CameraActor", pc)
    camera = G.get_actor_of_class(world, u.CameraActor)
    camera.set_actor_location_and_rotation(initial + V(0, 0, 12500), u.Rotator(pitch=-90), False, True)
    pc.set_view_target_with_blend(camera, 0)
    yield from wait(.4)
    check(all(VIEW["on_screen"](pc, initial + V(x, y, 0)) for x in (-3400, 3400) for y in (-3400, 3400)),
          "Overhead camera covers every foot spawn candidate")
    if not hasattr(wanted, "is_report_pending"):
        wanted.report_crime(crime.INJURE_CITIZEN)
        REPORT["legacy_immediate"] = wanted.level == level.SUBDUE
        yield from until(officers, "Legacy response missing")
        REPORT["legacy_visible_spawn"] = not VIEW["outside_camera"](pc, officers()[0][0])
        photo = OUT / f"PoliceSpawnBefore-{time.time_ns()}.png"
        u.SystemLibrary.execute_console_command(world, f'Shot ShowUI -nosuffix filename={photo.as_posix()}', pc)
        yield from until(photo.exists, "No rendered camera baseline")
        REPORT["image"] = photo.name
        wanted.clear_wanted()
        REPORT.update(baseline_passed=True, skipped="Module predates delayed reports")
        return

    wanted.report_crime(crime.VEHICLE_THEFT)
    yield from wait(6.5)
    check(wanted.level == level.ARREST and not officers(), "All locations visible, dispatch deferred")
    pc.set_view_target_with_blend(player, 0)
    yield from until(officers, "No retry when the camera returned to the player")
    check(VIEW["outside_camera"](pc, officers()[0][0]), "Foot officer appeared outside the camera")
    wanted.clear_wanted()
    camera.destroy_actor()
    yield from wait(.4)

    check(not hasattr(level, "SPECIAL"), "Three wanted tiers")
    wanted.report_crime(crime.INJURE_CITIZEN)
    yield from wait(2)
    check(wanted.is_report_pending() and wanted.level == level.CLEAR and not officers(), "Violence is delayed")
    wanted.clear_wanted()
    yield from wait(3.5)
    check(not wanted.is_report_pending() and wanted.level == level.CLEAR and not officers(), "Pending report cancelled")
    start_time = now()
    wanted.report_crime(crime.VEHICLE_THEFT)
    yield from wait(3)
    wanted.report_crime(crime.VEHICLE_THEFT)
    yield from until(officers, "No response to theft", 25)
    check(4.95 <= now() - start_time < 7, "Repeat offense did not restart the report delay")
    officer, ai = officers()[0]
    check(wanted.level == level.ARREST and not ai.is_armed_enemy(), "Arrest starts without damage or a firearm")
    origin = officer.get_actor_location()
    yield from until(lambda: (officer.get_actor_location() - origin).length() > 100, "Officer did not approach")
    end = now() + 11
    while wanted.level == level.ARREST and now() < end:
        angle = now() * 1.8
        player.set_actor_location(initial + V(165 * math.cos(angle), 165 * math.sin(angle), 0), False, True)
        yield
    check(wanted.level == level.SUBDUE and health.get_health() == health.get_max_health(),
          "Sustained movement escalated without melee damage")
    wanted.clear_wanted()
    check(not officers(), "Clearing the pursuit removes only dispatched officers")

    wanted.report_crime(crime.PUBLIC_GUNFIRE)
    yield from wait(3)
    check(wanted.is_report_pending() and wanted.level == level.CLEAR and not officers(), "Gunfire is delayed")
    yield from until(officers, "No response to public gunfire", 25)
    officer, ai = officers()[0]
    G.apply_damage(officer, 5, None, None, None)
    check(wanted.level == level.SUBDUE, "Unattributed NPC damage did not escalate")
    G.apply_damage(officer, 5, pc, player, None)
    yield from wait(2)
    check(wanted.level == level.SUBDUE and wanted.is_report_pending(), "Escalation is delayed")
    yield from until(ai.is_pistol_enemy, "No transition to existing pistol role", 25)
    check(wanted.level == level.LETHAL, "Player harm to an officer authorized lethal response")
    yield from until(lambda: health.get_health() < health.get_max_health(), "Lethal response did not affect health")
    player.set_editor_property("can_be_damaged", False)
    G.apply_damage(officer, 200, pc, player, None)
    wanted.report_crime(crime.VEHICLE_THEFT)
    yield from until(lambda: not wanted.is_report_pending(), "Reports did not finish", 25)
    check(wanted.level == level.LETHAL and officers() and all(a.is_pistol_enemy() for _, a in officers()),
          "Officer death and lesser crimes keep the third tier")
    u.SystemLibrary.execute_console_command(world, f'Shot ShowUI -nosuffix filename={(OUT / "PoliceLethal.png").as_posix()}', pc)
    yield
    player.set_actor_location(initial + V(0, 7500, 0), False, True)
    yield from until(lambda: wanted.level == level.CLEAR, "Pursuit did not expire after lost contact", 35)
    check(not officers(), "Lost contact cleared active officers")

    player.set_actor_location(initial, False, True)
    player.set_editor_property("can_be_damaged", True)
    before = health.get_health()
    wanted.report_crime(crime.INJURE_CITIZEN)
    yield from until(wanted.is_stunned, "No nonlethal stun", 35)
    yield from until(pc.is_arrested, "No close arrest after stun")
    check(health.get_health() == before, "Subdual and arrest preserved HP")
    yield from until(lambda: EDITOR.get_game_world() and EDITOR.get_game_world() != world, "Arrest did not restart", 25)
    fresh = EDITOR.get_game_world()
    yield from until(lambda: G.get_player_pawn(fresh, 0), "No pawn on restart")
    pc = G.get_player_controller(fresh, 0)
    wanted = pc.get_component_by_class(u.SDBWantedComponent)
    check(wanted.level == level.CLEAR, "Restart clears pursuit")
    wanted.report_crime(crime.VEHICLE_THEFT)
    yield from until(pc.is_arrested, "No peaceful arrest", 40)
    health = pc.get_controlled_pawn().get_component_by_class(u.SDBHealthComponent)
    check(health.get_health() == health.get_max_health(), "Stationary player was arrested without damage")
    REPORT["passed"] = True


def tick(_delta):
    try:
        next(scenario)
        return
    except StopIteration:
        pass
    except Exception:
        REPORT["error"] = traceback.format_exc()
        u.log_error(REPORT["error"])
    u.unregister_slate_post_tick_callback(handle)
    (OUT / "PolicePIE.json").write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    if LEVEL.is_in_play_in_editor():
        LEVEL.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


if LEVEL.is_in_play_in_editor() or u.EditorLoadingAndSavingUtils.get_dirty_map_packages():
    raise RuntimeError("Police PIE needs an idle editor and saved map")
if EDITOR.get_editor_world().get_package().get_name() != MAP and not LEVEL.load_level(MAP):
    raise RuntimeError("Missing integration map")
OUT.mkdir(parents=True, exist_ok=True)
u.EditorPythonScripting.set_keep_python_script_alive(True)
scenario = run()
handle = u.register_slate_post_tick_callback(tick)
