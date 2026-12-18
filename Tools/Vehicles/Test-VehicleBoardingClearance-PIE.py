"""Check the live entry or exit pose against the moving door and chassis in PIE."""

import json
import runpy
import sys
import time
import traceback
from collections import Counter
from pathlib import Path

import unreal as u


MEASURE = runpy.run_path(str(Path(__file__).with_name("Measure-VehicleBoarding.py")))
OUTPUT = Path(u.Paths.project_dir()).resolve().parent / ".setup"
EDITOR = u.get_editor_subsystem(u.UnrealEditorSubsystem)
LEVEL = u.get_editor_subsystem(u.LevelEditorSubsystem)
DRIVER_STATE = u.SDBVehicleDriverState
BASELINE = "--baseline" in sys.argv
EXIT = "--exit" in sys.argv
SELECTED = {arg.partition("=")[2] for arg in sys.argv if arg.startswith("--vehicle=")}
SCREENSHOTS = "--screenshots" in sys.argv
REPORT = {"completed": False, "vehicles": {}}


def until(condition, message, timeout=10):
    deadline = time.monotonic() + timeout
    while not condition():
        if time.monotonic() >= deadline:
            raise TimeoutError(message)
        yield


def tap(pc, key):
    u.SDBWeaponEditorLibrary.send_test_key(pc, key, True)
    yield
    u.SDBWeaponEditorLibrary.send_test_key(pc, key, False)
    yield


def park_at_entrance(pawn, car, field, side):
    door = u.MathLibrary.transform_location(car.get_actor_transform(), car.get_editor_property(field))
    direction = car.get_actor_right_vector() * side
    location = door + direction * 42 + u.Vector(0, 0, 115)
    facing = u.MathLibrary.find_look_at_rotation(location, door + u.Vector(0, 0, 115))
    pawn.set_actor_location_and_rotation(location, facing, False, True)
    return facing


class RiderSamples:
    def __init__(self, pawn, clip, door):
        self.mesh = pawn.get_component_by_class(u.SkeletalMeshComponent)
        self.clip = clip
        self.door = door
        self.start = None
        self.previous = self.previous_frames = None
        self.counts = Counter()
        self.affected_frames = Counter()
        self.samples = 0
        self.peak_open = 0.0

    def sample(self, now, surfaces, chassis, frames):
        anim = self.mesh.get_anim_instance()
        if not isinstance(anim, u.AnimSingleNodeInstance) or anim.get_animation_asset() != self.clip:
            return
        if self.start is None:
            self.start = now
        self.peak_open = max(self.peak_open, abs(frames[self.door].rotation.rotator().yaw))
        positions = {name: u.MathLibrary.inverse_transform_location(
            chassis.get_world_transform(), self.mesh.get_socket_location(name)) for name in MEASURE["BONE_NAMES"]}
        categories = []
        for name, group, bone, _ in surfaces.hits(self.previous, positions, self.previous_frames, frames):
            kind = "door" if "Door" in name else "body"
            categories.append(f"{kind}_{group}")
        self.counts.update(categories)
        self.affected_frames.update(set(categories))
        self.samples += 1
        self.previous, self.previous_frames = positions, frames

    def result(self):
        return {"samples": self.samples, "intersection_frames": dict(self.affected_frames),
                "intersections": dict(self.counts), "peak_open_deg": round(self.peak_open, 2),
                "centerlines_clear": self.samples >= 12 and not self.counts}


def check_opening(car, seat, clip_field, sample):
    entry = car.get_editor_property(clip_field)
    shared = car.actor_has_tag("SDB.DrivableCityBus")
    curve = MEASURE["CURVES"][int(shared or seat == "passenger")]
    expected = MEASURE["door_curve_peak"](entry, curve)
    if abs(sample.peak_open - expected) > 1.0:
        raise AssertionError(f"{car.get_name()} {seat}: exit opened to {sample.peak_open:.1f}°, "
                             f"expected the entry angle of {expected:.1f}°")


