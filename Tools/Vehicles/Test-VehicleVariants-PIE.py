"""Exercise placed vehicles through player input in a rendered PIE session."""
import json
import runpy
import sys
import time
import traceback
from pathlib import Path

import unreal as u


MAP = "/Game/Maps/L_SDB_Integration"
FLEET = runpy.run_path(str(Path(__file__).with_name("VehicleFleet.py")))
CONFIGS = {config["name"]: config for config in FLEET["FLEET"]}
SELECTED = tuple(arg.partition("=")[2] for arg in sys.argv if arg.startswith("--vehicle="))
NAMES = SELECTED or (tuple(CONFIGS) if "--fleet" in sys.argv else ("Sedan", "SportSedan", "Pickup"))
REPORT_NAME = "VehicleFleetPIE.json" if SELECTED or "--fleet" in sys.argv else "VehicleVariantsPIE.json"
REPORT = {"passed": False, "vehicles": {}}
OUTPUT = Path(u.Paths.project_dir()).resolve().parent / ".setup"
LEVEL = u.get_editor_subsystem(u.LevelEditorSubsystem)
EDITOR = u.get_editor_subsystem(u.UnrealEditorSubsystem)
STATE = u.SDBVehicleDriverState
SCREENSHOTS = "--screenshots" in sys.argv or "-SDBVariantScreenshots" in u.SystemLibrary.get_command_line()
TRANSFER = "-SDBPassengerFleet" in u.SystemLibrary.get_command_line()
if TRANSFER:
    NAMES = ("Sedan", "SportSedan", "Pickup", *CONFIGS)
    REPORT_NAME = "PassengerFleetPIE.json"


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def until(condition, message, timeout=8):
    deadline = time.monotonic() + timeout
    while not condition():
        if time.monotonic() >= deadline:
            raise TimeoutError(message)
        yield


def wait(seconds):
    deadline = time.monotonic() + seconds
    yield from until(lambda: time.monotonic() >= deadline, "PIE stopped advancing", seconds + 2)


