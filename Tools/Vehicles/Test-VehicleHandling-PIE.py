"""Measure pedal response, steering, and wheel contact through real inputs in PIE."""

import json
import math
import runpy
import sys
import time
import traceback
from pathlib import Path

import unreal as u


SEDAN_CENTER = runpy.run_path(str(Path(__file__).with_name("Setup-Vehicle.py")))["SEDAN_CENTER_CM"]
MAP = "/Game/Maps/L_SDB_Integration"
EDITOR = u.get_editor_subsystem(u.UnrealEditorSubsystem)
LEVEL = u.get_editor_subsystem(u.LevelEditorSubsystem)
BASELINE = "--baseline" in sys.argv
DIRECTION_ONLY = "--direction-only" in sys.argv
NAME = "VehicleDirectionChanges" if DIRECTION_ONLY else "VehicleHandling"
NAME += "BaselinePIE" if BASELINE else "PIE"
OUTPUT = Path(u.Paths.project_dir()).resolve().parent / ".setup" / f"{NAME}.json"
REPORT = {}
LEFT_TRIGGER = "Gamepad_LeftTriggerAxis"
RIGHT_TRIGGER = "Gamepad_RightTriggerAxis"
LEFT_STICK = "Gamepad_LeftX"


def until(condition, seconds, message):
    deadline = time.monotonic() + seconds
    while not condition():
        if time.monotonic() >= deadline:
            raise RuntimeError(message)
        yield


def yaw_delta(start, end):
    return (end - start + 180.0) % 360.0 - 180.0


def check(condition, message):
    if not condition:
        raise RuntimeError(message)


