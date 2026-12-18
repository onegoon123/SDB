"""Compare the rendered camera response on foot, while boarding, and while driving."""
import json
import time
import traceback
from pathlib import Path

import unreal as u


EDITOR = u.get_editor_subsystem(u.UnrealEditorSubsystem)
LEVEL = u.get_editor_subsystem(u.LevelEditorSubsystem)
MAP = "/Game/Maps/L_SDB_Integration"
OUTPUT = Path(u.Paths.project_dir()).resolve().parent / ".setup" / "VehicleCameraPIE.json"
REPORT = {"passed": False}


def until(condition, seconds, message):
    deadline = time.monotonic() + seconds
    while not condition():
        if time.monotonic() > deadline:
            raise RuntimeError(message)
        yield


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def measure():
    LEVEL.editor_request_begin_play()
    yield from until(lambda: EDITOR.get_game_world() is not None, 25, "PIE did not begin")
    world = EDITOR.get_game_world()
    controller = u.GameplayStatics.get_player_controller(world, 0)
    yield from until(lambda: controller.get_controlled_pawn() is not None, 15, "Player did not spawn")
    pawn = controller.get_controlled_pawn()
    driver = controller.get_editor_property("vehicle_driver")
    manager = controller.get_editor_property("player_camera_manager")
    car, = (actor for actor in u.GameplayStatics.get_all_actors_of_class(world, u.SDBDrivableVehicle)
            if actor.actor_has_tag("SDB.DrivableSedan"))
    movement = car.get_component_by_class(u.ChaosWheeledVehicleMovementComponent)
    state = lambda: driver.get_editor_property("state")
    entering = u.SDBVehicleDriverState.ENTERING
    driving = u.SDBVehicleDriverState.DRIVING

    def now():
        return u.GameplayStatics.get_time_seconds(world)

    def wait(seconds):
        deadline = now() + seconds
        yield from until(lambda: now() >= deadline, seconds + 8, "World did not tick")

    def key(name, pressed):
        u.SDBWeaponEditorLibrary.send_test_key(controller, name, pressed)

    def tap_interact():
        key("F", True)
        yield
        key("F", False)
        yield

    def angles():
        return manager.get_camera_rotation()

    def difference(first, last):
        delta = u.MathLibrary.normalized_delta_rotator(last, first)
        return [abs(delta.yaw), abs(delta.pitch)]

    def yaw_offset():
        return u.MathLibrary.normalize_axis(angles().yaw - car.get_actor_rotation().yaw)

    def measure_return():
        def orbit():
            return [manager.get_editor_property(k) for k in ("OrbitYaw", "OrbitPitch")]

        def last_look():
            return manager.get_editor_property("LastVehicleLookTime")

        def age():
            return now() - last_look()

        def pulse(axis):
            previous = last_look()
            key(axis, True)
            yield
            key(axis, False)
            yield
            check(last_look() > previous, axis + " did not reset the idle timer")

        target_pitch = manager.get_editor_property("VehicleChasePitch")
        check(manager.get_editor_property("VehicleReturnDelay") == 3, "Expected a three-second delay")
        samples = REPORT["auto_return"] = {}
        for axis in ("Gamepad_RightX", "MouseX"):
            yield from pulse(axis)
            initial = orbit()
            check(abs(initial[0]) > 5, "Expected a manual orbit offset")
            while age() < 3:
                check(max(abs(a-b) for a, b in zip(orbit(), initial)) < .01, "Early camera return")
                yield
            while age() < 3.50:
                yield
            mid = orbit()
            samples[axis] = {"manual": initial, "returning": mid, "idle_seconds": age()}
            check(.2 < mid[0] / initial[0] < .95, "Expected gradual recentering")
            # The next device interrupts this return before it finishes.
        yield from wait(1.0)
        samples["settled"] = orbit()
        pivot = manager.get_editor_property("SmoothedVehiclePivot")
        samples["distance_cm"] = (manager.get_camera_location() - pivot).length()
        check(abs(yaw_offset()) < .2 and abs(angles().pitch - target_pitch) < .2, "Wrong chase angle")
        check(abs(samples["distance_cm"] - 465) < 1, "Wrong chase distance")

    def measure_heading_follow():
        reference = yaw_offset()
        start_yaw = car.get_actor_rotation().yaw
        peak_lag = 0.0
        key("W", True)
        try:
            yield from until(lambda: movement.get_forward_speed() >= 600, 6, "Could not accelerate for the camera turn")
            key("D", True)
            deadline = now() + 5
            while abs(u.MathLibrary.normalize_axis(car.get_actor_rotation().yaw - start_yaw)) < 38:
                check(now() < deadline, "Steering did not produce a clear turn")
                peak_lag = max(peak_lag, abs(u.MathLibrary.normalize_axis(yaw_offset() - reference)))
                yield
            turn_speed = movement.get_forward_speed() * 0.036
            if "-SDBCameraTurnScreenshot" in u.SystemLibrary.get_command_line():
                filename = OUTPUT.with_name("VehicleCameraCornerPIE.png").as_posix()
                u.SystemLibrary.execute_console_command(world, f"HighResShot 1280x720 filename={filename}", controller)
                yield
        finally:
            key("D", False)
            key("W", False)
        key("SpaceBar", True)
        try:
            yield from until(lambda: abs(movement.get_forward_speed()) < 20, 8, "Could not stop after the camera turn")
        finally:
            key("SpaceBar", False)
        yield from wait(1.1)
        settled = abs(u.MathLibrary.normalize_axis(yaw_offset() - reference))
        REPORT["actual_turn"] = {"speed_kmh": turn_speed, "peak_lag_degrees": peak_lag,
                                 "settled_error_degrees": settled}
        check(4 < peak_lag < 30 and settled < 2, "Camera did not lag the turn smoothly and catch up")

        # Cross the signed yaw boundary without changing the player's orbit input.
        car.set_actor_rotation(u.Rotator(yaw=170), True)
        yield from wait(1.3)
        start = angles().yaw
        car.set_actor_rotation(u.Rotator(yaw=-150), True)
        elapsed = now()
        yield from wait(0.09)
        early_time = now() - elapsed
        early_turn = u.MathLibrary.normalize_axis(angles().yaw - start)
        yield from wait(0.95)
        final_turn = u.MathLibrary.normalize_axis(angles().yaw - start)
        REPORT["wraparound_turn"] = {"early_seconds": early_time, "early_degrees": early_turn, "final_degrees": final_turn}
        check(2 < early_turn < 30 and 37 < final_turn < 43, "Camera did not take the short arc across 180 degrees")

    def look_rates():
        rates = {}
        for device, x, y in (("stick", "Gamepad_RightX", "Gamepad_RightY"), ("mouse", "MouseX", "MouseY")):
            start = angles()
            deadline = now() + 0.16
            mouse_delta = [0.0, 0.0]
            elapsed = 0.0
            while now() < deadline:
                frame = now()
                key(x, True)
                key(y, True)
                yield
                if device == "mouse":
                    # UE mouse smoothing varies with frame time. Measure degrees per
                    # delivered axis unit, not per synthetic key event.
                    for i, delta in enumerate(controller.get_input_mouse_delta()):
                        mouse_delta[i] += abs(delta)
                elapsed += min(now() - frame, 0.05)
            key(x, False)
            key(y, False)
            divisors = [elapsed, elapsed] if device == "stick" else mouse_delta
            rates[device] = [value / divisor for value, divisor in zip(difference(start, angles()), divisors)]
            yield from wait(0.1)
        return rates

    yield from wait(1.2)
    car.set_actor_location_and_rotation(u.Vector(-4250, -1300, 35), u.Rotator(), False, True)
    yield from wait(0.6)
    door = u.MathLibrary.transform_location(car.get_actor_transform(), car.get_editor_property("driver_door"))
    pawn.set_actor_location(door + u.Vector(0, -35, 115), False, True)
    controller.set_control_rotation(u.Rotator(pitch=-46, yaw=25))
    yield from wait(0.4)
    REPORT["on_foot_look_rates"] = yield from look_rates()
    controller.set_control_rotation(u.Rotator(pitch=-46, yaw=25))
    yield from wait(0.8)
    previous_position = manager.get_camera_location()
    previous_angles = angles()
    previous_time = now()
    yield from tap_interact()
    yield from until(lambda: state() == entering, 1.5, "Could not board at the driver door")
    start = now()
    max_step = max_angle = 0.0
    while now() - start < 0.55:
        position = manager.get_camera_location()
        rotation = angles()
        dt = max(now() - previous_time, 1 / 60)
        max_step = max(max_step, (position - previous_position).length() / dt / 60)
        max_angle = max(max_angle, max(difference(previous_angles, rotation)) / dt / 60)
        previous_position, previous_angles, previous_time = position, rotation, now()
        yield
    REPORT["handoff"] = {"max_cm_per_60hz_frame": max_step, "max_degrees_per_60hz_frame": max_angle}

    REPORT["boarding_look_rates"] = yield from look_rates()
    REPORT["look_during_entry"] = state() == entering
    yield from wait(0.25)
    previous_angles = angles()
    while state() == entering:
        previous_angles = angles()
        yield
    REPORT["seated_yaw_pitch_step_degrees"] = difference(previous_angles, angles())
    yield from until(lambda: state() == driving and controller.get_view_target() == car, 4, "Driving camera did not settle")
    REPORT["driving_look_rates"] = yield from look_rates()
    yield from measure_return()
    yield from measure_heading_follow()
    yield from tap_interact()
    yield from until(lambda: state() == u.SDBVehicleDriverState.ON_FOOT, 7, "Could not return on foot")
    yield from wait(0.5)
    REPORT["restored_on_foot"] = controller.get_view_target() == pawn
    matching_rates = all(expected > 0 and 0.8 * expected <= actual <= 1.2 * expected
                         for phase in ("boarding_look_rates", "driving_look_rates")
                         for device in ("mouse", "stick")
                         for actual, expected in zip(REPORT[phase][device], REPORT["on_foot_look_rates"][device]))
    REPORT["passed"] = (REPORT["look_during_entry"] and matching_rates and
                        max(REPORT["seated_yaw_pitch_step_degrees"]) < 2 and
                        max_step < 70 and max_angle < 6 and REPORT["restored_on_foot"])


def tick(_delta):
    try:
        if time.monotonic() - started > 75:
            raise RuntimeError("Camera test timed out")
        next(test)
        return
    except StopIteration:
        pass
    except Exception:
        REPORT["error"] = traceback.format_exc()
        u.log_error(REPORT["error"])
    u.unregister_slate_post_tick_callback(handle)
    OUTPUT.parent.mkdir(parents=True, exist_ok=True)
    OUTPUT.write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    u.log(f"SDB_VEHICLE_CAMERA_RESULT {REPORT}")
    if EDITOR.get_game_world():
        LEVEL.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


if __name__ == "__main__":
    if LEVEL.is_in_play_in_editor():
        raise RuntimeError("Stop PIE before running the camera test")
    world = EDITOR.get_editor_world()
    if not world or world.get_path_name().split(".", 1)[0] != MAP:
        if u.EditorLoadingAndSavingUtils.get_dirty_map_packages() or not LEVEL.load_level(MAP):
            raise RuntimeError("Could not load the saved integration map")
    u.EditorPythonScripting.set_keep_python_script_alive(True)
    started = time.monotonic()
    test = measure()
    handle = u.register_slate_post_tick_callback(tick)
