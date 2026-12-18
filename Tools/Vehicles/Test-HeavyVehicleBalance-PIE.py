"""Measure chassis pitch, axle loading, and braking in the running Chaos simulation."""

import json
import runpy
import sys
import time
import traceback
from pathlib import Path
from statistics import mean

import unreal as u


MAP = "/Game/Maps/L_SDB_Integration"
VEHICLES = runpy.run_path(str(Path(__file__).with_name("VehicleFleet.py")))["HEAVY_VEHICLES"]
LANES = {"DeliveryVan": -6300, "CityBus": 4500, "HeavyTruck": -4500}
START_KMH = 35.0
BASELINE = "--baseline" in sys.argv
OUTPUT = Path(u.Paths.project_dir()).resolve().parent / ".setup"
OUTPUT /= "HeavyVehicleBalanceBaselinePIE.json" if BASELINE else "HeavyVehicleBalancePIE.json"
EDITOR = u.get_editor_subsystem(u.UnrealEditorSubsystem)
LEVEL = u.get_editor_subsystem(u.LevelEditorSubsystem)
REPORT = {"passed": False, "vehicles": {}}


def mesh_of(actor):
    return actor.get_component_by_class(u.SkeletalMeshComponent)


def movement_of(actor):
    return actor.get_component_by_class(u.ChaosWheeledVehicleMovementComponent)


def wheel_state(movement, count):
    return [movement.break_wheel_status(movement.get_wheel_state(index)) for index in range(count)]


def vector(value):
    return [round(value.x, 2), round(value.y, 2), round(value.z, 2)]


def wait_for_pie():
    deadline = time.monotonic() + 40
    while EDITOR.get_game_world() is None:
        if time.monotonic() >= deadline:
            raise TimeoutError("PIE did not start")
        yield