def run():
    LEVEL.editor_request_begin_play()
    yield from until(lambda: EDITOR.get_game_world() is not None, 40, "PIE did not start")
    world = EDITOR.get_game_world()
    pc = u.GameplayStatics.get_player_controller(world, 0)
    yield from until(lambda: pc.get_controlled_pawn() is not None, 15, "Player did not spawn")
    car, = (actor for actor in u.GameplayStatics.get_all_actors_of_class(world, u.SDBDrivableVehicle)
            if actor.actor_has_tag("SDB.DrivableSedan"))
    mesh = car.get_component_by_class(u.SkeletalMeshComponent)
    movement = car.get_component_by_class(u.ChaosWheeledVehicleMovementComponent)
    driver = pc.get_editor_property("vehicle_driver")
    # The southern side of the integration floor provides a clear lane for high-speed tests.
    sedan_start = u.Vector(-5650, -6500, 35) if DIRECTION_ONLY else u.Vector(-4250, -1300, 35)

    def now():
        return u.GameplayStatics.get_time_seconds(world)

    def wait(seconds):
        deadline = now() + seconds
        yield from until(lambda: now() >= deadline, 8, "PIE did not advance")

    def key(name, down):
        u.SDBWeaponEditorLibrary.send_test_key(pc, name, down)

    def axis(name, value=None):
        command = f"Input.-key {name}" if value is None else f"Input.+key {name} {value}"
        u.SystemLibrary.execute_console_command(world, command, pc)

    def set_speed(kmh):
        mesh.set_physics_linear_velocity(u.Vector(kmh / 0.036, 0, 0))

    def reset_car():
        car.set_actor_location_and_rotation(sedan_start, u.Rotator(), False, True)
        mesh.set_physics_angular_velocity_in_degrees(u.Vector())
        set_speed(0)

    def signed_speed():
        return movement.get_forward_speed() * 0.036

    reset_car()
    yield from wait(1.0)
    door = u.MathLibrary.transform_location(car.get_actor_transform(), car.get_editor_property("driver_door"))
    pc.get_controlled_pawn().set_actor_location(door + u.Vector(0, -30, 115), False, True)
    yield from wait(0.6)
    key("F", True)
    yield
    key("F", False)
    yield from until(lambda: driver.get_editor_property("state") == u.SDBVehicleDriverState.DRIVING,
                     12, "Could not board the sedan")
    key("W", True)
    yield from until(lambda: signed_speed() >= 8, 8, "Keyboard throttle did not drive forward")
    key("W", False)

    REPORT["brake_rise_rate"] = movement.get_editor_property("brake_input_rate").get_editor_property("rise_rate")
    REPORT["throttle_fall_rate"] = movement.get_editor_property("throttle_input_rate").get_editor_property("fall_rate")
    REPORT["native_pedal_logic_loaded"] = (not movement.get_editor_property("reverse_as_brake")
                                           and REPORT["brake_rise_rate"] >= 10
                                           and REPORT["throttle_fall_rate"] >= 16)
    setup = movement.get_editor_property("steering_setup")
    curve = setup.get_editor_property("steering_curve").get_editor_property("external_curve")
    rate = movement.get_editor_property("steering_input_rate")
    measured_center = u.MathLibrary.inverse_transform_location(car.get_actor_transform(), mesh.get_center_of_mass())
    REPORT["center_of_mass_cm"] = [measured_center.x, measured_center.y, measured_center.z]
    REPORT["mass_kg"] = mesh.get_mass()
    engine = movement.get_editor_property("engine_setup")
    REPORT["max_engine_torque_nm"] = engine.get_editor_property("max_torque")
    REPORT["steering_setup"] = {"multiplier_at_32_mph": curve.get_float_value(32),
                                "multiplier_at_62_mph": curve.get_float_value(62),
                                "rise_rate": rate.get_editor_property("rise_rate"),
                                "fall_rate": rate.get_editor_property("fall_rate")}
    if not BASELINE:
        settings = REPORT["steering_setup"]
        check(abs(settings["multiplier_at_32_mph"] - 0.365) < 0.001
              and abs(settings["multiplier_at_62_mph"] - 0.175) < 0.001
              and (settings["rise_rate"], settings["fall_rate"]) == (4.0, 5.0),
              "The PIE sedan is missing the revised steering curve or input rates")
        check(abs(REPORT["mass_kg"] - 1650.0) < 1 and REPORT["max_engine_torque_nm"] == 250.0,
              "The PIE sedan is missing the revised mass or engine torque")
        check((measured_center - u.Vector(*SEDAN_CENTER)).length() < 0.5,
              f"Unexpected center of mass: {REPORT['center_of_mass_cm']}")
    wheels = movement.get_editor_property("wheels")
    wheel = wheels[0]
    if not BASELINE:
        check(all(w.get_editor_property("max_brake_torque") == 1250.0 for w in wheels),
              "The PIE sedan is missing the revised wheel brakes")

    def wheel_status(index):
        return movement.break_wheel_status(movement.get_wheel_state(index))

    if DIRECTION_ONLY:
        trials = REPORT["direction_changes"] = []
        for target_speed in (30, 45, 52, 60, 80, 100):
            for device in ("keyboard", "gamepad"):
                reset_car()
                yield from wait(0.65)
                if device == "keyboard":
                    key("W", True)
                else:
                    axis(RIGHT_TRIGGER, 1.0)
                try:
                    set_speed(target_speed)
                    yield from wait(0.12)
                    initial_speed = signed_speed()
                    check(abs(initial_speed - target_speed) < 4, f"Could not set speed near {target_speed} km/h")
                    initial_yaw = car.get_actor_rotation().yaw
                    trial = {"device": device, "target_kmh": target_speed, "initial_kmh": initial_speed,
                             "peak_kmh": initial_speed, "peak_roll_degrees": 0.0,
                             "peak_heading_change_degrees": 0.0, "fewest_ground_contacts": 4,
                             "seconds_without_four_contacts": 0.0, "hit_steering_targets": 0,
                             "min_throttle": 1.0}
                    trials.append(trial)
                    for direction in (1.0, -1.0, 1.0, -1.0):
                        steer_key = "D" if direction > 0 else "A"
                        if device == "keyboard":
                            key(steer_key, True)
                        else:
                            axis(LEFT_STICK, direction)
                        try:
                            got_steering = False
                            deadline = now() + 0.66
                            previous_time = now()
                            while now() < deadline:
                                rotation = car.get_actor_rotation()
                                contacts = sum(wheel_status(i)[0] for i in range(4))
                                trial["fewest_ground_contacts"] = min(trial["fewest_ground_contacts"], contacts)
                                if contacts < 4:
                                    trial["seconds_without_four_contacts"] += now() - previous_time
                                previous_time = now()
                                trial["peak_kmh"] = max(trial["peak_kmh"], signed_speed())
                                trial["min_throttle"] = min(trial["min_throttle"], movement.get_throttle_input())
                                trial["peak_roll_degrees"] = max(trial["peak_roll_degrees"], abs(rotation.roll))
                                trial["peak_heading_change_degrees"] = max(trial["peak_heading_change_degrees"],
                                                                            abs(yaw_delta(initial_yaw, rotation.yaw)))
                                got_steering |= (movement.get_steering_input() * direction > 0.95
                                                 and wheel.get_steer_angle() * direction > 2.0)
                                yield
                            trial["hit_steering_targets"] += int(got_steering)
                        finally:
                            if device == "keyboard":
                                key(steer_key, False)
                            else:
                                axis(LEFT_STICK)
                finally:
                    if device == "keyboard":
                        key("W", False)
                    else:
                        axis(RIGHT_TRIGGER)
        check(all(trial["hit_steering_targets"] == 4 and trial["peak_heading_change_degrees"] > 10
                  for trial in trials), "A trial missed the full left-right steering sequence")
        REPORT["all_wheels_grounded"] = all(trial["fewest_ground_contacts"] == 4 for trial in trials)
        REPORT["direction_changes_passed"] = REPORT["all_wheels_grounded"] and all(
            trial["peak_roll_degrees"] < 8 and trial["min_throttle"] > 0.95 for trial in trials)
        return

    suite = REPORT["steering"] = []
    max_brake_torque = wheel.get_editor_property("max_brake_torque")

    def front_brake_torque():
        return abs(wheel_status(0)[-2])  # Brake torque precedes the ABS flag.

    for target_speed in (30, 45, 60):
        for device in ("keyboard", "gamepad"):
            reset_car()
            yield from wait(0.65)
            set_speed(target_speed)
            yield from wait(0.10)
            initial_speed = signed_speed()
            initial_yaw = car.get_actor_rotation().yaw
            peak_steer = peak_roll = raw = 0.0
            min_contacts = 4
            if device == "keyboard":
                key("D", True)
            else:
                axis(LEFT_STICK, 0.55)
            try:
                deadline = now() + (0.18 if device == "keyboard" else 0.38)
                while now() < deadline:
                    peak_steer = max(peak_steer, abs(wheel.get_steer_angle()))
                    peak_roll = max(peak_roll, abs(car.get_actor_rotation().roll))
                    raw = max(raw, movement.get_steering_input())
                    min_contacts = min(min_contacts, sum(wheel_status(i)[0] for i in range(4)))
                    yield
            finally:
                if device == "keyboard":
                    key("D", False)
                else:
                    axis(LEFT_STICK)
            suite.append({"target_kmh": target_speed, "initial_kmh": initial_speed, "device": device,
                          "requested_steering": raw, "peak_wheel_steer_degrees": peak_steer,
                          "yaw_change_degrees": yaw_delta(initial_yaw, car.get_actor_rotation().yaw),
                          "peak_roll_degrees": peak_roll, "fewest_ground_contacts": min_contacts})
            check(abs(initial_speed - target_speed) < 3, f"Vehicle did not reach test speed {target_speed}")
            check((raw > 0.95 if device == "keyboard" else 0.15 < raw < 0.65),
                  f"No expected {device} steering input at {target_speed} km/h: {raw}")
            check(peak_steer > 0.8 and peak_roll < 12 and min_contacts >= 3,
                  f"Unstable or missing {device} steering at {target_speed} km/h")
    REPORT["steering_passed"] = True

    brakes = REPORT["braking"] = []
    for trigger in (0.25, 0.5, 1.0):
        reset_car()
        yield from wait(0.65)
        set_speed(40.0)
        yield from wait(0.10)
        initial_speed = signed_speed()
        axis(LEFT_TRIGGER, trigger)
        try:
            yield from wait(0.26)
            torque = front_brake_torque()
            brakes.append({"trigger": trigger, "raw_brake": movement.get_brake_input(),
                           "applied_brake": torque / max_brake_torque, "front_brake_torque": torque,
                           "speed_drop_kmh": initial_speed - signed_speed(),
                           "gear": movement.get_target_gear()})
        finally:
            axis(LEFT_TRIGGER)

    late_release = REPORT["late_brake_release"] = {}
    for device in ("keyboard", "gamepad"):
        reset_car()
        movement.set_target_gear(1, True)
        yield from wait(.65)
        set_speed(30)
        yield from wait(.12)
        if device == "keyboard":
            key("S", True)
        else:
            axis(LEFT_TRIGGER, 1.0)
        try:
            yield from until(lambda: signed_speed() < .9, 6, "Could not stop from 30 km/h")
            at_stop = car.get_actor_location()
            yield from wait(.20)
            gear = movement.get_target_gear()
        finally:
            if device == "keyboard":
                key("S", False)
            else:
                axis(LEFT_TRIGGER)
        yield from wait(1.25)
        late_release[device] = {"gear_at_release": gear, "speed_kmh": signed_speed(),
                                "rollback_cm": at_stop.x - car.get_actor_location().x}

    reset_car()
    movement.set_target_gear(1, True)
    yield from wait(0.65)
    set_speed(18)
    yield from wait(0.12)
    axis(LEFT_TRIGGER, 1.0)
    try:
        deadline = now() + 7
        prev_speed = signed_speed()
        stopped_at = None
        while movement.get_target_gear() >= 0:
            check(now() < deadline, "Held trigger did not engage reverse gear")
            prev_speed = signed_speed()
            if stopped_at is None and abs(prev_speed) <= .36:
                stopped_at = now()
            yield
        REPORT["stopped_before_reverse_s"] = now() - stopped_at if stopped_at is not None else 0
        velocity = mesh.get_physics_linear_velocity()
        REPORT["speed_at_reverse_kmh"] = math.hypot(velocity.x, velocity.y) * 0.036
        REPORT["speed_at_reverse_kmh_upper_bound"] = max(abs(prev_speed), abs(signed_speed()))
        yield from until(lambda: signed_speed() <= -5, 8, "Held trigger did not drive in reverse")
    finally:
        axis(LEFT_TRIGGER)
    before_return = signed_speed()
    key("W", True)
    try:
        yield from wait(0.10)
        REPORT["forward_key_while_reversing"] = {"initial_kmh": before_return, "gear": movement.get_target_gear(),
                                                "applied_brake": front_brake_torque() / max_brake_torque}
        yield from until(lambda: signed_speed() > 5, 8, "Forward key did not brake and then drive forward")
    finally:
        key("W", False)

    key("S", True)
    try:
        yield from until(lambda: signed_speed() <= -5, 8, "Holding S did not reverse after braking")
    finally:
        key("S", False)
    released_at = car.get_actor_location()
    REPORT["reverse_release_kmh"] = signed_speed()
    yield from wait(1.25)
    REPORT["reverse_coast_cm"] = (car.get_actor_location() - released_at).length()
    REPORT["reverse_final_kmh"] = signed_speed()
    if BASELINE:
        return
    check(REPORT["native_pedal_logic_loaded"], "The Editor module predates the native pedal change")
    check(all(row["gear_at_release"] >= 0 and row["rollback_cm"] < 3 and abs(row["speed_kmh"]) < .2
              for row in late_release.values()), "Late brake release caused unintended reverse motion")
    check(.25 <= REPORT["stopped_before_reverse_s"] <= .65, "Unexpected stop duration before reversing")
    check(REPORT["reverse_coast_cm"] < 80 and abs(REPORT["reverse_final_kmh"]) < .2,
          "Vehicle continued rolling after reverse was released")
    check(all(abs(row["raw_brake"] - row["trigger"]) < 0.03
              and abs(row["applied_brake"] - row["trigger"]) < 0.06 and row["gear"] > 0
              for row in brakes), "Forward service brake did not follow the trigger")
    check(0 < brakes[0]["front_brake_torque"] < brakes[1]["front_brake_torque"] < brakes[2]["front_brake_torque"],
          "The front brake torque did not increase with the trigger")
    check(0 < brakes[0]["speed_drop_kmh"] < brakes[1]["speed_drop_kmh"] < brakes[2]["speed_drop_kmh"],
          "The sedan did not decelerate more with a deeper trigger press")
    # Sampling stops on the first frame with reverse gear, so allow one frame of speed difference.
    check(REPORT["speed_at_reverse_kmh"] <= 1.1 and REPORT["speed_at_reverse_kmh_upper_bound"] <= 1.5,
          "Reverse gear engaged above near-stop speed")
    returning = REPORT["forward_key_while_reversing"]
    check(returning["gear"] < 0 and returning["applied_brake"] > 0.2,
          "Forward request did not use the service brake while reversing")
    REPORT["braking_passed"] = True


