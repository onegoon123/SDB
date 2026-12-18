"""Compare fleet body roll during a sustained turn, steering reversal and release in PIE."""
import json
import runpy
import sys
import time
import traceback
from pathlib import Path
from statistics import mean

import unreal as u

FLEET = runpy.run_path(str(Path(__file__).with_name("VehicleFleet.py")))["FLEET"]
ORDER = ("Sedan", "CityBus", "SportSedan", "Pickup", *(v["name"] for v in FLEET if v["name"] != "CityBus"))
SELECTED = [arg.partition("=")[2] for arg in sys.argv if arg.startswith("--vehicle=")]
NAMES = SELECTED or ORDER
STAGE = "Baseline" if "--baseline" in sys.argv else "Tuned"
CHECK_LIMITS = "--limits" in sys.argv
if CHECK_LIMITS:
    STAGE = "Limits"
OUT = Path(u.Paths.project_dir()).resolve().parent / ".setup"
FILE = OUT / ("FleetRoll" + STAGE + ("-" + "-".join(SELECTED) if SELECTED else "") + "PIE.json")
CAPTURE = "--capture" in sys.argv
STOCK_AXLES = "--stock-axles" in sys.argv
TRACE = "--trace" in sys.argv
REPORT = {"speed_kmh": 35, "vehicles": {}, "complete": False}
LEVEL = u.get_editor_subsystem(u.LevelEditorSubsystem)
EDITOR = u.get_editor_subsystem(u.UnrealEditorSubsystem)
MAP = "/Game/Maps/L_SDB_Integration"


def until(condition, message, timeout=15):
    deadline = time.monotonic() + timeout
    while not condition():
        if time.monotonic() >= deadline:
            raise RuntimeError(message)
        yield


