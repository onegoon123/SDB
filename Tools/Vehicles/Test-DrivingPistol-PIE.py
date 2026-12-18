"""Verify live keyboard and gamepad pistol input from the driver's seat."""

import json
import runpy
import time
import traceback
from pathlib import Path

import unreal as u


SUITE = runpy.run_path(str(Path(__file__).with_name("Test-SedanDamage-PIE.py")))
Trial, LEVEL, EDITOR, until = (SUITE[key] for key in ("Trial", "LEVEL", "EDITOR", "until"))
OUTPUT = SUITE["OUTPUT"].with_name("DrivingPistolPIE.json")
REPORT = {"passed": False, "checks": []}
V = u.Vector
STATE = u.SDBWeaponState
VEHICLE = u.SDBVehicleDriverState


def check(condition, message):
    if not condition:
        raise AssertionError(message)
    REPORT["checks"].append(message)
    u.log(f"SDB_DRIVING_PISTOL: {message}")


def align_chase_camera(trial):
    camera = trial.pc.player_camera_manager
    for key, aligned in (
        ("MouseX", lambda: abs(u.MathLibrary.normalize_axis(camera.get_camera_rotation().yaw - trial.car.get_actor_rotation().yaw)) < 2.8),
        ("MouseY", lambda: camera.get_camera_rotation().pitch >= 0),
    ):
        deadline = time.monotonic() + 9
        try:
            while not aligned():
                if time.monotonic() > deadline:
                    raise AssertionError(f"Vehicle orbit input {key} did not reach the test direction")
                trial.pedal(key, True)
                yield
        finally:
            trial.pedal(key, False)
    yield from trial.wait(.2)


def broken(pane):
    return pane.get_collision_response_to_channel(u.CollisionChannel.ECC_VISIBILITY) == u.CollisionResponseType.ECR_IGNORE