def sample_car(world, car, name, pc, player, driver):
    chassis = car.get_component_by_class(u.SkeletalMeshComponent)
    components = {c.get_name(): c for c in car.get_components_by_class(u.StaticMeshComponent)}
    surfaces = MEASURE["BoardingSurfaces"](car)
    try:
        phase = "exit" if EXIT else "enter"
        player_sample = RiderSamples(player, car.get_editor_property(f"{phase}_animation"), "DriverFrontDoor")
        facing = park_at_entrance(player, car, "driver_door", 1 if name == "CityBus" else -1)
        pc.set_control_rotation(u.Rotator(pitch=-12, yaw=facing.yaw, roll=0))
        mover = player.get_component_by_class(u.CharacterMoverComponent)
        settle = u.GameplayStatics.get_time_seconds(world) + 0.65
        yield from until(lambda: u.GameplayStatics.get_time_seconds(world) >= settle and mover.is_on_ground()
                         and chassis.get_physics_linear_velocity().length() < 45, f"{name}: vehicle did not settle")
        yield from tap(pc, "F")

        def seated():
            return driver.get_editor_property("state") == DRIVER_STATE.DRIVING

        def walking():
            return driver.get_editor_property("state") == DRIVER_STATE.ON_FOOT

        if EXIT:
            yield from until(seated, f"{name}: driver must be seated before the exit test", 14)
            yield from tap(pc, "F")
        finished = walking if EXIT else seated

        deadline = time.monotonic() + 14
        screenshot_saved = False
        while time.monotonic() < deadline:
            now = u.GameplayStatics.get_time_seconds(world)
            frames = {part: MEASURE["relative"](components[part], chassis) for part in MEASURE["SURFACES"]}
            player_sample.sample(now, surfaces, chassis, frames)
            if (SCREENSHOTS and not screenshot_saved and name in ("Sedan", "Coupe", "HeavyTruck", "CityBus")
                    and player_sample.start is not None and 0.94 <= now - player_sample.start <= 1.3):
                kind = "VehicleExitDoor" if EXIT else "VehicleBoarding"
                shot = OUTPUT / f"{kind}-{name}.png"
                u.SystemLibrary.execute_console_command(world, f"HighResShot 1280x720 filename={shot.as_posix()}", pc)
                screenshot_saved = True
            if finished():
                break
            yield
        result = REPORT["vehicles"][name] = {"driver": player_sample.result()}
        if player_sample.samples < 12:
            raise AssertionError(f"{name}: could not sample the driver {phase} animation")
        if not EXIT:
            yield from tap(pc, "F")
        yield from until(walking, f"{name}: driver could not exit")
        if EXIT and not BASELINE:
            check_opening(car, "driver", "enter_animation", player_sample)
            yield from until(lambda: abs(components["DriverFrontDoor"].get_editor_property(
                "relative_rotation").yaw) < 1.0, f"{name}: driver door did not close")
        result["returned_to_walking"] = True
    finally:
        surfaces.release()


def run():
    LEVEL.editor_request_begin_play()
    yield from until(lambda: EDITOR.get_game_world() is not None, "PIE did not start", 40)
    world = EDITOR.get_game_world()
    pc = u.GameplayStatics.get_player_controller(world, 0)
    yield from until(lambda: pc and pc.get_controlled_pawn(), "Missing local player")
    driver = pc.get_editor_property("vehicle_driver")
    for car in u.GameplayStatics.get_all_actors_of_class(world, u.SDBDrivableVehicle):
        tag, = [str(tag) for tag in car.tags if str(tag).startswith("SDB.Drivable")]
        name = tag.removeprefix("SDB.Drivable")
        if SELECTED and name not in SELECTED:
            continue
        u.log(f"SDB_BOARDING_PIE: {name}")
        yield from sample_car(world, car, name, pc, pc.get_controlled_pawn(), driver)
    REPORT["completed"] = True


def tick(_):
    try:
        if time.monotonic() - started > 300:
            raise TimeoutError("The live boarding test exceeded its time limit")
        next(test)
        return
    except StopIteration:
        pass
    except Exception:
        REPORT["error"] = traceback.format_exc()
        u.log_error(REPORT["error"])
    u.unregister_slate_post_tick_callback(handle)
    prefix = "VehicleExitDoor" if EXIT else "VehicleBoarding"
    path = OUTPUT / (f"{prefix}BaselinePIE.json" if BASELINE else f"{prefix}ClearancePIE.json")
    path.write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    u.log(f"SDB_BOARDING_PIE_FINISHED: {path}")
    settings.set_editor_property("bThrottleCPUWhenNotForeground", previous_throttling)
    LEVEL.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


world = EDITOR.get_editor_world()
if LEVEL.is_in_play_in_editor() or not world or world.get_path_name().split(".", 1)[0] != "/Game/Maps/L_SDB_Integration":
    raise RuntimeError("Open the integration map and stop PIE before measuring boarding.")
settings = u.load_object(None, "/Script/UnrealEd.Default__EditorPerformanceSettings")
previous_throttling = settings.get_editor_property("bThrottleCPUWhenNotForeground")
settings.set_editor_property("bThrottleCPUWhenNotForeground", False)
u.EditorPythonScripting.set_keep_python_script_alive(True)
started = time.monotonic()
test = run()
handle = u.register_slate_post_tick_callback(tick)