def benchmark():
    LEVEL.editor_request_begin_play()
    yield from until(lambda: EDITOR.get_game_world(), "PIE did not start", 45)
    world = EDITOR.get_game_world()
    pc = u.GameplayStatics.get_player_controller(world, 0)
    yield from until(lambda: pc.get_controlled_pawn(), "Missing player")
    pawn = pc.get_controlled_pawn()
    driver = pc.get_editor_property("vehicle_driver")
    cars = u.GameplayStatics.get_all_actors_of_class(world, u.SDBDrivableVehicle)

    def now():
        return u.GameplayStatics.get_time_seconds(world)

    def wait(seconds):
        end = now() + seconds
        yield from until(lambda: now() >= end, "PIE stopped advancing")

    def interact():
        u.SDBWeaponEditorLibrary.send_test_key(pc, "F", True)
        yield
        u.SDBWeaponEditorLibrary.send_test_key(pc, "F", False)

    def steer(device, sign):
        if device == "keyboard":
            for key, down in (("D", sign == 1), ("A", sign == -1)):
                u.SDBWeaponEditorLibrary.send_test_key(pc, key, down)
        else:
            command = f"Input.+key Gamepad_LeftX {sign * 0.8}" if sign else "Input.-key Gamepad_LeftX"
            u.SystemLibrary.execute_console_command(world, command, pc)

    for name in NAMES:
        if all(d in REPORT["vehicles"].get(name, {}) for d in ("keyboard", "gamepad")):
            continue
        u.log("SDB_ROLL_TRIAL " + name)
        car, = [c for c in cars if c.actor_has_tag("SDB.Drivable" + name)]
        mesh = car.get_component_by_class(u.SkeletalMeshComponent)
        move = car.get_component_by_class(u.ChaosWheeledVehicleMovementComponent)
        count = len(move.get_editor_property("wheel_setups"))
        running_start = name in ("TractorTruck", "HeavyTruck", "DeliveryVan")
        if STOCK_AXLES:
            # Recreate the original variant on its live PIE instance. Editor assets stay untouched.
            config = next(v for v in FLEET if v["name"] == name)
            source = config["source"]
            path = f"/Game/Vehicles/CitySampleVehicles/{source}/BP_{source}"
            vendor = u.get_default_object(u.load_class(None, path + ".BP_" + source + "_C"))
            original = vendor.get_component_by_class(u.ChaosWheeledVehicleMovementComponent)
            setups = original.get_editor_property("wheel_setups")
            move.set_editor_property("wheel_setups", setups)
            expected = [w.get_editor_property("wheel_class") for w in setups]
            yield from until(lambda: [w.get_class() for w in move.get_editor_property("wheels")] == expected,
                             "Chaos did not rebuild the reference axles for " + name)
        placement = car.get_actor_transform()
        lane = (-8400, -8400) if running_start else (-5000, -5400)
        start = u.Vector(*lane, max(55, placement.translation.z + 12))
        if name == "TractorTruck":
            # Compare the tractor chassis on the same course without trailer yaw forces.
            for hitch in u.GameplayStatics.get_all_actors_with_tag(world, "SDB.TractorHitch"):
                hitch.get_component_by_class(u.PhysicsConstraintComponent).break_constraint()

        def reset():
            car.set_actor_location_and_rotation(start, u.Rotator(), False, True)
            mesh.set_physics_angular_velocity_in_degrees(u.Vector())
            mesh.set_physics_linear_velocity(u.Vector())

        if name != "HeavyTruck":
            reset()
        yield from wait(0.8)
        door = u.MathLibrary.transform_location(car.get_actor_transform(), car.get_editor_property("driver_door"))
        pawn.set_actor_location(door + u.Vector(0, 30 if name == "CityBus" else -30, 115), False, True)
        yield from wait(0.65)
        mover = pawn.get_component_by_class(u.CharacterMoverComponent)
        yield from until(lambda: mover.is_on_ground() and mesh.get_physics_linear_velocity().length() < 45,
                         "Driver or vehicle did not settle for " + name)
        yield from interact()
        state = u.SDBVehicleDriverState
        yield from until(lambda: driver.get_editor_property("state") == state.DRIVING, "Cannot board " + name)
        results = REPORT["vehicles"][name] = {}
        for device in ("keyboard", "gamepad"):
            reset()
            yield from wait(0.85)
            if running_start:
                # The six-wheel trucks can still be bouncing after a teleport. Enter the turn
                # from a settled straight run and measure contact only after reaching road speed.
                yield from wait(1.2)
                neutral = []
                launch = now()
                while now() - launch < 1.6:
                    elapsed = now() - launch
                    velocity = mesh.get_physics_linear_velocity()
                    target = min(1, elapsed / 0.6) * 35 / 0.036
                    mesh.set_physics_linear_velocity(u.Vector(target, velocity.y, velocity.z))
                    if elapsed > 1.25:
                        neutral.append(car.get_actor_rotation().roll)
                    yield
            rest = mean(neutral) if running_start else car.get_actor_rotation().roll
            yaw0 = car.get_actor_rotation().yaw
            minimum_contacts = count
            samples = []
            try:
                for sign, duration in ((1, 1.85), (-1, 1.05), (0, 3.0 if running_start else 1.55)):
                    steer(device, sign)
                    phase = now()
                    readings = []
                    while now() - phase < duration:
                        forward = car.get_actor_forward_vector()
                        velocity = mesh.get_physics_linear_velocity()
                        # Control only forward speed. Leave lateral and vertical velocity to Chaos.
                        along = u.MathLibrary.dot_vector_vector(forward, velocity)
                        mesh.set_physics_linear_velocity(velocity + forward * (35 / 0.036 - along))
                        rot = car.get_actor_rotation()
                        contacts = sum(move.break_wheel_status(move.get_wheel_state(i))[0] for i in range(count))
                        if TRACE:
                            pos = car.get_actor_location()
                            results.setdefault(device + "_trace", []).append([
                                sign, round(now() - phase, 3), round(pos.x), round(pos.y), round(pos.z, 2),
                                round(rot.pitch, 2), round(rot.roll - rest, 2), contacts])
                        minimum_contacts = min(minimum_contacts, contacts)
                        readings.append((now() - phase, rot.roll - rest, rot.yaw - yaw0, move.get_steering_input()))
                        yield
                    samples.append(readings)
                    if CAPTURE and name in ("Sedan", "CityBus") and device == "keyboard" and sign == 1:
                        path = OUT / f"FleetRoll-{STAGE}-{name}.png"
                        u.SystemLibrary.execute_console_command(world, f"HighResShot 960x540 filename={path.as_posix()}", pc)
            finally:
                steer(device, 0)
            corner, reverse, released = samples
            if max(s[3] for s in corner) < 0.4 or min(s[3] for s in reverse) > -0.4:
                raise RuntimeError(f"{name}/{device}: steering input did not reverse")
            last_outside = max((s[0] for s in released if abs(s[1]) > 0.35), default=0)
            results[device] = {
                "corner_peak_deg": max(abs(s[1]) for s in corner),
                "corner_deg": round(mean(abs(s[1]) for s in corner if s[0] > 1.25), 3),
                "reversal_swing_deg": max(s[1] for s in corner + reverse) - min(s[1] for s in corner + reverse),
                "settle_s": round(last_outside, 3), "settled": abs(released[-1][1]) <= 0.35,
                "turn_deg": round(abs(corner[-1][2]), 2), "min_contacts": minimum_contacts, "wheels": count,
            }
        reset()
        yield from wait(0.8)
        yield from interact()
        yield from until(lambda: driver.get_editor_property("state") == state.ON_FOOT, "Cannot exit " + name)
        car.set_actor_transform(placement, False, True)
        FILE.write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    if CHECK_LIMITS:
        REPORT["limits_deg"] = {"corner_peak_deg": 2.0, "reversal_swing_deg": 4.0}
        REPORT["exceeded"] = [
            f"{name}/{device}/{metric}"
            for name, result in REPORT["vehicles"].items()
            for device in ("keyboard", "gamepad")
            for metric, limit in REPORT["limits_deg"].items()
            if result[device][metric] > limit]
        REPORT["passed"] = not REPORT["exceeded"]
    REPORT["complete"] = True


