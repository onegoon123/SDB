"""Rendered Hanbit PIE. Launch with -SDBMissionFixture=PassengerMission.json. No saved asset edits."""
import json
import time
import traceback
from pathlib import Path
import unreal as u

ed = u.get_editor_subsystem(u.UnrealEditorSubsystem)
level = u.get_editor_subsystem(u.LevelEditorSubsystem)
g, m, v = u.GameplayStatics, u.MathLibrary, u.Vector
root = Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir())).parent
out = root / ".setup"
report = {"passed": False, "checks": []}
states = u.SDBVehicleDriverState
test_death = "SDBTestPassengerDeath" in u.SystemLibrary.get_command_line()
test_rifle = test_death or "SDBTestPassengerRifle" in u.SystemLibrary.get_command_line()


def save():
    name = "PassengerRiflePIE.json" if test_rifle else "PassengerPIE.json"
    if test_death:
        name = "SeatPassengerDeathPIE.json"
    (out / name).write_text(json.dumps(report, indent=2), encoding="utf8")


def check(value, label):
    assert value, label
    report["checks"].append(label)
    save()


def until(fn, label, limit=20):
    deadline = time.monotonic() + limit
    while not fn():
        if time.monotonic() > deadline:
            raise TimeoutError(label)
        yield


def run():
    check(hasattr(states, "RIDING") and hasattr(states, "SWITCHING_SEATS"), "new seat states loaded")
    data = json.loads((root / "Game/Content/Missions/Geumhwa/Mission.json").read_text(encoding="utf-8-sig"))
    data["points"]["RideEnd"] = [-13500, -210, 20, 180]
    data["worldPoints"].append("RideEnd")
    data["stages"] = [
        dict(id="Meet", kind="Walk", checkpoint="Meet", point="Meet", radius=180, objective="Meet"),
        dict(id="Ride", kind="Ride", point="RideEnd", radius=800, vehiclePoint="StationCar",
             partnerPoint="Jun", objective="Ride with Junho"),
        dict(id="Done", kind="Walk", point="RideEnd", radius=80, objective="Done")]
    fixtures = root / "Game/Saved/MissionTests"
    fixtures.mkdir(parents=True, exist_ok=True)
    (fixtures / "PassengerMission.json").write_text(json.dumps(data), encoding="utf8")
    assert "SDBMissionFixture=PassengerMission.json" in u.SystemLibrary.get_command_line()
    level.editor_request_begin_play()
    yield from until(ed.get_game_world, "PIE", 80)
    world = ed.get_game_world()
    now = lambda: g.get_time_seconds(world)
    yield from until(lambda: now() > 5 and g.get_player_pawn(world, 0), "pawn", 90)
    pc = g.get_player_controller(world, 0)
    pawn = pc.get_controlled_pawn()
    driver = pc.get_editor_property("vehicle_driver")
    gun = pc.get_editor_property("weapons")
    mission = pc.get_editor_property("mission")
    state = lambda: driver.get_editor_property("state")
    cmd = lambda s: u.SystemLibrary.execute_console_command(world, s, pc)
    key = lambda k, down: u.SDBWeaponEditorLibrary.send_test_key(pc, k, down)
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
        dest = out / ("Seat-" + name + "-" + str(time.time_ns()) + ".png")
        if name in ("outside", "profile", "side"):
            # Target the play viewport even if the editor opens a background asset tab.
            cmd('HighResShot 1280x720 filename="' + dest.as_posix() + '"')
        else:
            cmd("Shot ShowUI -nosuffix filename=" + dest.as_posix())
        yield from until(dest.exists, "capture")
        report[name] = dest.name
        save()

    report["script"] = mission.get_editor_property("script_file")
    check(report["script"].endswith("PassengerMission.json"), "temporary mission")
    pawn.set_actor_location(v(-3510, -1060, 116), False, True)
    yield from until(lambda: str(mission.current_stage()) == "Ride", "ride stage")
    yield from wait(1)
    origin = v(-3540, -525, 40)
    car = min(g.get_all_actors_of_class(world, u.SDBDrivableVehicle),
              key=lambda a: (a.get_actor_location() - origin).length())
    start = car.get_actor_location()
    check((start - origin).length() < 1300, "mission sedan spawned")
    local = lambda a: m.inverse_transform_location(car.get_actor_transform(), a.get_actor_location())

    def approach(right):
        offset = car.get_editor_property("passenger_door" if right else "driver_door")
        pos = m.transform_location(car.get_actor_transform(), offset + v(0, 36 if right else -36, 115))
        face = m.find_look_at_rotation(pos, car.get_actor_location())
        pawn.set_actor_location_and_rotation(pos, u.Rotator(yaw=face.yaw), False, True)
        pc.set_control_rotation(u.Rotator(yaw=face.yaw-20, pitch=-10))
        yield from wait(.85)

    yield from approach(False)
    yield from tap("F")
    check(state() == states.ON_FOOT, "driver seat reserved")
    yield from approach(True)
    yield from photo("door")
    yield from tap("F")
    yield from until(lambda: state() == states.RIDING, "right seat")
    yield from wait(.2)
    partner, = [a for a in car.get_attached_actors() if a != pawn]
    report["occupants"] = [str(local(a)) for a in (pawn, partner)]
    check(pawn.get_attach_parent_actor() == car and partner.get_attach_parent_actor() == car and
          local(pawn).y > 0 > local(partner).y, "separate seat anchors")
    key("S", True)
    key("D", True)
    yield from until(lambda: car.get_velocity().length() > 320, "NPC departure")
    yield from tap("F")
    check(state() == states.RIDING, "no passenger jump through driver door")
    rifle = test_rifle
    yield from tap("Two" if rifle else "One")
    yield from until(lambda: gun.get_editor_property("weapon_state") == u.SDBWeaponState.READY, "equip")
    body = pawn.get_component_by_class(u.SkeletalMeshComponent)
    overlay = body.get_post_process_instance()
    seated_clip = lambda: str(overlay.get_seated_pistol_clip())
    ammo = gun.get_ammo()
    if rifle:
        check(gun.get_definition().get_editor_property("weapon_type") == u.SDBWeaponType.RIFLE, "passenger rifle")
        glass = next(x for x in car.get_components_by_class(u.StaticMeshComponent) if x.get_name() == "PassengerFrontDoorGlass")
        closed = lambda: not glass.get_editor_property("hidden_in_game")
        check(not closed(), "window opened")
        bone = lambda name: m.inverse_transform_location(car.get_actor_transform(), body.get_socket_location(name))

        def sample(name):
            pose = {}
            for b in ("pelvis", "spine_03", "head", "hand_l", "hand_r", "foot_l", "foot_r"):
                loc = bone(b)
                pose[b] = [round(loc.x, 1), round(loc.y, 1), round(loc.z, 1)]
            report[name] = pose
            save()

        report["vehicle"] = car.get_name()
        center = m.inverse_transform_location(car.get_actor_transform(), u.SystemLibrary.get_component_bounds(glass)[0])
        report["window"] = [center.x, center.y, center.z]
        sample("rest")
        yield from tap("LeftMouseButton")
        check(gun.get_ammo() == ammo, "no seated rifle shot at rest")
    else:
        yield from until(lambda: seated_clip().endswith("Pistol_Hold_Idle"), "passenger idle")
    for aim, fire in [("RightMouseButton", "LeftMouseButton"), ("Gamepad_LeftShoulder", "Gamepad_RightShoulder")]:
        key(aim, True)
        yield from wait(.62)
        if rifle:
            sample("raised_" + aim)
            report["camera"] = str(pc.player_camera_manager.get_camera_rotation())
            report["yaw"] = car.get_actor_rotation().yaw
            check(gun.is_aiming() and overlay.is_fire_pose_ready(), "lean complete " + aim)
        else:
            check("Pistol_Point_" in seated_clip(), "passenger " + seated_clip())
        if test_death:
            # The mission can load before street traffic. Use a separate pawn for a deterministic external event.
            cmd("Summon /Script/Engine.DefaultPawn")
            yield
            other = g.get_actor_of_class(world, u.DefaultPawn)
            other.set_actor_location(pawn.get_actor_location()+car.get_actor_right_vector()*500, False, True)
            other.spawn_default_controller()
            cmd("Summon /Script/SDB.SDBWeaponActor")
            yield
            causer = next(a for a in g.get_all_actors_of_class(world, u.SDBWeaponActor) if not a.get_attach_parent_actor())
            causer.set_owner(other)
            if not other.get_controller():
                causer.set_editor_property("instigator", other)
            head = body.get_socket_location("head")
            side = car.get_actor_right_vector()
            hit = u.SDBVehicleDamageComponent.trace_weapon(world, head + side*180, head-side*10, other, causer)
            component = hit.to_tuple()[10]
            report["component"] = str(component)
            check(component and component.get_owner() == pawn, "passenger visibility trace")
            health = pawn.get_component_by_class(u.SDBHealthComponent)
            g.apply_point_damage(pawn, health.get_health()+1, side*-1, hit, other.get_controller(), causer, None)
            check(health.is_seated_death(), "passenger reaction")
            sample("start")
            yield from wait(.1)
            sample("early")
            yield from wait(.55)
            sample("middle")
            yield from wait(.8)
            sample("end")
            check(pawn.get_attach_parent_actor()==car and not body.is_simulating_physics("pelvis"), "player retained")
            check(report["end"]["head"][2]<report["rest"]["head"][2]-5 and
                  report["end"]["head"][1]>report["rest"]["head"][1]+8, "passenger slump")
            report["passed"]=True
            return
        if aim == "RightMouseButton":
            yield from photo("riding")
        old = gun.get_ammo()
        if rifle:
            # A synchronous screenshot can consume the next game frame. Hold the
            # input across real post-capture frames and record the observed response.
            yield
            yield
            key(fire, True)
            finish = now() + 1.25
            while gun.get_ammo() > old - 2 and now() < finish:
                yield
            key(fire, False)
            report[fire] = dict(delta=old - gun.get_ammo(), speed=car.get_velocity().length(),
                                aim=gun.is_aiming(), ready=overlay.is_fire_pose_ready())
            sample("fire_" + aim)
            check(gun.get_ammo() <= old - 2 and car.get_velocity().length() > 120, fire + " moving burst")
        else:
            yield from tap(fire)
            yield from until(lambda: "Pistol_Shoot_" in seated_clip(), "passenger shot clip", 3)
            check("Pistol_Shoot_" in seated_clip(), "passenger " + seated_clip())
            yield from wait(.27)
            check(gun.get_ammo() == old - 1 and car.get_velocity().length() > 120, fire + " moving shot")
        key(aim, False)
        if rifle:
            yield from wait(.44)
            check(abs(bone("head").y - report["rest"]["head"][1]) < 6, "returns inside " + aim)
    key("S", False)
    key("D", False)
    yield from tap("R")
    yield from until(lambda: gun.get_ammo() == ammo, "reload")
    end = v(*data["points"]["RideEnd"][:3])
    report["route"] = []
    for _ in range(48):
        p = car.get_actor_location()
        report["route"].append([round(p.x), round(p.y), round(car.get_velocity().length())])
        save()
        if (p-end).length() < 805 and car.get_velocity().length() < 15:
            break
        yield from wait(.6)
    check((car.get_actor_location()-end).length() < 805 and car.get_velocity().length() < 45, "arrived and stopped")
    yield from wait(.4)
    if rifle:
        sample("reloaded")
        # An independent PIE camera frames the opening while the car is parked.
        cmd("Summon /Script/Engine.CameraActor")
        yield from until(lambda: g.get_actor_of_class(world, u.CameraActor), "test camera")
        camera = g.get_actor_of_class(world, u.CameraActor)
        def frame(offset, focus):
            at = lambda p: m.transform_location(car.get_actor_transform(), p)
            camera.set_actor_location_and_rotation(at(offset), m.find_look_at_rotation(at(offset), at(focus)), False, True)
            pc.set_view_target_with_blend(camera, 0.0)
        frame(center + v(-205, 40, 23), center + v(14, 12, 0))
        yield from wait(.25)
        key("RightMouseButton", True)
        yield from wait(.72)
        sample("window_pose")
        yield from photo("outside")
        frame(center + v(70, 185, 7), center)
        yield
        yield from photo("profile")
        frame(center + v(-18, -240, 5), center)
        yield from wait(.88)
        sample("right_pose")
        old = gun.get_ammo()
        yield from tap("LeftMouseButton")
        yield from until(lambda: gun.get_ammo() < old, "side shot", 3)
        frame(center + v(95, 196, 10), center)
        yield
        yield from photo("side")
        check(report["right_pose"]["head"][1] > center.y and
              min(report["right_pose"][b][1] for b in ("hand_l", "hand_r")) > center.y,
              "right side lean and shot")
        yield from wait(.65)
        check(not gun.is_aiming() and not overlay.is_fire_pose_ready(), "no turn through cabin")
        key("RightMouseButton", False)
        pc.set_view_target_with_blend(car, 0.0)
        yield from tap("Gamepad_DPad_Right")
        yield from until(lambda: gun.get_definition() and gun.get_definition().get_editor_property("weapon_type") == u.SDBWeaponType.PISTOL
                         and gun.get_editor_property("weapon_state") == u.SDBWeaponState.READY, "pad to pistol", 7)
        check(closed(), "glass restored on switch")
        yield from tap("Gamepad_DPad_Left")
        yield from until(lambda: gun.get_definition() and gun.get_definition().get_editor_property("weapon_type") == u.SDBWeaponType.RIFLE
                         and gun.get_editor_property("weapon_state") == u.SDBWeaponState.READY, "pad to rifle", 7)
        check(not closed(), "glass reopened")
        check(report["window_pose"]["head"][1] > center.y and report["window_pose"]["head"][1] > report["rest"]["head"][1] + 25,
              "head beyond passenger window")
    yield from tap("Gamepad_FaceButton_Top")
    yield from until(lambda: state() == states.ON_FOOT and str(mission.current_stage()) == "Done", "ride exit")
    check(local(pawn).y > 85 and not partner.get_attach_parent_actor(), "right exit and mission advance")
    if rifle:
        check(closed(), "glass restored on exit")
    path = report["partner_after_exit"] = []
    for _ in range(22):
        q = local(partner)
        path.append([round(q.x), round(q.y), round(q.z)])
        yield from wait(.10)
    check(all(abs(z) < 45 and (abs(x) > 230 or abs(y) > 98) for x, y, z in path)
          and path[-1][1] > 98, "partner walks around the car")
    yield from approach(True)
    yield from tap("F")
    yield from until(lambda: state() == states.SWITCHING_SEATS, "switching")
    yield from wait(.48)
    yield from photo("switch")
    yield from until(lambda: state() == states.DRIVING, "driving")
    check(local(pawn).y < 0 and not driver.get_editor_property("passenger_side"), "right to left transfer")
    yield from tap("F")
    yield from until(lambda: state() == states.ON_FOOT, "left exit")
    check(local(pawn).y < -85, "driver exit")
    yield from approach(False)
    yield from tap("F")
    yield from until(lambda: state() == states.DRIVING, "left re-entry")
    check(local(pawn).y < 0, "driver door entry")
    if rifle:
        yield from wait(.25)
        yield from tap("Two")
        yield from wait(.3)
        check(gun.get_editor_property("weapon_state") == u.SDBWeaponState.HOLSTERED, "driver cannot select rifle")
    report["passed"] = True


def tick(_dt):
    try:
        next(scenario)
        return
    except StopIteration:
        pass
    except Exception:
        report["error"] = traceback.format_exc()
        world = ed.get_game_world()
        if world and (pc := g.get_player_controller(world, 0)):
            report["state"] = str(pc.get_editor_property("vehicle_driver").get_editor_property("state"))
            report["mission"] = str(pc.get_editor_property("mission").current_stage())
            report["position"] = str(pc.get_controlled_pawn().get_actor_location())
        u.log_error(report["error"])
    save()
    u.unregister_slate_post_tick_callback(handle)
    if level.is_in_play_in_editor():
        level.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


assert not level.is_in_play_in_editor() and ed.get_editor_world().get_package().get_name() == "/Game/Maps/L_SDB_HanbitOpenWorld"
u.EditorPythonScripting.set_keep_python_script_alive(True)
scenario = run()
handle = u.register_slate_post_tick_callback(tick)