def test_vehicle(car, name, pc, pawn, driver, trailer=None):
    info = REPORT["vehicles"][name] = {"phases": []}
    u.log(f"SDB_VARIANTS_PIE: testing {name}")
    mesh = car.get_component_by_class(u.SkeletalMeshComponent)
    rider_mesh = pawn.get_component_by_class(u.SkeletalMeshComponent)
    movement = car.get_component_by_class(u.ChaosWheeledVehicleMovementComponent)
    components = {part.get_name(): part for part in car.get_components_by_class(u.StaticMeshComponent)}
    doors = [components[side + "FrontDoor"] for side in ("Driver", "Passenger")]
    config = CONFIGS.get(name, {})
    bus = config.get("bus", False)
    # The bus driver boards from the right.
    driver_side = 1 if bus else -1
    wheels = [part for label, part in components.items() if label.startswith("SM_Wheel_")]
    require(len(wheels) == config.get("wheel_count", 4), f"{name}: wrong number of visible wheels")
    for wheel in wheels:
        center, _, _ = u.SystemLibrary.get_component_bounds(wheel)
        socket = wheel.get_attach_socket_name()
        require(str(socket) != "None" and (center - mesh.get_socket_location(socket)).length() < 22,
                f"{name}: wheel {wheel.get_name()} does not follow its bone")
    for door in doors:
        glass = components[door.get_name() + "Glass"]
        require(glass.get_attach_parent() == door, f"{name}: glass is not attached to its hinge")

    def key(label, pressed):
        if label in ("Gamepad_RightTriggerAxis", "Gamepad_LeftTriggerAxis", "Gamepad_LeftX"):
            command = f"Input.+key {label} 1" if pressed else f"Input.-key {label}"
            u.SystemLibrary.execute_console_command(car, command, pc)
        else:
            u.SDBWeaponEditorLibrary.send_test_key(pc, label, pressed)

    def tap(label):
        key(label, True)
        yield
        key(label, False)
        yield

    def state():
        return driver.get_editor_property("state")

    def door_angle():
        return doors[0].get_editor_property("relative_rotation").yaw

    def speed():
        return movement.get_forward_speed() * 0.036

    if name in ("Pickup", "CityBus"):
        interact, accelerator, steering, brake = ("Gamepad_FaceButton_Top", "Gamepad_RightTriggerAxis",
                                                   "Gamepad_LeftX", "Gamepad_LeftTriggerAxis")
    else:
        interact, accelerator, steering, brake = "F", "W", "D", "S"
    if not TRANSFER and not trailer and name != "HeavyTruck":
        spawn_z = max(44, config.get("placement", (0, 0, 44))[2])
        car.set_actor_location_and_rotation(u.Vector(-4250, -1300, spawn_z), u.Rotator(), False, True)
        mesh.set_physics_angular_velocity_in_degrees(u.Vector())
        mesh.set_physics_linear_velocity(u.Vector())
    yield from wait(0.65)
    yield from until(lambda: all(movement.break_wheel_status(movement.get_wheel_state(i))[0]
                                for i in range(len(wheels))),
                     f"{name}: one or more wheels stayed off the ground")
    door_location = u.MathLibrary.transform_location(car.get_actor_transform(),
                                                      car.get_editor_property("passenger_door" if TRANSFER else "driver_door"))
    side = 1 if TRANSFER else driver_side
    pawn.set_actor_location(door_location + car.get_actor_right_vector() * (side * 32) + u.Vector(0, 0, 115), False, True)
    yield from wait(0.6)
    mover = pawn.get_component_by_class(u.CharacterMoverComponent)
    yield from until(lambda: mover.is_on_ground() and mesh.get_physics_linear_velocity().length() < 45,
                     f"{name}: driver or vehicle did not settle on the ground")

    yield from tap(interact)
    yield from until(lambda: state() == STATE.ENTERING, f"{name}: driver did not enter")
    if TRANSFER:
        require(pawn.get_attach_parent_actor() == car and rider_mesh.get_anim_instance().get_animation_asset() ==
                car.get_editor_property("passenger_enter_animation"), f"{name}: wrong passenger clip")
        yield from until(lambda: abs(doors[1].get_editor_property("relative_rotation").yaw) > 25, f"{name}: right door")
        yield from until(lambda: state() == STATE.SWITCHING_SEATS, f"{name}: seat transfer")
        info["phases"].append("passenger_entry")
        yield from until(lambda: state() == STATE.DRIVING, f"{name}: drive")
        yield from wait(.2)
        hip = u.MathLibrary.inverse_transform_location(car.get_actor_transform(), rider_mesh.get_socket_location("pelvis"))
        info["driver_hip_y"] = round(hip.y, 1)
        require(hip.y < -10 and pc.get_view_target() == car, f"{name}: driver pose or camera")
        info["phases"].append("transferred")
        yield from tap(interact)
        yield from until(lambda: state() == STATE.ON_FOOT, f"{name}: exit")
        info["phases"].append("walked_out")
        (OUTPUT / REPORT_NAME).write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
        return
    require(pawn.get_attach_parent_actor() == car and rider_mesh.get_anim_instance().get_animation_asset() ==
            car.get_editor_property("enter_animation"), f"{name}: entry used the wrong pawn or clip")
    yield from until(lambda: door_angle() > 30, f"{name}: driver door did not open")
    yield from until(lambda: state() == STATE.DRIVING, f"{name}: driver did not reach the seat")
    yield from until(lambda: abs(door_angle()) < 1 and pc.get_view_target() == car,
                     f"{name}: door or camera failed to settle")
    if name == "Sedan":
        require(abs(doors[1].get_editor_property("relative_rotation").yaw) < 1,
                "Passenger door opened during driver entry")

    head = u.MathLibrary.inverse_transform_location(mesh.get_world_transform(), rider_mesh.get_socket_location("head"))
    info["head_in_chassis_cm"] = [round(head.x, 1), round(head.y, 1), round(head.z, 1)]
    seat_height = 72 if bus else config.get("seat_shift", (0, 0, 0))[2]
    width = 88 if bus else 44 + config.get("seat_shift", (0, 0, 0))[1]
    require(abs(head.y + width) < 24 and abs(head.z - 136 - seat_height) < 20,
            f"{name}: driver head outside seat window: {head}")
    info["mass_kg"] = movement.get_editor_property("mass")
    camera = pc.get_editor_property("player_camera_manager")
    camera_location = u.MathLibrary.inverse_transform_location(car.get_actor_transform(), camera.get_camera_location())
    info["camera_in_chassis_cm"] = [round(camera_location.x, 1), round(camera_location.y, 1),
                                    round(camera_location.z, 1)]
    info["phases"].append("boarding_and_camera")
    if SCREENSHOTS and name != "Sedan":
        filename = OUTPUT / f"VehicleVariant-{name}.png"
        u.SystemLibrary.execute_console_command(car, f"HighResShot 1280x720 filename={filename.as_posix()}", pc)
        yield from wait(1.25)

    start_yaw = car.get_actor_rotation().yaw
    trailer_start = trailer.get_actor_location() if trailer else None
    key(accelerator, True)
    try:
        yield from until(lambda: speed() > 18, f"{name}: accelerator did not reach 18 km/h")
        key(steering, True)
        try:
            yield from until(lambda: abs(car.get_actor_rotation().yaw - start_yaw) > 8,
                             f"{name}: steering did not turn the vehicle")
            info["steering_test_kmh"] = round(speed(), 1)
        finally:
            key(steering, False)
    finally:
        key(accelerator, False)
    info["phases"].append("acceleration_and_steering")
    if trailer:
        require((trailer.get_actor_location() - trailer_start).length() > 100,
                "The trailer did not move with the tractor")
        angle = abs(u.MathLibrary.normalized_delta_rotator(car.get_actor_rotation(), trailer.get_actor_rotation()).yaw)
        require(1 < angle < 82, f"The trailer did not articulate correctly: {angle}")
        info["trailer_articulation_degrees"] = round(angle, 1)
        info["phases"].append("trailer_towing")

    key(brake, True)
    try:
        yield from until(lambda: abs(speed()) < 2, f"{name}: brakes did not stop the vehicle")
        yield from until(lambda: speed() < -4, f"{name}: held brake did not transition to reverse")
    finally:
        key(brake, False)
    info["phases"].append("brake_then_reverse")

    exit_kmh = mesh.get_physics_linear_velocity().length() * 0.036
    info["speed_at_exit_request_kmh"] = round(exit_kmh, 1)
    yield from tap(interact)
    yield from until(lambda: state() == STATE.EXITING, f"{name}: driver did not start low-speed exit")
    yield from until(lambda: door_angle() > 30, f"{name}: driver door did not open on exit")
    yield from until(lambda: state() == STATE.ON_FOOT, f"{name}: driver did not return to walking")
    require(pc.get_controlled_pawn() == pawn and pawn.get_attach_parent_actor() is None,
            f"{name}: exiting did not restore the original pawn")
    yield from until(lambda: abs(door_angle()) < 1, f"{name}: driver door did not close after exit")
    info["phases"].append("exit_and_walking")