def tick(_):
    try:
        if time.monotonic() > timeout_at:
            raise TimeoutError("The fleet roll trial exceeded its time limit")
        next(test)
        return
    except StopIteration:
        pass
    except Exception:
        REPORT["error"] = traceback.format_exc()
        u.log_error(REPORT["error"])
    u.unregister_slate_post_tick_callback(handle)
    FILE.write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    performance.set_editor_property("bThrottleCPUWhenNotForeground", throttle)
    LEVEL.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


if STOCK_AXLES and (STAGE != "Baseline" or not SELECTED or not set(NAMES) <= {v["name"] for v in FLEET}):
    raise ValueError("Select original fleet variants with --baseline when using --stock-axles")
if LEVEL.is_in_play_in_editor():
    raise RuntimeError("Stop the current PIE session before testing")
if EDITOR.get_editor_world().get_path_name().split(".")[0] != MAP:
    if u.EditorLoadingAndSavingUtils.get_dirty_map_packages() or not LEVEL.load_level(MAP):
        raise RuntimeError("Open the saved integration map before testing")
if "--resume" in sys.argv:
    previous = json.loads(FILE.read_text(encoding="utf-8"))
    if previous["speed_kmh"] != REPORT["speed_kmh"] or previous["complete"]:
        raise ValueError("Resume requires an incomplete report at the same test speed")
    REPORT["vehicles"] = previous["vehicles"]
performance = u.get_default_object(u.load_class(None, "/Script/UnrealEd.EditorPerformanceSettings"))
throttle = performance.get_editor_property("bThrottleCPUWhenNotForeground")
performance.set_editor_property("bThrottleCPUWhenNotForeground", False)
u.EditorPythonScripting.set_keep_python_script_alive(True)
OUT.mkdir(parents=True, exist_ok=True)
timeout_at = time.monotonic() + 60 + len(NAMES) * 40
test = benchmark()
handle = u.register_slate_post_tick_callback(tick)
