"""Dedicated offscreen editor. Start on Integration for gunfire or Hanbit for pursuit."""
from pathlib import Path
import json
import math
import runpy
import time
import traceback
import unreal as u


root = Path(u.Paths.project_dir()).resolve().parent
ed = u.get_editor_subsystem(u.UnrealEditorSubsystem)
level = u.get_editor_subsystem(u.LevelEditorSubsystem)
g, V = u.GameplayStatics, u.Vector
high = runpy.run_path(str(root / "Tools/World/HanbitCity/P75/Quality.py"))["high"]
outside = runpy.run_path(str(root / "Tools/Characters/PoliceSpawnView.py"))["outside_camera"]
scene = ed.get_editor_world().get_package().get_name().split("/")[-1]
city = scene == "L_SDB_HanbitOpenWorld"
assert city or scene == "L_SDB_Integration"
args = u.SystemLibrary.get_command_line().lower()
assert "-renderoffscreen" in args and not ed.get_game_world()
report = dict(scene=scene, rendered="-nullrhi" not in args, checks=[], passed=False)
output = root / ".setup" / ("PoliceSquadCity.json" if city else "PoliceSquadFoot.json")


def check(value, label):
    if not value:
        raise AssertionError(label)
    report["checks"].append(label)


def run():
    report["editor"] = high(ed.get_editor_world())
    if not city:
        runpy.run_path(str(root / "Tools/Core/Check-Editor.py"))
        check(True, "Saved project references")
    level.editor_request_begin_play()
    while not ed.get_game_world():
        yield
    world = ed.get_game_world()
    report["game"] = high(world)
    now = lambda: g.get_time_seconds(world)

    def wait(seconds):
        end = now() + seconds
        while now() < end:
            yield

    def frame_sample(label):
        if not report["rendered"]:
            return
        timings = []
        start = last = time.perf_counter()
        while last - start < 10:
            yield
            t = time.perf_counter()
            timings.append(t - last)
            last = t
        slow = sorted(timings, reverse=True)[:math.ceil(len(timings) / 100)]
        report[label] = dict(frames=len(timings), fps=len(timings)/sum(timings), low1=len(slow)/sum(slow))

    yield from wait(5 if city else 1)
    pc = g.get_player_controller(world, 0)
    pawn = pc.get_controlled_pawn()
    wanted = pc.get_component_by_class(u.SDBWantedComponent)
    report["viewport"] = list(pc.get_viewport_size())
    report["settings"] = {k: u.SystemLibrary.get_console_variable_float_value(k) for k in
                          ("t.MaxFPS", "r.VSync", "r.ScreenPercentage", "r.AntiAliasingMethod")}
    report["location"] = pawn.get_actor_location().to_tuple()
    check(min(report["viewport"]) > 0, "Camera viewport available for offscreen dispatch")
    pawn.set_editor_property("can_be_damaged", False)
    police = lambda: g.get_all_actors_with_tag(world, "SDB.Police")
    cars = lambda: g.get_all_actors_with_tag(world, "SDB.Police.Patrol")
    brain = lambda p: p.get_component_by_class(u.SDBEnemyComponent)

    def player_visual(actor):
        return next((c.get_editor_property("child_actor") for c in actor.get_components_by_class(u.ChildActorComponent)
                     if c.get_name() == "KHAppearance"), None)

    def check_visuals():
        officers = police()
        report["officer_classes"] = [p.get_class().get_name() for p in officers]
        check(bool(player_visual(pawn)), "Player still has the original appearance")
        check(officers and all(p.get_component_by_class(u.SDBNPCComponent).get_editor_property("appearance_ready")
                               for p in officers), "Officer crowd outfits ready")
        check(not any(player_visual(p) for p in officers), "No duplicate player visuals on officers")
        cameras = [c for p in officers for c in p.get_components_by_class(u.ActorComponent)
                   if isinstance(c, (u.CameraComponent, u.SpringArmComponent)) or c.get_name() == "GameplayCamera"]
        check(cameras and not any(c.is_component_tick_enabled() for c in cameras), "Officer cameras not ticking")

    if city:
        pawn.set_actor_location(V(-2125, -1140, 130), False, True)
        yield from wait(2)
        driver = pc.get_editor_property("vehicle_driver")
        car = g.get_all_actors_with_tag(world, "SDB.Station.Sedan")[0]
        door = car.get_editor_property("driver_door")
        pos = u.MathLibrary.transform_location(car.get_actor_transform(), door + V(0, -30, 115))
        pawn.set_actor_location(pos, False, True)
        pc.set_control_rotation(u.Rotator(yaw=car.get_actor_rotation().yaw, pitch=-6))
        yield from wait(1.2)
        key = lambda name, down: u.SDBWeaponEditorLibrary.send_test_key(pc, name, down)

        def tap():
            key("F", True)
            yield
            key("F", False)
            yield

        yield from tap()
        yield from wait(5)
        check(driver.state == u.SDBVehicleDriverState.DRIVING, "Boarded the station sedan")
        yield from frame_sample("parked_before_dispatch")
        # Interrupt the first call after the crew is built but before the car
        # exists. Only fully dispatched officers may be targetable or tagged.
        wanted.report_crime(u.SDBCrime.PUBLIC_GUNFIRE)
        end = now() + 20
        pending = []
        while now() < end and not cars():
            pending = [p for p in g.get_all_actors_of_class(world, u.Pawn)
                       if brain(p) and brain(p).is_police_officer()]
            if len(pending) == 2:
                break
            yield
        check(len(pending) == 2 and not police() and not cars() and not wanted.active_patrols and
              all(p.get_editor_property("hidden") and not p.get_actor_enable_collision() and
                  not brain(p).is_component_tick_enabled() for p in pending), "Staged crew isolated")
        wanted.clear_wanted()
        yield from wait(.4)
        check(not any(u.SystemLibrary.is_valid(p) for p in pending) and not cars() and not police(),
              "Clear wanted retires incomplete dispatch")
    else:
        for p in g.get_all_actors_of_class(world, u.Pawn):
            if brain(p):
                p.destroy_actor()

    wanted.report_crime(u.SDBCrime.KILL_CITIZEN)
    check(wanted.is_report_pending(), "Lethal report queued")
    start = now()
    arrivals = report["arrivals"] = []
    origins = {}
    count = 3 if city else 4
    while len(arrivals) < count and now() < start + 35:
        for actor in cars() if city else police():
            if actor not in origins:
                origins[actor] = actor.get_actor_location()
                arrivals.append(now() - start)
                check(outside(pc, actor), "Offscreen arrival " + str(len(arrivals)))
        yield
    report["wanted"] = str(wanted.level)
    gaps = (2.5, 4.) if city else (.8, .8, 2.)
    check(len(arrivals) == count and all(b-a >= delay-.01 for a, b, delay in zip(arrivals, arrivals[1:], gaps)),
          "Staggered lethal dispatch")
    if city:
        check(wanted.active_patrols == 3 and len(police()) == 6 and
              all(p.get_attach_parent_actor() and not brain(p).is_component_tick_enabled()
                  and not p.get_editor_property("hidden") and p.get_actor_enable_collision() for p in police()),
              "Three units and six riders with foot AI suspended")
        check(all(p.get_component_by_class(u.SDBNPCComponent).get_editor_property("appearance_ready")
                  for p in police()), "Rider outfits ready at dispatch")
        check(all(p.get_component_by_class(u.CapsuleComponent).get_collision_enabled() == u.CollisionEnabled.NO_COLLISION
                  and any(m.get_collision_enabled() == u.CollisionEnabled.QUERY_ONLY
                          and m.get_collision_response_to_channel(u.CollisionChannel.ECC_VISIBILITY) ==
                          u.CollisionResponseType.ECR_BLOCK
                          for m in p.get_components_by_class(u.SkeletalMeshComponent)) for p in police()),
              "Seated riders expose posed hit bodies without standing capsules")
        def wheel_intervals():
            return [(round((c.get_actor_location()-pawn.get_actor_location()).length()),
                     c.get_component_by_class(u.SkeletalMeshComponent).get_component_tick_interval())
                    for c in origins]

        yield from wait(.35)
        check_visuals()
        report["approach_intervals"] = wheel_intervals()
        check(any(distance > 8000 and abs(interval-1/15) < .001
                  for distance, interval in report["approach_intervals"]), "Distant wheel animation at 15 Hz")
        yield from frame_sample("parked_during_pursuit")
        start_car = car.get_actor_location()
        key("W", True)
        yield from wait(2.5)
        key("W", False)
        key("SpaceBar", True)
        yield from wait(4)
        check((car.get_actor_location()-start_car).length() > 250, "Player drove")
        report["travel_cm"] = [(a.get_actor_location()-x).length() for a, x in origins.items()]
        check(min(report["travel_cm"]) > 300, "All three patrols moved")
        key("SpaceBar", False)
        yield from tap()
        end = now() + 30
        while now() < end and not any(not p.get_attach_parent_actor() for p in police()):
            yield
        yield from wait(3)
        check(any(not p.get_attach_parent_actor() and brain(p).is_component_tick_enabled()
                  for p in police()), "Police resumed pursuit on foot")
        foot = [p for p in police() if not p.get_attach_parent_actor()]
        check(all(p.get_actor_enable_collision() and p.get_component_by_class(u.CapsuleComponent).get_collision_enabled()
                  != u.CollisionEnabled.NO_COLLISION for p in foot), "Walking collision restored after dispatch")
        check(all(p.get_controller().get_component_by_class(u.SDBWeaponComponent) and
                  any(isinstance(m.get_post_process_instance(), u.SDBWeaponOverlayAnimInstance)
                      for m in p.get_components_by_class(u.SkeletalMeshComponent)) for p in foot),
              "Dismounted officers retained weapon overlays")
        report["arrival_intervals"] = wheel_intervals()
        check(any(distance < 4000 and interval == 0 for distance, interval in report["arrival_intervals"]),
              "Close wheel animation back at full rate")
    else:
        yield from wait(2)
        officers = police()
        check(len(officers) == 4 and all(brain(p).is_pistol_enemy() for p in officers), "Four pistol officers")
        check_visuals()
        guns = [p.get_controller().get_component_by_class(u.SDBWeaponComponent) for p in officers]
        initial = [gun.shots_fired for gun in guns]
        last = sum(initial)
        shots = report["shots"] = []
        # Measure displacement across each original approach line while the player stands still.
        lateral = report["lateral_cm"] = [0.] * count
        center = pawn.get_actor_location()
        end = now() + 15
        while now() < end:
            for i, (officer, origin) in enumerate(origins.items()):
                dx, dy = origin.x-center.x, origin.y-center.y
                move = officer.get_actor_location()-origin
                lateral[i] = max(lateral[i], abs(dx*move.y-dy*move.x)/math.hypot(dx, dy))
            total = sum(gun.shots_fired for gun in guns)
            if total > last:
                shots.extend([now()] * (total-last))
                last = total
            yield
        report["per_officer"] = [gun.shots_fired - n for gun, n in zip(guns, initial)]
        check(sum(n > 0 for n in report["per_officer"]) >= 2, "Multiple shooters")
        check(max(lateral[1:]) > 200, "Support moved across its original approach line")
        check(min(b-a for a, b in zip(shots, shots[1:])) >= .239, "Shared fire interval")
        check(len(police()) == count, "Stayed within foot cap")
    if report["rendered"]:
        target = min((p for p in police() if not p.get_attach_parent_actor()),
                     key=lambda p: (p.get_actor_location()-pawn.get_actor_location()).length())
        u.SystemLibrary.execute_console_command(world, "DisableAllScreenMessages", pc)
        u.SystemLibrary.execute_console_command(world, "Summon /Script/Engine.CameraActor", pc)
        yield
        camera = g.get_actor_of_class(world, u.CameraActor)
        center = target.get_actor_location()
        eye = center + (pawn.get_actor_location()-center) * .42 + V(0, 0, 325)
        camera.set_actor_location_and_rotation(eye, u.MathLibrary.find_look_at_rotation(eye, center), False, True)
        pc.set_view_target_with_blend(camera, 0)
        yield from wait(.6)
        image = output.with_suffix(".png")
        u.SystemLibrary.execute_console_command(world, 'Shot -nosuffix filename=' + image.as_posix(), pc)
        yield from wait(.5)
    wanted.clear_wanted()
    yield from wait(.3)
    check(not wanted.active_patrols and (all(c.actor_has_tag("SDB.Police.StandDown") for c in cars())
          if city else not police()), "Stand down")
    report["passed"] = True


scenario = run()
deadline = time.monotonic() + 360


def tick(dt):
    try:
        assert time.monotonic() < deadline, "PIE timeout"
        next(scenario)
        return
    except StopIteration:
        pass
    except Exception:
        report["error"] = traceback.format_exc()
    u.unregister_slate_post_tick_callback(handle)
    output.write_text(json.dumps(report, indent=2), encoding="utf8")
    if ed.get_game_world():
        level.editor_request_end_play()

    def after(delta):
        if ed.get_game_world():
            return
        u.unregister_slate_post_tick_callback(cleanup)
        utils = u.EditorLoadingAndSavingUtils
        if not (utils.get_dirty_map_packages() or utils.get_dirty_content_packages()):
            u.EditorPythonScripting.set_keep_python_script_alive(False)

    cleanup = u.register_slate_post_tick_callback(after)


u.EditorPythonScripting.set_keep_python_script_alive(True)
handle = u.register_slate_post_tick_callback(tick)
