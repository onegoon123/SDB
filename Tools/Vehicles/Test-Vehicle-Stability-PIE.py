"""Measure parked body contact and a fast left-right transition through real PIE input."""
import json
import time
import traceback
from pathlib import Path

import unreal as u


MAP = "/Game/Maps/L_SDB_Integration"
EDITOR = u.get_editor_subsystem(u.UnrealEditorSubsystem)
LEVEL = u.get_editor_subsystem(u.LevelEditorSubsystem)
REPORT = {}
OUTPUT = Path(u.Paths.project_dir()).resolve().parent / ".setup" / "VehicleStabilityPIE.json"


def until(test, seconds, description):
    deadline = time.monotonic() + seconds
    while not test():
        if time.monotonic() >= deadline:
            raise RuntimeError(description)
        yield


def components(vector):
    return [vector.x, vector.y, vector.z]


def run():
    LEVEL.editor_request_begin_play()
    yield from until(lambda: EDITOR.get_game_world() is not None, 40, "PIE did not start")
    world = EDITOR.get_game_world()
    pc = u.GameplayStatics.get_player_controller(world, 0)
    yield from until(lambda: pc.get_controlled_pawn() is not None, 15, "Player did not spawn")
    pawn = pc.get_controlled_pawn()
    pawn_mesh = pawn.get_component_by_class(u.SkeletalMeshComponent)
    health = pawn.get_component_by_class(u.SDBHealthComponent)
    driver = pc.get_editor_property("vehicle_driver")
    car, = (actor for actor in u.GameplayStatics.get_all_actors_of_class(world, u.SDBDrivableVehicle)
            if actor.actor_has_tag("SDB.DrivableSedan"))
    mesh = car.get_component_by_class(u.SkeletalMeshComponent)
    movement = car.get_component_by_class(u.ChaosWheeledVehicleMovementComponent)

    def now():
        return u.GameplayStatics.get_time_seconds(world)

    def wait(seconds):
        deadline = now() + seconds
        yield from until(lambda: now() >= deadline, seconds * 4 + 8, "World did not tick")

    def key(name, pressed):
        u.SDBWeaponEditorLibrary.send_test_key(pc, name, pressed)

    def tap(name):
        key(name, True)
        yield
        key(name, False)
        yield

    def door_position():
        return u.MathLibrary.transform_location(car.get_actor_transform(), car.get_editor_property("driver_door"))

    def xy(vector):
        return (vector.x ** 2 + vector.y ** 2) ** 0.5

    def reset_vehicle(vehicle, transform):
        chassis = vehicle.get_component_by_class(u.SkeletalMeshComponent)
        drive = vehicle.get_component_by_class(u.ChaosWheeledVehicleMovementComponent)
        drive.set_parked(True)
        vehicle.set_actor_transform(transform, False, True)
        chassis.set_physics_linear_velocity(u.Vector())
        chassis.set_physics_angular_velocity_in_degrees(u.Vector())

    def guard(vehicle):
        return next(box for box in vehicle.get_components_by_class(u.BoxComponent)
                    if box.get_name() == "PedestrianCollision")

    start_location = u.Vector(-4250, -1300, 35)
    yield from wait(1.4)
    REPORT["settings"] = {
        "walking_mesh_profile": str(pawn_mesh.get_collision_profile_name()),
        "walking_mesh_object_type": str(pawn_mesh.get_collision_object_type()),
        "walking_mesh_vehicle_response": str(pawn_mesh.get_collision_response_to_channel(u.CollisionChannel.ECC_VEHICLE)),
        "measured_mass_kg": mesh.get_mass(),
        "center_of_mass_cm": components(u.MathLibrary.inverse_transform_location(
            car.get_actor_transform(), mesh.get_center_of_mass())),
        "inertia_tensor_scale": components(movement.get_editor_property("inertia_tensor_scale")),
    }

    start = u.Transform()
    start.translation = start_location
    capsule = pawn.get_component_by_class(u.CapsuleComponent)
    radius = capsule.get_scaled_capsule_radius()

    def hull_clearance(vehicle):
        hull = next(part for part in vehicle.get_components_by_class(u.StaticMeshComponent)
                    if part.get_name() == "WalkingHull")
        # The capsule is a sphere swept along this segment. Probe it every ~4 cm.
        half = capsule.get_scaled_capsule_half_height() - radius
        center = capsule.get_world_location()
        return min(hull.get_closest_point_on_collision(center + u.Vector(0, 0, half * i / 32))[0]
                   for i in range(-32, 33)) - radius
    pc.set_control_rotation(u.Rotator())
    fleet = u.GameplayStatics.get_all_actors_of_class(world, u.SDBDrivableVehicle)
    REPORT["parked_contacts"] = {}
    for name in ("Sedan", "SportSedan", "Pickup"):
        vehicle, = (candidate for candidate in fleet if candidate.actor_has_tag("SDB.Drivable" + name))
        parked_at = vehicle.get_actor_transform()
        reset_vehicle(vehicle, start)
        yield from wait(0.7)
        target = guard(vehicle).get_world_location()
        pawn.set_actor_location(u.Vector(target.x, target.y - 320, 115), False, True)
        yield from wait(0.5)
        initial_car = vehicle.get_actor_location()
        initial_pawn = pawn.get_actor_location()
        initial_health = health.get_health()
        chassis = vehicle.get_component_by_class(u.SkeletalMeshComponent)
        peak_speed = 0.0
        key("LeftShift", True)
        key("D", True)
        try:
            end = now() + 1.8
            while now() < end:
                peak_speed = max(peak_speed, xy(chassis.get_physics_linear_velocity()))
                yield
        finally:
            key("D", False)
            key("LeftShift", False)
        contact = REPORT["parked_contacts"][name] = {
            "vehicle_drift_cm": xy(vehicle.get_actor_location() - initial_car),
            "peak_vehicle_speed_cm_s": peak_speed,
            "pawn_approach_cm": pawn.get_actor_location().y - initial_pawn.y,
            "pawn_side_gap_cm": guard(vehicle).get_world_location().y - pawn.get_actor_location().y,
            "hull_clearance_cm": hull_clearance(vehicle),
            "health_preserved": health.get_health() == initial_health,
        }
        if name == "Sedan":
            REPORT["pedestrian_contact"] = contact
        reset_vehicle(vehicle, parked_at)

    # Match a walking character against a slowly passing car's side.
    reset_vehicle(car, start)
    yield from wait(0.7)
    target = guard(car).get_world_location()
    margin = guard(car).get_scaled_box_extent().y + radius
    pawn.set_actor_location(u.Vector(target.x + 20, target.y - margin - 38, 115), False, True)
    yield from wait(0.55)
    initial_pawn = pawn.get_actor_location()
    initial_car = car.get_actor_location()
    initial_health = health.get_health()
    furthest_y = initial_pawn.y
    pushback = 0.0
    movement.set_parked(False)
    movement.set_handbrake_input(False)
    movement.set_sleeping(False)
    mesh.set_physics_linear_velocity(u.Vector(160, 0, 0))
    key("D", True)
    try:
        end = now() + 0.75
        while now() < end:
            pawn_y = pawn.get_actor_location().y
            furthest_y = max(furthest_y, pawn_y)
            pushback = max(pushback, furthest_y - pawn_y)
            yield
    finally:
        key("D", False)
    REPORT["low_speed_side_contact"] = {
        "vehicle_forward_cm": car.get_actor_location().x - initial_car.x,
        "vehicle_side_drift_cm": abs(car.get_actor_location().y - initial_car.y),
        "pawn_approach_cm": furthest_y - initial_pawn.y,
        "pawn_pushback_cm": pushback,
        "health_preserved": health.get_health() == initial_health,
    }
    if "-SDBPedestrianScreenshot" in u.SystemLibrary.get_command_line():
        filename = OUTPUT.with_name("PedestrianVehicleSidePIE.png").as_posix()
        u.SystemLibrary.execute_console_command(world, f"HighResShot 1280x720 filename={filename}", pc)
        yield
    reset_vehicle(car, start)
    yield from wait(0.8)
    pawn.set_actor_location(door_position() + u.Vector(0, -30, 115), False, True)
    yield from wait(0.7)
    yield from tap("F")
    yield from until(lambda: driver.get_editor_property("state") == u.SDBVehicleDriverState.DRIVING,
                     12, "Could not board after the pedestrian contact test")

    key("W", True)
    try:
        yield from until(lambda: movement.get_forward_speed() >= 1450, 12, "Could not reach 52 km/h")
        initial_yaw = car.get_actor_rotation().yaw
        initial_speed = movement.get_forward_speed()
        peak_roll = peak_pitch = yaw_change = 0.0
        min_contacts = 4
        for steering in ("D", "A", "D"):
            key(steering, True)
            try:
                until_time = now() + 0.66
                while now() < until_time:
                    angle = car.get_actor_rotation()
                    peak_roll = max(peak_roll, abs(angle.roll))
                    peak_pitch = max(peak_pitch, abs(angle.pitch))
                    yaw_change = max(yaw_change, abs((angle.yaw - initial_yaw + 180) % 360 - 180))
                    contacts = sum(movement.break_wheel_status(movement.get_wheel_state(i))[0] for i in range(4))
                    min_contacts = min(min_contacts, contacts)
                    yield
            finally:
                key(steering, False)
    finally:
        key("W", False)

    REPORT["direction_change"] = {
        "initial_kmh": initial_speed * 0.036,
        "peak_roll_degrees": peak_roll, "peak_pitch_degrees": peak_pitch,
        "peak_yaw_change_degrees": yaw_change, "fewest_ground_contacts": min_contacts,
    }
    parked_passed = all(contact["pawn_approach_cm"] > 130 and contact["vehicle_drift_cm"] < 3 and
                        -4 <= contact["hull_clearance_cm"] <= 6 and
                        contact["health_preserved"] for contact in REPORT["parked_contacts"].values())
    slow = REPORT["low_speed_side_contact"]
    slow_passed = (slow["vehicle_forward_cm"] > 45 and slow["vehicle_side_drift_cm"] < 3 and
                   slow["pawn_approach_cm"] > 32 and slow["pawn_pushback_cm"] < 4 and slow["health_preserved"])
    REPORT["passed"] = parked_passed and slow_passed and peak_roll <= 12 and min_contacts >= 3 and yaw_change >= 12
    u.log(f"SDB_VEHICLE_STABILITY_RESULT {REPORT}")


def tick(_delta):
    try:
        if time.monotonic() - start > 100:
            raise RuntimeError("Vehicle stability check exceeded 100 seconds")
        next(test)
        return
    except StopIteration:
        pass
    except Exception:
        REPORT["passed"] = False
        REPORT["error"] = traceback.format_exc()
        u.log_error(REPORT["error"])
    u.unregister_slate_post_tick_callback(handle)
    OUTPUT.parent.mkdir(parents=True, exist_ok=True)
    OUTPUT.write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    if EDITOR.get_game_world():
        LEVEL.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


if LEVEL.is_in_play_in_editor():
    raise RuntimeError("Stop the current PIE session before running the vehicle stability check.")
world = EDITOR.get_editor_world()
if not world or world.get_path_name().split(".", 1)[0] != MAP:
    if u.EditorLoadingAndSavingUtils.get_dirty_map_packages() or not LEVEL.load_level(MAP):
        raise RuntimeError("Could not load the vehicle integration map.")
u.EditorPythonScripting.set_keep_python_script_alive(True)
start = time.monotonic()
test = run()
handle = u.register_slate_post_tick_callback(tick)
