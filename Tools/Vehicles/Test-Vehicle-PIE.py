"""Run the integration sedan through real keyboard and gamepad button input in PIE."""
import json
import time
import traceback
from pathlib import Path

import unreal


MAP = "/Game/Maps/L_SDB_Integration"
REPORT = {"passed": False, "checks": [], "jump_exit_tested": False, "ragdoll_exit_tested": False}
LEVEL = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
EDITOR = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
OUTPUT = Path(unreal.Paths.project_dir()).resolve().parent / ".setup" / "VehiclePIE.json"
STATE = unreal.SDBVehicleDriverState


def check(condition, description):
    if not condition:
        raise AssertionError(description)
    REPORT["checks"].append(description)
    unreal.log("SDB_VEHICLE_TEST: " + description)


def until(condition, timeout, description):
    deadline = time.monotonic() + timeout
    while not condition():
        if time.monotonic() >= deadline:
            raise TimeoutError(description)
        yield


def wait(seconds):
    deadline = time.monotonic() + seconds
    yield from until(lambda: time.monotonic() >= deadline, seconds + 1, "Frame wait timed out")


def run():
    LEVEL.editor_request_begin_play()
    yield from until(lambda: EDITOR.get_game_world() is not None, 40, "PIE did not start")
    world = EDITOR.get_game_world()
    pc = unreal.GameplayStatics.get_player_controller(world, 0)
    yield from until(lambda: pc.get_controlled_pawn() is not None, 10, "Player pawn did not spawn")
    pawn = pc.get_controlled_pawn()
    driver = pc.get_editor_property("vehicle_driver")
    weapons = pc.get_editor_property("weapons")
    car, = (actor for actor in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.SDBDrivableVehicle)
            if actor.actor_has_tag("SDB.DrivableSedan"))
    mesh = pawn.get_component_by_class(unreal.SkeletalMeshComponent)
    car_mesh = car.get_component_by_class(unreal.SkeletalMeshComponent)
    movement = car.get_component_by_class(unreal.ChaosWheeledVehicleMovementComponent)
    visible_parts = {component.get_name(): component
                     for component in car.get_components_by_class(unreal.StaticMeshComponent)
                     if component.get_editor_property("static_mesh") and component.get_editor_property("visible") and
                     not component.get_editor_property("hidden_in_game")}
    check({"SM_Frame", "SM_All_Trans", "SM_Wheel_Front_L", "SM_Wheel_Front_R",
           "SM_Wheel_Rear_L", "SM_Wheel_Rear_R"} <= visible_parts.keys(),
          "The car has visible body, glass and all four wheel meshes")
    for name, component in visible_parts.items():
        if not name.startswith("SM_Wheel_"):
            continue
        socket = component.get_attach_socket_name()
        center, _, _ = unreal.SystemLibrary.get_component_bounds(component)
        check(str(socket) != "None" and
              (center - car_mesh.get_socket_location(socket)).length() < 20,
              f"{name} is centered on its animated wheel bone")
    front_wheel = visible_parts["SM_Wheel_Front_L"]
    doors = {seat: visible_parts[seat + "FrontDoor"] for seat in ("Driver", "Passenger")}
    check(all(visible_parts[seat + "FrontDoorGlass"].get_attach_parent() == door for seat, door in doors.items()),
          "Both visible front door windows follow their door hinge")

    def door_yaw(seat):
        return doors[seat].get_editor_property("relative_rotation").yaw

    def doors_closed():
        return all(abs(door_yaw(seat)) < 1 for seat in doors)

    def wheel_rotation():
        relative = unreal.MathLibrary.make_relative_transform(front_wheel.get_world_transform(),
                                                               car.get_actor_transform())
        return relative.rotation.rotator()

    def key(name, pressed):
        unreal.SDBWeaponEditorLibrary.send_test_key(pc, name, pressed)

    def tap(name):
        key(name, True)
        yield
        key(name, False)
        yield

    def state():
        return driver.get_editor_property("state")

    def speed():
        return car_mesh.get_physics_linear_velocity().length()

    def has_visible_seated_head(character_mesh, side):
        head = unreal.MathLibrary.inverse_transform_location(car_mesh.get_world_transform(),
                                                             character_mesh.get_socket_location("head"))
        return (character_mesh.get_editor_property("visible") and
                not character_mesh.get_editor_property("hidden_in_game") and
                120 < head.z < 146 and 28 < head.y * side < 65)

    yield from wait(1.0)
    initial_anim_class = mesh.get_anim_instance().get_class()
    yield from tap("F")
    check(state() == STATE.ON_FOOT, "Interact cannot board from outside reach")
    yield from tap("One")
    yield from until(lambda: weapons.get_editor_property("weapon_state") == unreal.SDBWeaponState.READY,
                     8, "The baseline equipped weapon did not become ready")
    initial_ammo = weapons.get_ammo()
    door = unreal.MathLibrary.transform_location(car.get_actor_transform(), car.get_editor_property("driver_door"))
    pawn.set_actor_location(door + unreal.Vector(0, -32, 115), False, True)
    yield from wait(1.0)
    REPORT["spawn"] = [str(car.get_actor_location()), str(pawn.get_actor_location()), str(door)]
    before_entry = mesh.get_socket_location("pelvis")
    before_spine = (mesh.get_socket_location("head") - before_entry).normal()
    entry_started = unreal.GameplayStatics.get_time_seconds(world)
    yield from tap("F")
    yield from until(lambda: state() == STATE.ENTERING, 2, "Nearby driver-door interaction did not board")
    check(pc.get_controlled_pawn() == pawn and pawn.get_attach_parent_actor() == car,
          "The possessed SDBPlayer pawn itself attaches to the sedan")
    boarding = mesh.get_anim_instance()
    check(isinstance(boarding, unreal.AnimSingleNodeInstance) and
          boarding.get_animation_asset() == car.get_editor_property("enter_animation"),
          "The original mesh blends its captured pose into the driver entry clip")
    check((mesh.get_socket_location("pelvis") - before_entry).length() < 30,
          "Entering starts at the character's current position without a snap to the door")
    boarding_spine = (mesh.get_socket_location("head") - mesh.get_socket_location("pelvis")).normal()
    check(before_spine.dot(boarding_spine) > 0.8, "The first boarding frames keep the GASP body orientation")
    yield from until(lambda: door_yaw("Driver") > 30, 5, "The driver front door did not open outward")
    check(state() == STATE.ENTERING and abs(door_yaw("Passenger")) < 1,
          "Only the driver's door opens during the solo entry clip")
    yield from until(lambda: state() == STATE.DRIVING, 8, "Entry animation did not reach Driving")
    REPORT["driver_boarding_seconds"] = unreal.GameplayStatics.get_time_seconds(world) - entry_started
    check(REPORT["driver_boarding_seconds"] < 3.0, "Blending does not extend the sedan's three-second entry clip")
    check(doors_closed(), "Both doors are closed once solo driving begins")
    check(pc.get_view_target() == car, "The vehicle chase camera is the active view")
    initial = car.get_actor_location()
    initial_player = pawn.get_actor_location()
    initial_yaw = car.get_actor_rotation().yaw
    initial_wheel_rotation = wheel_rotation()
    key("W", True)
    try:
        yield from until(lambda: movement.get_forward_speed() > 220, 6, "Throttle did not drive the car forward")
        def wheel_has_rotated():
            delta = unreal.MathLibrary.normalized_delta_rotator(wheel_rotation(), initial_wheel_rotation)
            return max(abs(delta.pitch), abs(delta.yaw), abs(delta.roll)) > 8

        yield from until(wheel_has_rotated, 2, "The visible front wheel did not rotate with the Chaos simulation")
        check(True, "The visible front wheel rotates with the Chaos simulation")
        key("D", True)
        try:
            yield from until(lambda: abs(car.get_actor_rotation().yaw - initial_yaw) > 8, 5,
                             "Steering did not turn the car")
        finally:
            key("D", False)
        yield from until(lambda: (car.get_actor_location() - initial).length() > 150, 4,
                         "The vehicle did not cover the expected driving distance")
        REPORT["driving"] = {
            "car_distance": (car.get_actor_location() - initial).length(),
            "pawn_distance": (pawn.get_actor_location() - initial_player).length(),
            "separation": (pawn.get_actor_location() - car.get_actor_location()).length(),
        }
        check(REPORT["driving"]["pawn_distance"] > 100 and REPORT["driving"]["separation"] < 180,
              "The original player rides along while the car drives and steers")
        check(has_visible_seated_head(mesh, -1), "The moving driver's mesh stays visible at window height")
        yield from tap("LeftMouseButton")
        check(weapons.get_ammo() == initial_ammo, "Driving with aim released does not fire the equipped pistol")
    finally:
        key("W", False)
    key("SpaceBar", True)
    try:
        yield from until(lambda: speed() < 45, 8, "Handbrake did not stop the vehicle")
    finally:
        key("SpaceBar", False)
    key("S", True)
    try:
        yield from until(lambda: movement.get_forward_speed() < -150, 6, "Brake/reverse did not reverse the car")
    finally:
        key("S", False)
    check(True, "The keyboard can brake and reverse the sedan")
    key("SpaceBar", True)
    try:
        yield from until(lambda: speed() < 45, 8, "Handbrake did not stop reverse movement")
        blocker = unreal.GameplayStatics.get_all_actors_of_class(world, unreal.SDBWeaponTarget)[0]
        original_transform = blocker.get_actor_transform()
        exit_door = unreal.MathLibrary.transform_location(car.get_actor_transform(),
                                                          car.get_editor_property("driver_door"))
        try:
            blocker.set_actor_scale3d(unreal.Vector(0.25, 0.25, 2.4))
            blocker.set_actor_location(exit_door + unreal.Vector(0, 0, 110), False, True)
            yield from tap("F")
            check(state() == STATE.DRIVING, "Exit is rejected when the driver door is blocked")
        finally:
            blocker.set_actor_transform(original_transform, False, True)
    finally:
        key("SpaceBar", False)
    yield from wait(0.15)

    movement.set_parked(False)
    movement.set_handbrake_input(False)
    walk_out_speed = car.get_editor_property("max_walk_out_speed_kmh")
    check(walk_out_speed == 15.0, "The integration sedan allows normal exits up to 15 km/h")
    car_mesh.set_physics_linear_velocity(car.get_actor_forward_vector() * (-(walk_out_speed - 0.6) / 0.036))
    yield from tap("Gamepad_FaceButton_Top")
    check(state() == STATE.EXITING and mesh.get_anim_instance().get_animation_asset() ==
          car.get_editor_property("exit_animation"), "Low-speed reverse uses the regular driver exit clip")
    check(not movement.is_parked() and speed() > 45 and pawn.get_attach_parent_actor() == car,
          "Low-speed exit applies the brakes while the car is still rolling")
    check(mesh.get_animation_mode() == unreal.AnimationMode.ANIMATION_SINGLE_NODE,
          "Egress is animated on the original player mesh")
    yield from until(lambda: door_yaw("Driver") > 30, 5, "The driver's door did not open during exit")
    handoff_bones = ("pelvis", "head", "foot_l", "foot_r")
    last_exit_pose = {}

    def walk_out_finished():
        if state() == STATE.ON_FOOT:
            return True
        last_exit_pose.update((bone, mesh.get_socket_location(bone)) for bone in handoff_bones)
        return False

    yield from until(walk_out_finished, 8, "Exit did not restore on-foot state")
    REPORT["walk_out_handoff_cm"] = {
        bone: (mesh.get_socket_location(bone) - last_exit_pose[bone]).length() for bone in handoff_bones
    }
    check(max(REPORT["walk_out_handoff_cm"].values()) < 8,
          "The first walking frame preserves the exit pose of the torso and planted feet")
    check(movement.is_parked() and speed() < 45, "The sedan is parked before the driver returns to walking")
    yield from wait(0.6)
    check(pc.get_controlled_pawn() == pawn and pawn.get_attach_parent_actor() is None and
          mesh.get_anim_instance().get_class() == initial_anim_class and pawn.get_actor_enable_collision(),
          "Exit restores the same pawn, collision, and the GASP animation Blueprint")
    check(pc.get_view_target() == pawn and weapons.get_ammo() == initial_ammo,
          "Exit restores the GASP camera and preserves weapon ammunition")
    start = pawn.get_actor_location()
    key("W", True)
    try:
        yield from until(lambda: (pawn.get_actor_location() - start).length() > 30, 4,
                         "GASP movement did not resume after the exit")
    finally:
        key("W", False)
    check(True, "The same SDBPlayer can walk after exiting")

    yield from tap("Gamepad_FaceButton_Top")
    yield from until(lambda: state() == STATE.DRIVING, 8, "Gamepad re-entry did not reach Driving")
    initial_yaw = car.get_actor_rotation().yaw
    start = car.get_actor_location()
    key("Gamepad_RightTriggerAxis", True)
    key("Gamepad_LeftX", True)
    try:
        yield from until(lambda: movement.get_forward_speed() > 150 and abs(car.get_actor_rotation().yaw - initial_yaw) > 8,
                         8, "Gamepad trigger and steering axis did not move the car")
    finally:
        key("Gamepad_RightTriggerAxis", False)
        key("Gamepad_LeftX", False)
    check(pc.get_controlled_pawn() == pawn and (car.get_actor_location() - start).length() > 70,
          "Gamepad can re-enter, accelerate, and steer")
    check(doors_closed(), "Both front doors stay closed while driving")
    key("SpaceBar", True)
    try:
        yield from until(lambda: speed() < 45, 8, "The car could not stop")
        yield from tap("Gamepad_FaceButton_Top")
    finally:
        key("SpaceBar", False)
    yield from until(lambda: state() == STATE.ON_FOOT, 7, "Gamepad exit did not finish")
    yield from until(doors_closed, 3, "The driver door did not close after gamepad exit")

    if hasattr(STATE, "JUMPING_OUT"):
        # Use a clear lane away from the targets exercised by the steering and blocked-door checks.
        car.set_actor_location_and_rotation(unreal.Vector(-1100, 600, 20), unreal.Rotator(yaw=180), False, True)
        yield from wait(0.8)
        transform = car.get_actor_transform()
        pawn.set_actor_location(unreal.MathLibrary.transform_location(transform, unreal.Vector(-60, -181, 115)), False, True)
        yield from wait(0.8)
        yield from tap("F")
        yield from until(lambda: state() == STATE.DRIVING, 10, "The driver could not board for the moving exit test")
        key("W", True)
        try:
            yield from until(lambda: movement.get_forward_speed() * 0.036 > walk_out_speed + 1.0,
                             10, "The car did not accelerate past the normal-exit speed")
            original_transform = blocker.get_actor_transform()
            offset = car.get_editor_property("jump_exit_launch_offset")
            try:
                blocker.set_actor_scale3d(unreal.Vector(0.45, 0.50, 2.4))
                blocker.set_actor_location(unreal.MathLibrary.transform_location(car.get_actor_transform(), offset),
                                           False, True)
                yield from tap("F")
                check(state() == STATE.DRIVING, "A blocked moving exit keeps the driver in the seat")
            finally:
                blocker.set_actor_transform(original_transform, False, True)
            yield from wait(0.15)
            yield from tap("Gamepad_FaceButton_Top")
            check(state() == STATE.JUMPING_OUT and pawn.get_attach_parent_actor() == car,
                  "Moving exit plays the dedicated jump clip before the driver leaves the car")
        finally:
            key("W", False)
        mover = pawn.get_component_by_class(unreal.CharacterMoverComponent)
        if hasattr(STATE, "RAGDOLL"):
            yield from until(lambda: state() == STATE.RAGDOLL, 4, "The driver did not enter ragdoll")
            capsule = pawn.get_component_by_class(unreal.CapsuleComponent)
            check(pawn.get_attach_parent_actor() is None and mesh.get_attach_parent() is None and
                  mesh.is_simulating_physics("pelvis") and
                  capsule.get_collision_enabled() == unreal.CollisionEnabled.NO_COLLISION and pc.is_move_input_ignored(),
                  "Only the detached driver enters physics with the walking capsule disabled")
            velocity = mesh.get_physics_linear_velocity("pelvis")
            check(velocity.dot(car.get_actor_forward_vector()) > 80 and
                  velocity.dot(car.get_actor_right_vector()) < -100,
                  "The physical body inherits the sedan's speed and moves out to the driver's side")
            look_start = pc.get_control_rotation()
            check(not pc.is_look_input_ignored(), "The driver can look around while ragdoll blocks movement")
            for _ in range(4):
                key("MouseX", True)
                key("MouseY", True)
                yield
            key("MouseX", False)
            key("MouseY", False)
            look_change = unreal.MathLibrary.normalized_delta_rotator(pc.get_control_rotation(), look_start)
            check(state() == STATE.RAGDOLL and min(abs(look_change.yaw), abs(look_change.pitch)) > 0.1,
                  "Mouse input rotates the ragdoll player's view on both axes")
            first_pelvis = mesh.get_socket_location("pelvis")
            deadline = time.monotonic() + 14
            facing_up = False
            tumble_distance = 0
            last_ragdoll_head = mesh.get_socket_location("head")
            while state() == STATE.RAGDOLL:
                if time.monotonic() > deadline:
                    raise TimeoutError("The driver did not settle and begin getting up")
                pelvis = mesh.get_socket_location("pelvis")
                head = mesh.get_socket_location("head")
                last_ragdoll_head = head
                shoulders = mesh.get_socket_location("clavicle_r") - mesh.get_socket_location("clavicle_l")
                facing_up = shoulders.cross(head - pelvis).z > 0
                tumble_distance = max(tumble_distance, (pelvis - first_pelvis).length())
                yield
            check(state() == STATE.GETTING_UP and tumble_distance > 30 and not mesh.is_simulating_physics("pelvis"),
                  "The driver tumbles before physics gives way to recovery")
            check((mesh.get_socket_location("head") - last_ragdoll_head).length() < 20,
                  "The first get-up frame keeps the head near the final ragdoll pose")
            expected = car.get_editor_property("face_up_get_up" if facing_up else "face_down_get_up")
            check(mesh.get_anim_instance().get_current_active_montage() == expected,
                  "GASP plays the get-up montage matching the settled pose")
            yield from until(lambda: state() == STATE.ON_FOOT, 8, "The get-up montage did not return control")
            check(mesh.get_attach_parent() == capsule and capsule.get_collision_enabled() != unreal.CollisionEnabled.NO_COLLISION and
                  not pc.is_move_input_ignored(),
                  "Recovery reconnects the original mesh and restores the walking capsule")
            REPORT["ragdoll_exit_tested"] = True
        else:
            yield from until(lambda: state() == STATE.ON_FOOT, 4, "The moving driver did not detach")
            yield from until(lambda: str(mover.get_movement_mode_name()) == "Falling", 0.35,
                             "The jump did not transfer into the GASP falling mode")
            velocity = mover.get_velocity()
            check(velocity.z > 0 and velocity.dot(car.get_actor_forward_vector()) > 80 and
                  velocity.dot(car.get_actor_right_vector()) < -100,
                  "The driver launches up and left with the car's forward momentum")
        check(pawn.get_attach_parent_actor() is None and pawn.get_actor_enable_collision() and
              mesh.get_anim_instance().get_class() == initial_anim_class,
              "The original driver pawn, animation Blueprint, and collision are restored")
        yield from until(lambda: str(mover.get_movement_mode_name()) == "Walking", 4, "The driver did not land")
        check(pc.get_view_target() == pawn, "The driver returns to the walking camera")
        REPORT["jump_exit_tested"] = True

    REPORT["passed"] = True


def tick(_delta):
    try:
        if time.monotonic() - started_at > 150:
            raise TimeoutError("Vehicle PIE test exceeded 150 seconds")
        next(test)
        return
    except StopIteration:
        unreal.log("SDB_VEHICLE_PIE_PASSED")
    except Exception:
        REPORT["error"] = traceback.format_exc()
        unreal.log_error(REPORT["error"])
    unreal.unregister_slate_post_tick_callback(handle)
    OUTPUT.parent.mkdir(parents=True, exist_ok=True)
    OUTPUT.write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    LEVEL.editor_request_end_play()
    unreal.EditorPythonScripting.set_keep_python_script_alive(False)


current_level = EDITOR.get_editor_world()
if LEVEL.is_in_play_in_editor():
    raise RuntimeError("Open the integration map outside PIE before running the test")
if not current_level or current_level.get_path_name().split(".", 1)[0] != MAP:
    if unreal.EditorLoadingAndSavingUtils.get_dirty_map_packages() or not LEVEL.load_level(MAP):
        raise RuntimeError("Save pending level edits before loading the integration map")
unreal.EditorPythonScripting.set_keep_python_script_alive(True)
started_at = time.monotonic()
test = run()
handle = unreal.register_slate_post_tick_callback(tick)