def run():
    trial = Trial()
    yield from trial.start()
    groups = "ViewDistance AntiAliasing Shadow GlobalIllumination Reflection PostProcess Texture Effects Foliage Shading Landscape"
    REPORT["groups"] = {name: u.SystemLibrary.get_console_variable_int_value("sg." + name + "Quality")
                        for name in groups.split()}
    gun = trial.pc.get_editor_property("weapons")
    state = lambda: gun.get_editor_property("weapon_state")
    shots = lambda: gun.get_editor_property("shots_fired")
    speed = lambda: abs(trial.movement.get_forward_speed())
    trial.pc.set_control_rotation(u.Rotator())
    yield from trial.tap("Two")
    yield from until(lambda: state() == STATE.READY, 10, "The on-foot rifle did not equip")
    rifle_ammo = gun.get_ammo()
    # Let Mover settle at the door before sending the boarding input.
    trial.move_pawn(trial.player, trial.car.get_editor_property("driver_door") + V(0, -32, 115))
    yield from trial.wait(.85)
    yield from trial.tap("F")
    yield from until(lambda: trial.driver.get_editor_property("state") == VEHICLE.DRIVING, 10, "Boarding failed")
    yield from trial.wait(.35)
    check(trial.pc.get_controlled_pawn() == trial.player and state() == STATE.HOLSTERED,
          "Driving keeps the original player and puts away the on-foot rifle")
    yield from trial.tap("Two")
    check(state() == STATE.HOLSTERED, "A rifle cannot be equipped while driving")
    yield from trial.tap("One")
    yield from until(lambda: state() == STATE.READY, 10, "The seated pistol did not equip")
    check(gun.get_definition().get_editor_property("weapon_type") == u.SDBWeaponType.PISTOL,
          "One equips the existing pistol in the driver's seat")
    pistol = next(actor for actor in u.GameplayStatics.get_all_actors_of_class(trial.world, u.SDBWeaponActor)
                  if actor.get_owner() == trial.player)
    pistol_mesh = pistol.get_component_by_class(u.SkeletalMeshComponent)
    check(not pistol.get_editor_property("hidden") and pistol_mesh.is_visible() and pistol.get_attach_parent_actor() == trial.player,
          "The fitted pistol model is visible and attached to the driver")
    initial_ammo = gun.get_ammo()
    initial_reserve = gun.get_reserve_ammo()
    yield from trial.tap("LeftMouseButton")
    check(shots() == 0 and gun.get_ammo() == initial_ammo, "A driving shot requires holding aim")

    mesh = trial.player.get_component_by_class(u.SkeletalMeshComponent)
    local_hand = lambda: u.MathLibrary.inverse_transform_location(trial.car.get_actor_transform(), mesh.get_socket_location("hand_l"))
    overlay = mesh.get_post_process_instance()
    seated_clip = lambda: str(overlay.get_seated_pistol_clip())
    steering_hand = local_hand()
    head = lambda: mesh.get_socket_location("head")
    camera = trial.pc.player_camera_manager
    yield from align_chase_camera(trial)
    chase_position = camera.get_camera_location()
    chase_rotation = camera.get_camera_rotation()
    chase_fov = camera.get_fov_angle()
    chase_forward = u.MathLibrary.get_forward_vector(chase_rotation)
    chase_right = u.MathLibrary.get_right_vector(u.Rotator(yaw=chase_rotation.yaw))
    camera_side_offset = lambda: u.MathLibrary.dot_vector_vector(camera.get_camera_location() - chase_position, chase_right)
    panes = [part for part in trial.car.get_components_by_class(u.StaticMeshComponent) if part.component_has_tag("SDB.Vehicle.WindowPane")]
    windshield = next(part for part in panes if "Fixed_01" in part.get_name())
    target, wall = trial.blockers[:2]
    wall.set_actor_scale3d(V(.5, .25, .75))
    wall.set_actor_location(chase_position + chase_right * 90, False, True)
    trial.pedal("RightMouseButton", True)
    try:
        yield from until(gun.is_aiming, 5, "Mouse aim did not activate")
        yield from trial.wait(.25)
        REPORT["wall_limited_offset_cm"] = camera_side_offset()
        check(25 < camera_side_offset() < 105, "The aiming camera stops at a wall in the path of the offset")
        wall.set_actor_transform(trial.blocker_origins[1], False, True)
        yield from trial.wait(.25)
        delta = u.MathLibrary.normalized_delta_rotator(camera.get_camera_rotation(), chase_rotation)
        aim_position = camera.get_camera_location()
        REPORT["aim_side_offset_cm"] = camera_side_offset()
        REPORT["aim_height_offset_cm"] = aim_position.z - chase_position.z
        check(trial.pc.get_view_target() == trial.car and 145 < camera_side_offset() < 185 and
              12 < aim_position.z - chase_position.z < 45 and
              abs(delta.pitch) < 1 and abs(delta.yaw) < 1 and abs(camera.get_fov_angle() - chase_fov) < .1 and
              (aim_position - head()).length() > 250,
              "Aiming moves the chase view sideways and up while retaining rotation and field of view")
        target_location = aim_position + chase_forward * 2250
        target.set_actor_location(target_location, False, True)
        target.set_actor_scale3d(V(.25, 3, 3))
        yield from trial.wait(.1)
        hit = u.SystemLibrary.line_trace_single(
            trial.world, aim_position, target_location, u.TraceTypeQuery.TRACE_TYPE_QUERY1,
            False, [trial.player], u.DrawDebugTrace.NONE, True)
        check(hit and hit.to_dict().get("hit_actor") == target,
              "The reticle has a clear line of sight to the target past the car")
        check((gun.get_aim_target_world() - target_location).length() < 60,
              "The offset camera selects the target at the center of the reticle")
        check(gun.get_aim_obstruction() is None and not broken(windshield),
              "The intact windshield neither shows an obstruction nor breaks during aim preview")
        # Place a narrow external wall on the shot path, clear of the offset camera.
        before = set(u.GameplayStatics.get_all_actors_of_class(trial.world, u.StaticMeshActor))
        u.SystemLibrary.execute_console_command(trial.world, "Summon /Script/Engine.StaticMeshActor", trial.pc)
        blocker = next(actor for actor in u.GameplayStatics.get_all_actors_of_class(trial.world, u.StaticMeshActor)
                       if actor not in before)
        try:
            part = blocker.get_component_by_class(u.StaticMeshComponent)
            part.set_mobility(u.ComponentMobility.MOVABLE)
            part.set_static_mesh(u.load_asset("/Engine/BasicShapes/Cube"))
            part.set_collision_profile_name("BlockAll")
            origin = pistol.get_actor_location()
            center = origin + (gun.get_aim_target_world() - origin) * .25
            blocker.set_actor_location(center, False, True)
            blocker.set_actor_scale3d(V(.25, .75, 1.75))
            yield from trial.wait(.1)
            warning = gun.get_aim_obstruction()
            check((gun.get_aim_target_world() - target_location).length() < 60 and
                  warning is not None and (warning - center).length() < 50,
                  "An external wall still shows an obstruction at its surface while seated")
        finally:
            blocker.destroy_actor()
        target_hits = target.get_editor_property("damage_events")
        trial.pedal("RightMouseButton", False)
        yield from trial.wait(.32)
        check((camera.get_camera_location() - chase_position).length() < 8,
              "Releasing aim returns to the original chase camera position")
        trial.pedal("RightMouseButton", True)
        yield from trial.wait(.25)
        check((local_hand() - steering_hand).length() < 10, "The left hand remains in its steering pose while aiming")
        trial.pedal("W", True)
        try:
            yield from until(lambda: speed() > 155, 8, "The sedan did not accelerate while aiming")
            yield from trial.tap("LeftMouseButton")
            yield from until(lambda: shots() == 1, 5, "The moving keyboard shot did not fire")
            yield from until(lambda: seated_clip().endswith("Pistol_Shoot_Front"), 3, "Missing forward driving clip")
            REPORT["keyboard_shot_kmh"] = speed() * .036
            check(gun.get_ammo() == initial_ammo - 1 and speed() > 120, "A moving keyboard shot consumes one pistol round")
            check(broken(windshield) and all(not broken(part) for part in panes if part != windshield),
                  "The first shot shatters only the driver's own windshield")
            check(target.get_editor_property("damage_events") == target_hits + 1,
                  "The same first shot reaches the external target through the intact windshield")
            yield from trial.wait(.32)
            yield from trial.tap("LeftMouseButton")
            yield from until(lambda: shots() == 2, 4, "The second keyboard shot did not fire")
            check(target.get_editor_property("damage_events") == target_hits + 2,
                  "The external target receives a separate hit from the second shot")
            check(shots() == 2 and gun.get_ammo() == initial_ammo - 2, "A second shot passes through the windshield and hits the target")
        finally:
            trial.pedal("W", False)
            trial.pedal("SpaceBar", True)
        yield from trial.wait(.25)
        yield from trial.capture("DrivingPistolOffsetAim")
        REPORT["aim_image"] = SUITE["REPORT"]["DrivingPistolOffsetAim_image"]
    finally:
        trial.pedal("RightMouseButton", False)

    yield from until(lambda: speed() < 40 and not gun.is_aiming(), 8,
                     "The handbrake or aim release did not settle")
    trial.pedal("SpaceBar", False)
    check(trial.pc.get_view_target() == trial.car and (camera.get_camera_location() - head()).length() > 250 and
          abs(camera.get_fov_angle() - chase_fov) < .1, "The camera still tracks the car when aim is released after driving")
    yield from trial.tap("Gamepad_FaceButton_Left")
    yield from until(lambda: state() == STATE.READY and gun.get_ammo() == initial_ammo, 8, "In-vehicle reload did not refill the pistol")
    check(gun.get_reserve_ammo() == initial_reserve - 2, "The seated pistol reloads from the existing reserve")

    trial.pedal("Gamepad_LeftShoulder", True)
    trial.pedal("Gamepad_RightTriggerAxis", True)
    trial.pedal("Gamepad_RightTrigger", True)
    try:
        yield from until(lambda: gun.is_aiming() and speed() > 155, 8, "LB aim and RT acceleration did not work together")
        check(shots() == 2, "RT accelerates without firing the seated pistol")
        yield from trial.tap("Gamepad_RightShoulder")
        yield from until(lambda: shots() == 3, 5, "Gamepad RB did not fire while driving")
        check(speed() > 120 and gun.get_ammo() == initial_ammo - 1, "LB aims and RB fires while RT continues to accelerate")
        yield from until(lambda: "Pistol_Shoot_" in seated_clip(), 3, "Missing driving clip on gamepad")
        REPORT["gamepad_shot_kmh"] = speed() * .036
    finally:
        for key in ("Gamepad_LeftShoulder", "Gamepad_RightTriggerAxis", "Gamepad_RightTrigger"):
            trial.pedal(key, False)
    trial.pedal("SpaceBar", True)
    yield from until(lambda: speed() < 35, 8, "The sedan failed to stop")
    trial.pedal("SpaceBar", False)
    yield from trial.tap("F")
    yield from until(lambda: trial.driver.get_editor_property("state") == VEHICLE.ON_FOOT, 10, "The driver did not exit")
    check(gun.get_definition().get_editor_property("weapon_type") == u.SDBWeaponType.RIFLE and gun.get_ammo() == rifle_ammo,
          "Exiting restores the previous on-foot weapon and its ammo")
    yield from trial.tap("One")
    yield from until(lambda: state() == STATE.READY and gun.get_definition().get_editor_property("weapon_type") == u.SDBWeaponType.PISTOL,
                     10, "The on-foot pistol did not equip after exiting")
    check(gun.get_ammo() == initial_ammo - 1, "The driving pistol shares its magazine with the on-foot pistol")
    yield from trial.tap("LeftMouseButton")
    yield from until(lambda: shots() == 4, 5, "On-foot pistol fire did not resume after exiting")
    check(gun.get_ammo() == initial_ammo - 2, "On-foot fire uses the same magazine after leaving the driver's seat")
    REPORT["passed"] = True


def tick(_delta):
    try:
        next(test)
        return
    except StopIteration:
        u.log("SDB_DRIVING_PISTOL_PIE_PASSED")
    except Exception:
        REPORT["error"] = traceback.format_exc()
        u.log_error(REPORT["error"])
    u.unregister_slate_post_tick_callback(handle)
    OUTPUT.write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    LEVEL.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


if __name__ == "__main__":
    SUITE["prepare_map"]()
    u.EditorPythonScripting.set_keep_python_script_alive(True)
    test = run()
    handle = u.register_slate_post_tick_callback(tick)