def run():
    LEVEL.editor_request_begin_play()
    yield from wait_for_pie()
    world = EDITOR.get_game_world()
    cars = u.GameplayStatics.get_all_actors_of_class(world, u.SDBDrivableVehicle)
    trailer, = u.GameplayStatics.get_all_actors_with_tag(world, "SDB.TractorTrailer")
    trailer_mesh = mesh_of(trailer)
    subjects = {}
    for name in VEHICLES:
        actor, = (car for car in cars if car.actor_has_tag("SDB.Drivable" + name))
        mesh, movement = mesh_of(actor), movement_of(actor)
        setups = movement.get_editor_property("wheel_setups")
        subjects[name] = (actor, mesh, movement, len(setups))
        if name in LANES:
            actor.set_actor_location_and_rotation(
                u.Vector(-3750, LANES[name], actor.get_actor_location().z), u.Rotator(), False, True)
            mesh.set_physics_angular_velocity_in_degrees(u.Vector())
            mesh.set_physics_linear_velocity(u.Vector())
        REPORT["vehicles"][name] = {
            "mass_kg": movement.get_editor_property("mass"),
            "configured_com_cm": vector(movement.get_editor_property("center_of_mass_override")),
            "wheel_bones": [str(s.get_editor_property("bone_name")) for s in setups],
            "wheel_spring_rate": [u.get_default_object(s.get_editor_property("wheel_class"))
                                  .get_editor_property("spring_rate") for s in setups],
        }

    def now():
        return u.GameplayStatics.get_time_seconds(world)

    start = now()
    while now() < start + 3.0:
        yield
    resting = {name: [] for name in VEHICLES}
    while now() < start + 3.6:
        for name, (actor, mesh, movement, count) in subjects.items():
            resting[name].append((actor.get_actor_rotation().pitch, wheel_state(movement, count)))
        yield

    speed = u.Vector(START_KMH / 0.036, 0, 0)
    trailer_mesh.set_physics_linear_velocity(speed)
    for name, (actor, mesh, movement, count) in subjects.items():
        info = REPORT["vehicles"][name]
        samples = resting[name]
        forces = [mean(sample[1][index][4] for sample in samples) for index in range(count)]
        total = sum(forces)
        if total <= 0.0:
            raise RuntimeError(f"{name}: no suspension load on the ground")
        info["actual_com_cm"] = vector(u.MathLibrary.inverse_transform_location(
            mesh.get_world_transform(), mesh.get_center_of_mass()))
        info["rest_pitch_deg"] = round(mean(sample[0] for sample in samples), 3)
        info["rest_front_spring_force_pct"] = round(100 * sum(forces[:2]) / total, 1)
        info["rest_suspension_length"] = [
            round(mean(sample[1][index][3] for sample in samples), 3) for index in range(count)]
        info["rest_wheels_in_contact"] = min(sum(wheel[0] for wheel in sample[1]) for sample in samples)
        info["brake_min_wheels_in_contact"] = count
        info["brake_peak_nose_down_deg"] = 0.0
        info["brake_peak_pitch_change_deg"] = 0.0
        movement.set_parked(False)
        movement.set_handbrake_input(False)
        movement.set_target_gear(1, True)
        mesh.set_physics_linear_velocity(speed)

    # Forward speed is published through the asynchronous Chaos output.
    speed_deadline = now() + 1.0
    while any(movement.get_forward_speed() * 0.036 < START_KMH - 3
              for _, _, movement, _ in subjects.values()):
        if now() >= speed_deadline:
            raise RuntimeError("Chaos did not report the seeded forward speed on all four vehicles")
        yield
    for name, (_, _, movement, _) in subjects.items():
        REPORT["vehicles"][name]["brake_start_kmh"] = round(movement.get_forward_speed() * 0.036, 2)
        movement.set_brake_input(1.0)

    braking = set(VEHICLES)
    brake_time = now()
    while braking and now() < brake_time + 9.0:
        for name in tuple(braking):
            actor, mesh, movement, count = subjects[name]
            info = REPORT["vehicles"][name]
            pitch = actor.get_actor_rotation().pitch
            contacts = sum(wheel[0] for wheel in wheel_state(movement, count))
            info["brake_min_wheels_in_contact"] = min(info["brake_min_wheels_in_contact"], contacts)
            info["brake_peak_nose_down_deg"] = max(info["brake_peak_nose_down_deg"], -pitch)
            info["brake_peak_pitch_change_deg"] = max(info["brake_peak_pitch_change_deg"], info["rest_pitch_deg"] - pitch)
            if abs(movement.get_forward_speed()) <= 25.0:
                info["brake_stop_sec"] = round(now() - brake_time, 2)
                braking.remove(name)
        yield

    for name, info in REPORT["vehicles"].items():
        for field in ("brake_peak_nose_down_deg", "brake_peak_pitch_change_deg"):
            info[field] = round(info[field], 3)
        if not BASELINE:
            count = len(info["wheel_bones"])
            if abs(info["rest_pitch_deg"]) > 0.65 or info["brake_peak_nose_down_deg"] > 1.9:
                raise AssertionError(f"{name}: chassis pitch exceeded the balance target")
            if min(info["rest_wheels_in_contact"], info["brake_min_wheels_in_contact"]) != count:
                raise AssertionError(f"{name}: a wheel lost contact on the level test surface")
    if braking:
        raise AssertionError(f"Vehicles did not stop under service braking: {sorted(braking)}")
    REPORT["passed"] = True


def tick(_):
    try:
        if time.monotonic() - started > 75:
            raise TimeoutError("The heavy vehicle balance test exceeded 75 seconds")
        next(test)
        return
    except StopIteration:
        u.log("SDB_HEAVY_VEHICLE_BALANCE_PASSED")
    except Exception:
        REPORT["error"] = traceback.format_exc()
        u.log_error(REPORT["error"])
    u.unregister_slate_post_tick_callback(handle)
    OUTPUT.parent.mkdir(parents=True, exist_ok=True)
    OUTPUT.write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    settings.set_editor_property("bThrottleCPUWhenNotForeground", throttle_background)
    LEVEL.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


world = EDITOR.get_editor_world()
if LEVEL.is_in_play_in_editor() or not world or world.get_path_name().split(".", 1)[0] != MAP:
    raise RuntimeError("Open the saved integration level and stop PIE before running the balance test.")
settings = u.load_object(None, "/Script/UnrealEd.Default__EditorPerformanceSettings")
throttle_background = settings.get_editor_property("bThrottleCPUWhenNotForeground")
settings.set_editor_property("bThrottleCPUWhenNotForeground", False)
u.EditorPythonScripting.set_keep_python_script_alive(True)
started = time.monotonic()
test = run()
handle = u.register_slate_post_tick_callback(tick)
