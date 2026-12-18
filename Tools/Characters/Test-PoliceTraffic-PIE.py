"""Run in a dedicated rendered Hanbit editor. Track real vehicles through dispatch and stand-down."""

import json
from pathlib import Path
import runpy
import time
import traceback

import unreal as u


ED = u.get_editor_subsystem(u.UnrealEditorSubsystem)
LEVEL = u.get_editor_subsystem(u.LevelEditorSubsystem)
OUT = Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir())).parent / ".setup"
VIEW = runpy.run_path(str(OUT.parent / "Tools/Characters/PoliceSpawnView.py"))
G, V = u.GameplayStatics, u.Vector
REPORT = dict(passed=False, nearby_losses=[], visible_losses=[], visible_entries=[], samples=0)


def run():
    # Load vehicle classes before PIE so unattended map streaming does not starve the traffic pool.
    classes = [u.EditorAssetLibrary.load_blueprint_class(f"/Game/Vehicles/{model}/BP_SDB{model}")
               for model in ("Sedan", "SportSedan", "CompactVan", "Hatchback", "Taxi")]
    assert all(classes)
    LEVEL.editor_request_begin_play()
    deadline = time.monotonic() + 150
    while True:
        world = ED.get_game_world()
        if world and G.get_player_pawn(world, 0) and G.get_time_seconds(world) > 6:
            break
        assert time.monotonic() < deadline, "PIE startup timed out"
        yield
    pc = G.get_player_controller(world, 0)
    pawn = pc.get_controlled_pawn()
    wanted = pc.get_component_by_class(u.SDBWantedComponent)
    now = lambda: G.get_time_seconds(world)
    tagged = lambda tag: G.get_all_actors_with_tag(world, tag)
    traffic = lambda: tagged("SDB.Hanbit.TrafficCar")
    patrols = lambda: tagged("SDB.Police.Patrol")
    command = lambda cmd: u.SystemLibrary.execute_console_command(world, cmd, pc)
    pawn.set_actor_location(V(6500, 180, 130), False, True)
    pc.set_control_rotation(u.Rotator(pitch=-6))
    command("DisableAllScreenMessages")
    start = now()
    while now() < start + 3 or len(traffic()) < 5:
        assert now() < start + 90, "Traffic missing"
        yield

    prev = {}
    last = now()
    def sample():
        nonlocal last, prev
        here = pawn.get_actor_location()
        current = {}
        for car in traffic():
            key = car.get_name()
            pos = car.get_actor_location()
            visible = not VIEW["outside_camera"](pc, car)
            current[key] = pos, visible, (pos - here).length()
        limit = 600 + (now() - last) * 5000
        for key, (pos, visible, distance) in prev.items():
            if key in current and (pos - current[key][0]).length() < limit:
                continue
            event = [key, round(now() - start, 2), round(distance)]
            if distance <= 18200:
                REPORT["nearby_losses"].append(event)
            if visible:
                REPORT["visible_losses"].append(event)
        if prev:
            for key, (pos, visible, distance) in current.items():
                if visible and (key not in prev or (pos - prev[key][0]).length() >= limit):
                    REPORT["visible_entries"].append([key, round(now() - start, 2), round(distance)])
        last, prev = now(), current
        REPORT["samples"] += 1

    def observe(seconds):
        end = now() + seconds
        while now() < end:
            yield
            sample()

    def photo(label):
        dest = OUT / f"PoliceTraffic-{label}-{time.time_ns()}.png"
        command(f"Shot ShowUI -nosuffix filename={dest.as_posix()}")
        yield from observe(.4)
        assert dest.exists(), label
        REPORT[label] = dest.name

    sample()
    wanted.report_crime(u.SDBCrime.VEHICLE_THEFT)
    before = set(prev)
    while not patrols():
        assert now() < start + 20, "Dispatch timed out"
        yield from observe(.01)
    car, = patrols()
    officer, = car.get_attached_actors()
    origin = car.get_actor_location()
    velocity = car.get_component_by_class(u.SkeletalMeshComponent).get_physics_linear_velocity()
    REPORT.update(initial_civilians=len(before), retained_at_dispatch=len(before.intersection(prev)),
                  initial_kmh=round(velocity.length() * .036, 1),
                  spawn_cm=round((origin - pawn.get_actor_location()).length()),
                  hidden=VIEW["outside_camera"](pc, car))
    command("Summon /Script/Engine.CameraActor")
    camera = G.get_actor_of_class(world, u.CameraActor)
    pc.set_view_target_with_blend(camera, 0)
    def watch():
        center = car.get_actor_location() + V(0, 0, 90)
        eye = center - car.get_actor_right_vector() * 850 + car.get_actor_forward_vector() * 460 + V(0, 0, 260)
        camera.set_actor_location_and_rotation(eye, u.MathLibrary.find_look_at_rotation(eye, center), False, True)

    while officer.get_attach_parent_actor():
        assert now() < start + 32, "No dismount"
        watch()
        if "approach" not in REPORT and (car.get_actor_location() - origin).length() > 2600:
            yield from photo("approach")
        yield from observe(.01)
    watch()
    REPORT.update(travel_cm=round((car.get_actor_location() - origin).length()),
                  arrival_cm=round((car.get_actor_location() - pawn.get_actor_location()).length()))
    yield from photo("parked")
    assert not VIEW["outside_camera"](pc, car), "Parked car out of shot"
    wanted.clear_wanted()
    yield from observe(2.5)
    REPORT.update(car_preserved=u.SystemLibrary.is_valid(car), officer_preserved=u.SystemLibrary.is_valid(officer))
    yield from photo("cleared")
    assert wanted.active_patrols == 0
    # Keep the entire traffic area on screen long enough for the pool to refresh.
    camera.set_actor_location_and_rotation(pawn.get_actor_location() + V(0, 0, 60000),
                                           u.Rotator(pitch=-90), False, True)
    yield from observe(8)
    if REPORT["car_preserved"]:
        pawn.set_actor_location(V(-10400, 900, 130), False, True)
        yield from observe(3)
        assert u.SystemLibrary.is_valid(car), "Distant visible patrol was removed"
        pc.set_view_target_with_blend(pawn, 0)
        pc.set_control_rotation(u.Rotator(yaw=180))
        yield from observe(4)
        assert not u.SystemLibrary.is_valid(car), "Hidden distant patrol never released"
    REPORT["completed"] = True
    REPORT["passed"] = (REPORT["hidden"] and REPORT["spawn_cm"] >= 9850 and REPORT["initial_kmh"] > 5
                        and REPORT["travel_cm"] > 6000 and REPORT["arrival_cm"] < 1550
                        and REPORT["car_preserved"] and REPORT["officer_preserved"]
                        and not any(REPORT[k] for k in ("nearby_losses", "visible_losses", "visible_entries")))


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
    (OUT / "PoliceTrafficPIE.json").write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    if LEVEL.is_in_play_in_editor():
        LEVEL.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


assert not LEVEL.is_in_play_in_editor() and ED.get_editor_world().get_name() == "L_SDB_HanbitOpenWorld"
OUT.mkdir(parents=True, exist_ok=True)
u.EditorPythonScripting.set_keep_python_script_alive(True)
scenario = run()
handle = u.register_slate_post_tick_callback(tick)