def tick(_delta):
    try:
        check(time.monotonic() - start < 100, "Vehicle handling check exceeded 100 seconds")
        next(test)
        return
    except StopIteration:
        if DIRECTION_ONLY:
            REPORT["passed"] = REPORT.get("direction_changes_passed", False)
        else:
            REPORT["passed"] = REPORT.get("steering_passed", False) and (BASELINE or REPORT.get("braking_passed", False))
    except Exception:
        REPORT["passed"] = False
        REPORT["error"] = traceback.format_exc()
        u.log_error(REPORT["error"])
    u.unregister_slate_post_tick_callback(handle)
    performance.set_editor_property("bThrottleCPUWhenNotForeground", previous_throttle)
    OUTPUT.parent.mkdir(parents=True, exist_ok=True)
    OUTPUT.write_text(json.dumps(REPORT, indent=2, allow_nan=False), encoding="utf-8")
    u.log(f"SDB_VEHICLE_HANDLING_RESULT {REPORT}")
    if EDITOR.get_game_world():
        LEVEL.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


if __name__ == "__main__":
    if LEVEL.is_in_play_in_editor():
        raise RuntimeError("Stop the current PIE session before running the vehicle handling check.")
    world = EDITOR.get_editor_world()
    if not world or world.get_path_name().split(".", 1)[0] != MAP:
        if u.EditorLoadingAndSavingUtils.get_dirty_map_packages() or not LEVEL.load_level(MAP):
            raise RuntimeError("Could not load the vehicle integration map.")
    performance = u.get_default_object(u.load_class(None, "/Script/UnrealEd.EditorPerformanceSettings"))
    previous_throttle = performance.get_editor_property("bThrottleCPUWhenNotForeground")
    performance.set_editor_property("bThrottleCPUWhenNotForeground", False)
    u.EditorPythonScripting.set_keep_python_script_alive(True)
    start = time.monotonic()
    test = run()
    handle = u.register_slate_post_tick_callback(tick)
