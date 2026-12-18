"""Hanbit PIE. Rehearse the mission with position jumps, then sample Junho in the passenger seat."""
import json
import math
from pathlib import Path
import runpy
import time
import traceback

import unreal as u


setup = runpy.run_path(str(Path(__file__).with_name("Setup-Geumhwa.py")), run_name="route")
data, ed, pose = (setup[key] for key in ("data", "ed", "pose"))
level = u.get_editor_subsystem(u.LevelEditorSubsystem)
g, m, V = u.GameplayStatics, u.MathLibrary, u.Vector
output = setup["root"] / ".setup/ChasePartner"
output.mkdir(exist_ok=True, parents=True)
report = {"passed": False, "stages": [], "samples": []}
world = None


def save():
    (output / "report.json").write_text(json.dumps(report, indent=2), encoding="utf8")


def until(predicate, label, limit=15):
    end = time.monotonic() + limit
    while not predicate():
        if time.monotonic() > end:
            raise TimeoutError(label)
        yield


def play():
    global world
    level.editor_request_begin_play()
    yield from until(ed.get_game_world, "PIE", 60)
    world = ed.get_game_world()
    now = lambda: g.get_time_seconds(world)
    yield from until(lambda: now() > 4 and g.get_player_pawn(world, 0), "player", 60)
    groups = "ViewDistance AntiAliasing Shadow GlobalIllumination Reflection PostProcess Texture Effects Foliage Shading Landscape"
    report["groups"] = {n: u.SystemLibrary.get_console_variable_int_value("sg." + n + "Quality") for n in groups.split()}
    pc = g.get_player_controller(world, 0)
    pawn = pc.get_controlled_pawn()
    mission = pc.get_editor_property("mission")
    driver = pc.get_editor_property("vehicle_driver")
    actors = lambda cls: g.get_all_actors_of_class(world, cls)

    def stage(name):
        try:
            yield from until(lambda: str(mission.current_stage()) == name, name)
        except TimeoutError:
            report["timeout"] = [str(mission.current_stage()), pawn.get_actor_location().to_tuple(), str(driver.state)]
            raise
        report["stages"].append(name)
        save()

    def wait(seconds):
        end = now() + seconds
        yield from until(lambda: now() >= end, "clock")

    def interact():
        u.SDBWeaponEditorLibrary.send_test_key(pc, "F", True)
        yield
        u.SDBWeaponEditorLibrary.send_test_key(pc, "F", False)

    def board(key):
        car = min(actors(u.SDBDrivableVehicle), key=lambda c: (c.get_actor_location() - pose(key)).length())
        offset = car.get_editor_property("driver_door") + V(0, -32, 115)
        at = m.transform_location(car.get_actor_transform(), offset)
        pawn.set_actor_location_and_rotation(at, car.get_actor_rotation(), False, True)
        pc.set_control_rotation(car.get_actor_rotation())
        yield from wait(.95)
        yield from interact()
        yield from until(lambda: driver.state == u.SDBVehicleDriverState.DRIVING, key)
        assert driver.vehicle == car
        return car

    pawn.set_actor_location(pose("Meet"), False, True)
    yield from stage("Meet")
    mission.skip_scene()
    yield from stage("Board")
    yield from wait(.8)
    sedan = yield from board("StationCar")
    yield from stage("Drive")
    wp = u.get_world_subsystem(world, u.WorldPartitionSubsystem)
    yaw = data["club"]["yaw"]
    at = pose("Club") + m.get_forward_vector(u.Rotator(yaw=yaw)) * 4900 + V(0, 0, 45)
    chassis = sedan.get_component_by_class(u.SkeletalMeshComponent)
    start = now()
    deadline = time.monotonic() + 45
    while now() < start + 1 or not wp.is_all_streaming_completed():
        assert time.monotonic() < deadline, "streaming"
        sedan.set_actor_location_and_rotation(at, u.Rotator(yaw=yaw), False, True)
        chassis.set_physics_linear_velocity(V())
        chassis.set_physics_angular_velocity_in_degrees(V())
        yield
    yield from stage("Park")
    yield from wait(1.6)
    yield from interact()
    yield from stage("Front")
    # Let the exit transition release the pawn before bringing it to the entrance.
    yield from wait(1.4)
    pawn.set_actor_location_and_rotation(pose("Front"), u.Rotator(yaw=yaw-90), False, True)
    yield from wait(.55)
    for key, name in [("FrontInside", "Till"), ("Till", "Cross")]:
        pawn.set_actor_location_and_rotation(pose(key), u.Rotator(yaw=yaw-90), False, True)
        yield from stage(name)
        yield from wait(.35)
    mission.skip_scene()
    yield from stage("Fight")
    for actor in actors(u.Pawn):
        if actor.get_component_by_class(u.SDBEnemyComponent) and (actor.get_actor_location() - pose("Hall")).length() < 1500:
            g.apply_damage(actor, 1000, pc, pawn, None)
    yield from stage("Office")
    yield from wait(.4)
    pawn.set_actor_location(pose("Office"), False, True)
    yield from stage("Escape")
    mission.skip_scene()
    yield from stage("Yard")
    yield from wait(.35)
    for key, name in [("RearOutside", "Fence"), ("Landing", "Pickup")]:
        pawn.set_actor_location(pose(key), False, True)
        yield from stage(name)
        yield from wait(.35)
    car = yield from board("EscapeCar")
    yield from stage("Pursuit")
    partner, = [a for a in car.get_attached_actors() if a != pawn and a.get_name().startswith("BP_M01_Partner")]
    body = partner.get_component_by_class(u.SkeletalMeshComponent)
    joints = ["spine_01", "spine_02", "spine_03", "spine_04", "spine_05", "neck_01", "neck_02", "head"]
    def rotations():
        return [body.get_socket_transform(name, u.RelativeTransformSpace.RTS_PARENT_BONE_SPACE).rotation
                for name in joints]
    rest = rotations()
    report["angles_deg"] = {name: 0. for name in joints}
    report["max_step_deg"] = {name: 0. for name in joints}
    last_rotations = rest
    report["baseline"] = {name: m.inverse_transform_location(car.get_actor_transform(), body.get_socket_location(name)).to_tuple()
                          for name in joints + ["upperarm_r", "upperarm_l", "hand_r", "lowerarm_r"]}
    report["seat"] = m.inverse_transform_location(car.get_actor_transform(), body.get_socket_location("pelvis")).to_tuple()
    yield from until(lambda: isinstance(body.get_post_process_instance(), u.SDBWeaponOverlayAnimInstance),
                     "seated overlay", 25)
    overlay = body.get_post_process_instance()
    prop, = [a for a in partner.get_attached_actors() if isinstance(a, u.SDBWeaponActor)]
    mount = prop.get_parent_component()
    report["mount"] = str(mount.get_attach_socket_name())
    assert mount.get_attach_parent() == body and report["mount"] == "hand_r", report["mount"]
    glass = next(part for part in car.get_components_by_class(u.StaticMeshComponent)
                 if part.get_name() == "PassengerFrontDoorGlass")
    assert glass.get_editor_property("hidden_in_game")
    before = set(actors(u.CameraActor))
    u.SystemLibrary.execute_console_command(world, "Summon /Script/Engine.CameraActor", pc)
    camera = next(a for a in actors(u.CameraActor) if a not in before)
    camera.get_component_by_class(u.CameraComponent).set_field_of_view(68.)
    pc.set_view_target_with_blend(camera, 0.)
    captured = {}
    g.set_global_time_dilation(world, .4)
    start = now()
    previous = ""
    deadline = time.monotonic() + 35
    while now() - start < 16 and time.monotonic() < deadline:
        frame = car.get_actor_transform()
        local = lambda p: m.inverse_transform_location(frame, p)
        bone = lambda name: local(body.get_socket_location(name))
        rear = "Hold" in captured and captured["Hold"].is_file()
        pos = m.transform_location(frame, V(-113, 212, 150) if rear else V(97, 197, 131))
        focus = m.transform_location(frame, V(0, 57, 117))
        camera.set_actor_location_and_rotation(pos, m.find_look_at_rotation(pos, focus), False, True)
        clip = str(overlay.get_seated_pistol_clip())
        current_rotations = rotations()
        angles = {}
        for name, base, last, q in zip(joints, rest, last_rotations, current_rotations):
            angle = round(math.degrees(base.angular_distance(q)), 2)
            angles[name] = angle
            report["angles_deg"][name] = max(report["angles_deg"][name], angle)
            step = round(math.degrees(last.angular_distance(q)), 2)
            report["max_step_deg"][name] = max(report["max_step_deg"][name], step)
        last_rotations = current_rotations
        if clip != "None" and clip != previous:
            previous = clip
            report["samples"].append(dict(t=round(now()-start, 3), clip=clip, pelvis=bone("pelvis").to_tuple(),
                right=bone("hand_r").to_tuple(), left=bone("hand_l").to_tuple(),
                head=bone("head").to_tuple(), shoulder=bone("upperarm_r").to_tuple(),
                elbow=bone("lowerarm_r").to_tuple(), spine=bone("spine_03").to_tuple(),
                angles=angles, left_shoulder=bone("upperarm_l").to_tuple(),
                yaw=m.normalized_delta_rotator(partner.get_actor_rotation(), car.get_actor_rotation()).yaw))
            save()
        label = next((key for key in ("Hold", "Point", "Shoot") if key in clip), None)
        if label == "Point":
            if "Shoot" in captured and not rear:
                label = "Return" if now()-start > 1.41 else None
            elif now()-start < .38:
                label = "Raise"
        if rear and label:
            label = "Rear" + label
        if label and label not in captured and now() - start > .21 and all(p.is_file() for p in captured.values()):
            path = output / f"{label}-{time.time_ns()}.png"
            captured[label] = path
            u.SystemLibrary.execute_console_command(world, f'HighResShot 1280x720 filename="{path.as_posix()}"', pc)
        shots = sum("Shoot" in sample["clip"] for sample in report["samples"])
        if shots >= 2 and "RearShoot" in captured and all(p.is_file() for p in captured.values()) and "Hold" in clip:
            break
        yield
    report["images"] = {k: str(v) for k, v in captured.items()}
    assert {"Hold", "Point", "Shoot", "RearShoot"} <= captured.keys() and shots >= 2 and "Hold" in clip, report["samples"]
    g.set_global_time_dilation(world, 1.)
    rows = report["samples"]
    # Catch a large correction on any single joint, even when the seat anchor is stationary.
    assert max(report["angles_deg"].values()) < 30, report["angles_deg"]
    assert max(report["max_step_deg"].values()) < 12, report["max_step_deg"]
    assert max((V(*r["pelvis"]) - V(*report["seat"])).length() for r in rows) < 4, rows
    assert max(abs(r["yaw"] - rows[0]["yaw"]) for r in rows) < 1, rows
    assert max((V(*r["pelvis"]) - V(*rows[0]["pelvis"])).length() for r in rows) < 4, rows
    shot = next(r for r in rows if "Shoot" in r["clip"])
    assert (V(*shot["right"]) - V(*rows[-1]["right"])).length() > 12, rows
    if "Shoot_Back" in shot["clip"]:
        # The rearward clip must bring the elbow to the open front window of the mission sedan.
        assert shot["elbow"][0] > 0 and shot["elbow"][2] > 117, shot
        assert shot["right"][1] > 85, shot
    pc.set_view_target_with_blend(car, 0.)
    mission.abandon_mission()
    yield from wait(.4)
    assert not glass.get_editor_property("hidden_in_game")
    assert prop not in actors(u.SDBWeaponActor) and partner not in actors(partner_class)
    report["passed"] = True


def run():
    try:
        yield from play()
    except Exception:
        report["error"] = traceback.format_exc()
    finally:
        save()
        if world and ed.get_game_world() == world:
            level.editor_request_end_play()


def tick(dt):
    try:
        next(test)
    except StopIteration:
        perf.set_editor_property("bThrottleCPUWhenNotForeground", throttle)
        u.unregister_slate_post_tick_callback(handle)


if __name__ == "__main__":
    assert not ed.get_game_world() and not level.is_in_play_in_editor()
    assert not u.EditorLoadingAndSavingUtils.get_dirty_map_packages()
    partner_class = u.EditorAssetLibrary.load_blueprint_class(data["partner"].split(".")[0])
    perf = u.get_default_object(u.load_class(None, "/Script/UnrealEd.EditorPerformanceSettings"))
    throttle = perf.get_editor_property("bThrottleCPUWhenNotForeground")
    perf.set_editor_property("bThrottleCPUWhenNotForeground", False)
    save()
    test = run()
    handle = u.register_slate_post_tick_callback(tick)