def run():
    LEVEL.editor_request_begin_play()
    yield from until(lambda: EDITOR.get_game_world() is not None, "PIE did not start", 45)
    world = EDITOR.get_game_world()
    yield from until(lambda: u.GameplayStatics.get_player_controller(world, 0) is not None, "Missing controller")
    pc = u.GameplayStatics.get_player_controller(world, 0)
    yield from until(lambda: pc.get_controlled_pawn() is not None, "Missing player pawn")
    pawn = pc.get_controlled_pawn()
    driver = pc.get_editor_property("vehicle_driver")
    if TRANSFER:
        groups = "ViewDistance AntiAliasing Shadow GlobalIllumination Reflection PostProcess Texture Effects Foliage Shading Landscape"
        REPORT["groups"] = [u.SystemLibrary.get_console_variable_int_value("sg." + n + "Quality") for n in groups.split()]
        require(set(REPORT["groups"]) == {2}, "Expected High")
        yield from wait(2.)
    fleet = u.GameplayStatics.get_all_actors_of_class(world, u.SDBDrivableVehicle)
    trailers = u.GameplayStatics.get_all_actors_with_tag(world, FLEET["TRAILER_TAG"])
    for index, name in enumerate(NAMES):
        car, = (car for car in fleet if car.actor_has_tag("SDB.Drivable" + name))
        placement = car.get_actor_transform()
        require(name != "TractorTruck" or len(trailers) == 1, "Missing or duplicate tractor trailer")
        trailer = trailers[0] if name == "TractorTruck" else None
        yield from test_vehicle(car, name, pc, pawn, driver, trailer)
        if not TRANSFER and not trailer and index < len(NAMES) - 1:
            car.set_actor_transform(placement, False, True)
    REPORT["passed"] = True


def tick(_):
    try:
        if time.monotonic() - started > 60 + 30 * len(NAMES):
            raise TimeoutError("Vehicle variant PIE test exceeded its time limit")
        next(test)
        return
    except StopIteration:
        u.log("SDB_VARIANTS_PIE_PASSED")
    except Exception:
        REPORT["error"] = traceback.format_exc()
        u.log_error(REPORT["error"])
    u.unregister_slate_post_tick_callback(handle)
    OUTPUT.mkdir(parents=True, exist_ok=True)
    (OUTPUT / REPORT_NAME).write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    LEVEL.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


world = EDITOR.get_editor_world()
if LEVEL.is_in_play_in_editor():
    raise RuntimeError("Stop PIE before running the vehicle variant test.")
if not world or world.get_path_name().split(".", 1)[0] != MAP:
    if u.EditorLoadingAndSavingUtils.get_dirty_map_packages() or not LEVEL.load_level(MAP):
        raise RuntimeError("Open the saved integration map before running the vehicle variant test.")
u.EditorPythonScripting.set_keep_python_script_alive(True)
started = time.monotonic()
test = run()
handle = u.register_slate_post_tick_callback(tick)
