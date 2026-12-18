"""Hanbit-only PIE. Use a dedicated editor with -ExecutePythonScript and rendering enabled."""

import json
import math
import runpy
from pathlib import Path
import time
import traceback
import unreal as u


ED = u.get_editor_subsystem(u.UnrealEditorSubsystem)
LEVEL = u.get_editor_subsystem(u.LevelEditorSubsystem)
MAP = "/Game/Maps/L_SDB_HanbitOpenWorld"
OUT = Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir())).parent / ".setup"
VIEW = runpy.run_path(str(OUT.parent / "Tools/Characters/PoliceSpawnView.py"))
# The existing vehicle13 has police bodywork despite its project name.
CLASS = "/Game/Vehicles/Taxi/BP_SDBTaxi"
G, V = u.GameplayStatics, u.Vector
REPORT = dict(passed=False, checks=[], native=hasattr(u, "SDBWantedComponent") and
              hasattr(u.SDBWantedComponent, "active_patrols"))


def check(condition, message):
    if not condition:
        raise AssertionError(message)
    REPORT["checks"].append(message)


def until(condition, seconds, message):
    deadline = time.monotonic() + seconds
    while not condition():
        if time.monotonic() > deadline:
            raise AssertionError(message)
        yield


def run():
    cls = u.EditorAssetLibrary.load_blueprint_class(CLASS)
    check(bool(cls), "Police sedan BP loaded")
    defaults = u.get_default_object(cls)
    clips = [defaults.get_editor_property(k + "_animation") for k in ("enter", "drive", "exit")]
    check(isinstance(defaults, u.SDBDrivableVehicle) and all(clips) and
          len({c.get_editor_property("skeleton").get_path_name() for c in clips}) == 1, "Compatible police sedan clips")
    LEVEL.editor_request_begin_play()
    yield from until(ED.get_game_world, 45, "PIE did not open")
    world = ED.get_game_world()
    now = lambda: G.get_time_seconds(world)
    yield from until(lambda: G.get_player_pawn(world, 0) and now() >= 5, 120, "Station did not start")
    pc = G.get_player_controller(world, 0)
    pawn = pc.get_controlled_pawn()
    driver = pc.get_editor_property("vehicle_driver")
    cars = lambda: [c for c in G.get_all_actors_with_tag(world, "SDB.Police.Patrol")
                    if not c.actor_has_tag("SDB.Police.StandDown")]
    active = lambda: [c for c in cars() if c.get_attached_actors()]
    key = lambda k, down: u.SDBWeaponEditorLibrary.send_test_key(pc, k, down)

    def wait(duration):
        end = now() + duration
        yield from until(lambda: now() >= end, duration * 3 + 8, "Game time stopped")

    def tap():
        key("F", True)
        yield
        key("F", False)
        yield

    def photo(label):
        dest = OUT / f"Patrol{label}-{time.time_ns()}.png"
        u.SystemLibrary.execute_console_command(world, f'Shot ShowUI -nosuffix filename={dest.as_posix()}', pc)
        yield from until(dest.exists, 10, "Missing " + label + " capture")
        REPORT[label] = dest.name

    def show_cars(police, label):
        u.SystemLibrary.execute_console_command(world, "Summon /Script/Engine.CameraActor", pc)
        camera = G.get_actor_of_class(world, u.CameraActor)
        center = police.get_actor_location() + V(0, 0, 90)
        direction = vehicle.get_actor_location() - police.get_actor_location()
        scale = max(650, direction.length() * .62)
        side = police.get_actor_right_vector()
        eye = center + (direction * .35) + side * scale + V(0, 0, scale * .47)
        aim = u.MathLibrary.find_look_at_rotation(eye, center + direction * .45)
        camera.set_actor_location_and_rotation(eye, aim, False, True)
        pc.set_view_target_with_blend(camera, 0)
        u.SystemLibrary.execute_console_command(world, "DisableAllScreenMessages", pc)
        yield from wait(.4)
        yield from photo(label)
        pc.set_view_target_with_blend(vehicle, 0)
        u.SystemLibrary.execute_console_command(world, "EnableAllScreenMessages", pc)

    pawn.set_actor_location(V(-2125, -1140, 130), False, True)
    yield from wait(2)
    yield from until(lambda: G.get_all_actors_with_tag(world, "SDB.Station.Sedan"), 25, "Station car missing")
    yield from until(lambda: len(G.get_all_actors_with_tag(world, "SDB.Hanbit.TrafficCar")) >= 3, 100, "No traffic")
    check(not cars(), "Civilian traffic is active without a police response")
    vehicle = G.get_all_actors_with_tag(world, "SDB.Station.Sedan")[0]
    if REPORT["native"]:
        wanted = pc.get_component_by_class(u.SDBWantedComponent)
        REPORT["delayed_dispatch"] = hasattr(wanted, "is_report_pending")
        def foot():
            return [p for p in G.get_all_actors_with_tag(world, "SDB.Police") if not p.get_attach_parent_actor()]

        start_time = now()
        wanted.report_crime(u.SDBCrime.PUBLIC_GUNFIRE)
        yield from wait(.4)
        if not REPORT["delayed_dispatch"]:
            REPORT["legacy_immediate"] = wanted.level != u.SDBWantedLevel.CLEAR
            REPORT["legacy_foot_cm"] = [round((p.get_actor_location() - pawn.get_actor_location()).length())
                                        for p in foot()]
            wanted.clear_wanted()
        else:
            check(wanted.is_report_pending() and wanted.level == u.SDBWantedLevel.CLEAR and not cars() and not foot(),
                  "Gunfire queued while on foot")
            yield from until(active, 30, "On-foot incident did not dispatch a car")
            REPORT["dispatch_seconds"] = round(now() - start_time, 2)
            REPORT["foot_spawn_cm"] = round((active()[0].get_actor_location() - pawn.get_actor_location()).length())
            check(REPORT["dispatch_seconds"] >= 4.95 and REPORT["foot_spawn_cm"] >= 7900 and not foot(),
                  "Delayed vehicle response even before boarding")
            check(VIEW["outside_camera"](pc, active()[0]), "Patrol arrived off screen while player was walking")
            yield from photo("Remote")
            if hasattr(u, "SDBPoliceLibrary"):
                recalled = active()[0]
                u.SDBPoliceLibrary.set_police_enabled(pc, False)
                wanted.report_crime(u.SDBCrime.VEHICLE_THEFT)
                yield from wait(.3)
                check(wanted.level == u.SDBWantedLevel.CLEAR and not wanted.is_report_pending()
                      and wanted.active_patrols == 0 and not cars() and not foot()
                      and u.SystemLibrary.is_valid(recalled) and recalled.actor_has_tag("SDB.Police.StandDown"),
                      "Mission recalled the occupied patrol and blocked new reports without deleting the car")
                u.SDBPoliceLibrary.set_police_enabled(pc, True)
            else:
                wanted.clear_wanted()
        yield from wait(.4)
    if not REPORT["native"]:
        # Exercise the existing Chaos BP on an open stretch of the station road.
        # This diagnostic has no police AI. Never count it as a native pursuit.
        lane = 180
        pawn.set_actor_location(V(6650, lane, 520), False, True)
        pc.set_control_rotation(u.Rotator())
        pawn.set_actor_enable_collision(False)
        try:
            u.SystemLibrary.execute_console_command(world, "Summon " + cls.get_path_name(), pc)
        finally:
            pawn.set_actor_location(V(6650, 1040, 130), False, True)
            pawn.set_actor_enable_collision(True)
        yield
        patrols = G.get_all_actors_of_class(world, cls)
        check(bool(patrols), "Spawned the saved police sedan in Hanbit PIE")
        test_car = patrols[-1]
        test_car.set_actor_location_and_rotation(V(6650, lane, 36), u.Rotator(), False, True)
        test_car.get_component_by_class(u.SkeletalMeshComponent).set_physics_linear_velocity(V())
        vehicle.set_actor_location_and_rotation(V(10500, lane, 36), u.Rotator(), False, True)
        vehicle.get_component_by_class(u.SkeletalMeshComponent).set_physics_linear_velocity(V())
        yield from wait(.7)
    door = vehicle.get_editor_property("driver_door")
    position = u.MathLibrary.transform_location(vehicle.get_actor_transform(), door + V(0, -30, 115))
    pawn.set_actor_location(position, False, True)
    pc.set_control_rotation(u.Rotator(yaw=vehicle.get_actor_rotation().yaw, pitch=-6))
    yield from wait(1.2)
    yield from tap()
    yield from until(lambda: driver.state == u.SDBVehicleDriverState.DRIVING, 40, "Could not board station car")
    check(not cars(), "Entering a vacant car did not trigger dispatch")
    start = vehicle.get_actor_location()
    if REPORT["native"]:
        # The fixed overhead view includes even the most distant valid road.
        # Once it is removed the same pending dispatch should retry off screen.
        u.SystemLibrary.execute_console_command(world, "Summon /Script/Engine.CameraActor", pc)
        survey = G.get_actor_of_class(world, u.CameraActor)
        survey.set_actor_location_and_rotation(start + V(0, 0, 55000), u.Rotator(pitch=-90), False, True)
        pc.set_view_target_with_blend(survey, 0)
        yield from wait(.4)
        check(all(VIEW["on_screen"](pc, start + V(x, y, 0)) for x in (-16500, 16500) for y in (-16500, 16500)),
              "Camera covers all patrol spawn locations")
        wanted.report_crime(u.SDBCrime.VEHICLE_THEFT)
        if REPORT["delayed_dispatch"]:
            yield from wait(6.5)
            check(wanted.level == u.SDBWantedLevel.ARREST and not cars() and not foot(),
                  "No visible car or fallback when the full dispatch area is on screen")
            pc.set_view_target_with_blend(vehicle, 0)
            survey.destroy_actor()
        yield from until(active, 35, "Missing patrol driver")
        first, = active()
        officer, = first.get_attached_actors()
        check(isinstance(first, u.SDBDrivableVehicle) and first.get_class() == cls and
              officer.get_component_by_class(u.SDBEnemyComponent).is_police_officer(), "Police driver seated")
        origin = first.get_actor_location()
        REPORT["car_spawn_cm"] = round((origin - start).length())
        if not REPORT["delayed_dispatch"]:
            REPORT["legacy_visible_car"] = not VIEW["outside_camera"](pc, first)
            pc.set_view_target_with_blend(vehicle, 0)
            survey.destroy_actor()
            yield from wait(7)
            REPORT["legacy_parked_dismount"] = not officer.get_attach_parent_actor()
            REPORT["baseline_passed"] = True
            REPORT["skipped"] = "Module predates delayed vehicle dispatch"
            yield from photo("Before")
            wanted.clear_wanted()
            return
        check(REPORT["car_spawn_cm"] >= 7900 and not foot(), "Remote spawn while driving")
        check(VIEW["outside_camera"](pc, first), "Patrol spawned outside the driving camera")
    if not REPORT["native"]:
        move = test_car.get_component_by_class(u.ChaosWheeledVehicleMovementComponent)
        start_police = test_car.get_actor_location()
        move.set_parked(False)
        move.set_handbrake_input(False)
        move.set_sleeping(False)
        move.set_target_gear(1, True)
        key("W", True)
        begin = now()
        speed = 0
        max_lateral = 0
        while now() - begin < 10:
            t = now() - begin
            if t > 2.4:
                key("W", False)
                key("SpaceBar", True)
            gap = (vehicle.get_actor_location() - test_car.get_actor_location()).x
            v = test_car.get_velocity().length()
            speed = max(speed, v)
            max_lateral = max(max_lateral, abs(test_car.get_actor_location().y - lane))
            target = min(1740, math.sqrt(max(0, gap - 760) * 1120))
            brake = max(0, min(1, (v - target) / 270))
            move.set_throttle_input(.001 if brake else min(.95, max(0, (target - v) / 550 + .09)))
            move.set_brake_input(brake)
            offset = lane - test_car.get_actor_location().y
            angle = math.atan2(offset, 600) - math.radians(test_car.get_actor_rotation().yaw)
            move.set_steering_input(max(-1, min(1, angle * 1.9)))
            if t > 3 and target < 10 and v < 40:
                break
            yield
        key("W", False)
        move.set_parked(True)
        REPORT.update(police_cm=round((test_car.get_actor_location() - start_police).length()),
                      peak_kmh=round(speed * .036, 1), final_gap_cm=round(gap), end_kmh=round(v * .036, 1),
                      max_lateral_cm=round(max_lateral))
        yield from wait(.65)
    else:
        key("W", True)
        yield from wait(2.7)
        key("W", False)
    REPORT["player_cm"] = round((vehicle.get_actor_location() - start).length())
    check(REPORT["player_cm"] > 250, "Player drove on the station road")
    if not REPORT["native"]:
        yield from show_cars(test_car, "CityBaseline")
        check(REPORT["police_cm"] > 1000 and 520 < gap < 1150 and v < 50, "Police sedan approached and stopped")
        REPORT.update(baseline_passed=True, skipped="Loaded DLL predates the wanted component")
        return

    yield from until(lambda: (first.get_actor_location() - origin).length() > 500, 8, "Patrol did not move")
    check(len(active()) == 1 and wanted.active_patrols == 1, "One active vehicle in the initial pursuit")
    key("SpaceBar", True)
    yield from until(lambda: vehicle.get_velocity().length() < 30, 20, "Unable to stop")
    yield from until(lambda: (vehicle.get_actor_location() - first.get_actor_location()).length() < 1600,
                     45, "Patrol did not reach the stopped vehicle")
    yield from wait(6)
    check(officer.get_attach_parent_actor() == first and not foot(), "Stop did not trigger a foot response")
    yield from show_cars(first, "Chase")

    # A transient test surface above the buildings keeps the two cars off every
    # baked lane and removes interference from traffic. Use the same officer.
    def place(car, location):
        car.set_actor_location_and_rotation(location, u.Rotator(), False, True)
        mesh = car.get_component_by_class(u.SkeletalMeshComponent)
        mesh.set_physics_linear_velocity(V())
        mesh.set_physics_angular_velocity_in_degrees(V())

    pad = u.SDBWeaponEditorLibrary.spawn_weapon_test_obstacle(pc, V(5500, 4100, 11950))
    pad.set_actor_scale3d(V(65, 25, 1))
    pad.get_component_by_class(u.StaticMeshComponent).set_collision_profile_name("BlockAll")
    place(first, V(3650, 4100, 12036))
    place(vehicle, V(7200, 4100, 12036))
    yield from until(lambda: first.get_actor_location().x > 5600, 20, "No pursuit away from lanes")
    check(first.get_actor_location().z > 11950 and officer.get_attach_parent_actor() == first,
          "Original driver pursued on a surface without road samples")
    yield from wait(6)
    check(officer.get_attach_parent_actor() == first and not foot(), "No dismount on off-road stop")
    place(first, V(3900, 180, 36))
    place(vehicle, V(6600, 180, 36))
    pad.destroy_actor()
    yield from wait(1)
    wanted.report_crime(u.SDBCrime.KILL_CITIZEN)
    yield from wait(2)
    check(wanted.level == u.SDBWantedLevel.ARREST and len(active()) == 1, "Support waited for confirmation")
    yield from until(lambda: wanted.level == u.SDBWantedLevel.LETHAL and wanted.active_patrols == 2 and len(active()) == 2,
                     30, "Missing second patrol")
    backup, = [car for car in active() if car != first]
    check(VIEW["outside_camera"](pc, backup), "Backup car spawned outside the driving camera")
    check(all(not car.get_attached_actors()[0].get_component_by_class(u.SDBEnemyComponent).is_component_tick_enabled()
              for car in active()), "Both officers suspended foot AI while driving")
    key("SpaceBar", False)
    yield from tap()
    yield from until(lambda: driver.state == u.SDBVehicleDriverState.ON_FOOT, 12, "Player did not exit")
    yield from until(lambda: not officer.get_attach_parent_actor(), 18, "Patrol did not dismount")
    check((first.get_actor_location() - pawn.get_actor_location()).length() < 1600 and
          first.get_velocity().length() < 60 and officer.get_component_by_class(
        u.SDBEnemyComponent).is_component_tick_enabled(), "Same officer resumed on foot after parking")
    wanted.clear_wanted()
    yield from wait(.3)
    check(not cars() and wanted.active_patrols == 0 and u.SystemLibrary.is_valid(vehicle),
          "Stand-down preserved the player's car")
    check(u.SystemLibrary.is_valid(first) and first.actor_has_tag("SDB.Police.StandDown"),
          "Nearby patrol remained parked after stand-down")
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
    (OUT / "PoliceCarsPIE.json").write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    if LEVEL.is_in_play_in_editor():
        LEVEL.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


assert not LEVEL.is_in_play_in_editor() and ED.get_editor_world().get_package().get_name() == MAP
OUT.mkdir(parents=True, exist_ok=True)
u.EditorPythonScripting.set_keep_python_script_alive(True)
scenario = run()
handle = u.register_slate_post_tick_callback(tick)
