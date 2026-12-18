"""Exercise both sides of live Hanbit traffic in rendered PIE without editing the level."""
import json
import time
import traceback
from pathlib import Path
import unreal as u

editor = u.get_editor_subsystem(u.UnrealEditorSubsystem)
level = u.get_editor_subsystem(u.LevelEditorSubsystem)
g, m, v = u.GameplayStatics, u.MathLibrary, u.Vector
out = Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir())).parent / ".setup"
report = dict(passed=False, checks=[])


def save():
    (out / "CarjackPIE.json").write_text(json.dumps(report, indent=2), encoding="utf8")


def check(ok, label):
    assert ok, label
    report["checks"].append(label)
    save()


def until(test, label, timeout=15):
    deadline = time.monotonic() + timeout
    while not test():
        assert time.monotonic() < deadline, label
        yield


def run():
    s = u.SDBVehicleDriverState
    check(hasattr(s, "CARJACKING"), "carjacking module loaded")
    level.editor_request_begin_play()
    yield from until(editor.get_game_world, "PIE", 80)
    w = editor.get_game_world()
    now = lambda: g.get_time_seconds(w)
    yield from until(lambda: now() > 4 and g.get_player_pawn(w, 0), "pawn", 90)
    pc = g.get_player_controller(w, 0)
    pawn = pc.get_controlled_pawn()
    ctrl = pc.get_editor_property("vehicle_driver")
    wanted = pc.get_editor_property("wanted")
    state = lambda: ctrl.get_editor_property("state")
    key = lambda k, down: u.SDBWeaponEditorLibrary.send_test_key(pc, k, down)
    cars = lambda: g.get_all_actors_with_tag(w, "SDB.Hanbit.TrafficCar")
    groups = "ViewDistance AntiAliasing Shadow GlobalIllumination Reflection PostProcess Texture Effects Foliage Shading Landscape"
    report["groups"] = {n: u.SystemLibrary.get_console_variable_int_value("sg." + n + "Quality") for n in groups.split()}
    check(set(report["groups"].values()) == {2}, "High")

    def wait(t):
        end = now() + t
        yield from until(lambda: now() >= end, "PIE clock")

    def tap(k):
        key(k, True)
        yield
        key(k, False)
        yield

    def photo(name):
        dest = out / ("Carjack-" + name + "-" + str(time.time_ns()) + ".png")
        u.SystemLibrary.execute_console_command(w, "Shot ShowUI -nosuffix filename=" + dest.as_posix(), pc)
        yield from until(dest.exists, "capture")
        report[name] = dest.name
        save()

    pawn.set_actor_location(v(24400, 910, 118), False, True)
    yield from until(lambda: len(cars()) >= 5, "Hanbit traffic", 100)
    # Include the assembled outfit, not the temporary loading mannequin.
    yield from until(lambda: sum(a.get_component_by_class(u.SDBNPCComponent).get_editor_property("appearance_ready")
        for car in cars() for a in car.get_attached_actors() if a.actor_has_tag("Driver")) >= 4, "outfits", 80)
    for side, sign, button in [("Passenger", 1, "Gamepad_FaceButton_Top"), ("Driver", -1, "F")]:
        wanted.clear_wanted()
        data = report[side] = dict(attempts=[], samples=[])
        tries = {}
        deadline = now() + 50
        while state() == s.ON_FOOT and now() < deadline:
            options = [c for c in cars() if c.get_velocity().length() < 35 and
                       any(a.actor_has_tag("Driver") and a.get_component_by_class(u.SDBNPCComponent).get_editor_property("appearance_ready") for a in c.get_attached_actors()) and
                       (c.get_actor_location() - pawn.get_actor_location()).length() < 19000 and
                       tries.get(c, 0) < 3]
            if not options:
                yield
                continue
            car = min(options, key=lambda c: (tries.get(c, 0), (c.get_actor_location()-pawn.get_actor_location()).length()))
            tries[car] = tries.get(car, 0) + 1
            citizen, = [a for a in car.get_attached_actors() if a.actor_has_tag("Driver")]
            door = car.get_editor_property(side.lower() + "_door")
            start = m.transform_location(car.get_actor_transform(), door + v(0, sign*(10, 40, 0)[tries[car]-1], 115))
            yaw = car.get_actor_rotation().yaw - sign*90
            pawn.set_actor_location_and_rotation(start, u.Rotator(yaw=yaw), False, True)
            pc.set_control_rotation(u.Rotator(yaw=yaw + sign*24, pitch=-13))
            yield from wait(.8)
            # Mover can restore its last safe position when streaming a distant intersection.
            if (car not in cars() or car.get_velocity().length() > 40 or
                    (pawn.get_actor_location() - start).length() > 75 or
                    (car.get_actor_location() - pawn.get_actor_location()).length() > 280 or
                    citizen not in car.get_attached_actors()):
                continue
            seated = next(a for a in citizen.get_components_by_class(u.SkeletalMeshComponent)
                          if a.get_name() == "SkeletalMesh")
            data["grip_cm"] = (seated.get_socket_location("hand_l") - seated.get_socket_location("hand_r")).length()
            data["attempts"].append(car.get_name())
            if len(data["attempts"]) == 1:
                yield from photo(side + "Door")
            yield from tap(button)
        check(state() == s.CARJACKING and ctrl.get_editor_property("vehicle") == car, side + " takeover")
        check(20 < data["grip_cm"] < 46, side + " driver holds rim with separated hands")
        check(car.actor_has_tag("SDB.Hanbit.Claimed") and car not in cars(), side + " AI released")
        check(pawn.get_attach_parent_actor() == car and citizen.get_attach_parent_actor() == car,
              side + " both actors attached")
        mesh = pawn.get_component_by_class(u.SkeletalMeshComponent)
        victim = next(a for a in citizen.get_components_by_class(u.SkeletalMeshComponent) if a.get_name() == "SkeletalMesh")
        panels = {a.get_name(): a for a in car.get_components_by_class(u.StaticMeshComponent)}
        expected = "SDB_AS_Jack_Vehicle_" + ("Passenger_" if sign > 0 else "")
        clip = lambda body: body.get_anim_instance().get_animation_asset().get_name()
        check(clip(mesh) == expected + "Attacker", side + " player clip")
        base = car.get_actor_location()
        start = now()
        poses = set()
        key("W", True)
        try:
            yield from tap(button)
            while state() == s.CARJACKING:
                t = now() - start
                assert t < 8, "stalled interaction"
                crossing = expected + "Victim" not in poses
                poses.add(clip(victim))
                a = abs(panels[side + "FrontDoor"].get_editor_property("relative_rotation").yaw)
                hip = m.inverse_transform_location(car.get_actor_transform(), victim.get_socket_location("pelvis"))
                if sign > 0 and crossing:
                    data["cross_max"] = max(data.get("cross_max", -100), round(hip.y))
                if not data["samples"] or t >= data["samples"][-1][0] + .07:
                    data["samples"].append([round(t, 2), round(a), round(hip.y), round(hip.z)])
                for moment, label in [(1.18, "Reach"), (1.68, "Out")]:
                    if t >= moment and side + label not in report:
                        yield from photo(side + label)
                yield
        finally:
            key("W", False)
        data["clips"] = sorted(poses)
        data["duration"] = now() - start
        check(expected + "Victim" in poses and (sign < 0 or "SDB_AS_Switch_Driver_To_Passenger" in poses),
              side + " NPC clips")
        rows = data["samples"]
        check(max(r[1] for r in rows) > 45 and rows[-1][1] < 3, side + " door opened and closed")
        check(rows[0][2] < -10 and rows[-1][2] * sign > 125, side + " NPC crossed doorway")
        check((car.get_actor_location()-base).length() < 32, side + " pedals locked")
        check(citizen.get_attach_parent_actor() is None and citizen.actor_has_tag("Displaced"), side + " NPC released")
        if sign > 0:
            check(data["cross_max"] < 115, "no jump between the crossover and extraction clips")
            check(state() == s.SWITCHING_SEATS, "player transfers to driver seat")
        yield from until(lambda: state() == s.DRIVING, "handoff")
        check(ctrl.get_editor_property("vehicle") == car and not ctrl.get_editor_property("passenger_side"),
              side + " same vehicle")
        movement = car.get_component_by_class(u.ChaosWheeledVehicleMovementComponent)
        key("W", True)
        try:
            yield from wait(.55)
            data["travel"] = (car.get_actor_location() - base).length()
            check(movement.get_throttle_input() > .45 and data["travel"] > 3, side + " player drives")
        finally:
            key("W", False)
        key("SpaceBar", True)
        try:
            yield from until(lambda: car.get_velocity().length() < 40, "stop")
            yield from tap("F")
        finally:
            key("SpaceBar", False)
        yield from until(lambda: state() == s.ON_FOOT, "exit")
        yield from wait(.6)
        check(not pawn.get_attach_parent_actor(), side + " exited")
        if sign < 0:
            yield from tap("F")
            check(state() == s.ENTERING, "empty vehicle uses ordinary entry")
            yield from until(lambda: state() == s.DRIVING, "empty entry")
            yield from tap("F")
            yield from until(lambda: state() == s.ON_FOOT, "empty exit")
    report["passed"] = True


def tick(_dt):
    try:
        next(task)
        return
    except StopIteration:
        pass
    except Exception:
        report["error"] = traceback.format_exc()
        u.log_error(report["error"])
    save()
    u.unregister_slate_post_tick_callback(handle)
    if level.is_in_play_in_editor():
        level.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


assert not level.is_in_play_in_editor() and editor.get_editor_world().get_package().get_name() == "/Game/Maps/L_SDB_HanbitOpenWorld"
u.EditorPythonScripting.set_keep_python_script_alive(True)
task = run()
handle = u.register_slate_post_tick_callback(tick)
