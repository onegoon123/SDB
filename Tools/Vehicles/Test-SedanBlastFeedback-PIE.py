"""Verify the real camera shake and rumble channels after a sedan explosion in PIE."""
import json
import time
import traceback
from pathlib import Path

import unreal as u


MAP = "/Game/Maps/L_SDB_Integration"
EDITOR = u.get_editor_subsystem(u.UnrealEditorSubsystem)
LEVEL = u.get_editor_subsystem(u.LevelEditorSubsystem)
OUTPUT = Path(u.Paths.project_dir()).resolve().parent / ".setup" / "SedanBlastFeedbackPIE.json"
REPORT = {"passed": False, "samples": []}
NO_EDIT_NOTIFICATION = u.PropertyAccessChangeNotifyMode.NEVER


def until(condition, duration, message):
    deadline = time.monotonic() + duration
    while not condition():
        if time.monotonic() > deadline:
            raise TimeoutError(message)
        yield


def wait(world, seconds):
    finish = u.GameplayStatics.get_time_seconds(world) + seconds
    yield from until(lambda: u.GameplayStatics.get_time_seconds(world) >= finish, 12, "PIE clock stopped")


def sample_blast(label, distance):
    LEVEL.editor_request_begin_play()
    yield from until(EDITOR.get_game_world, 45, "PIE did not start")
    world = EDITOR.get_game_world()
    pc = u.GameplayStatics.get_player_controller(world, 0)
    yield from until(pc.get_controlled_pawn, 14, "The player did not spawn")
    player = pc.get_controlled_pawn()
    # Keep the near sample alive and avoid re-running Blueprint construction in PIE.
    player.set_editor_property("can_be_damaged", False, NO_EDIT_NOTIFICATION)
    for pawn in u.GameplayStatics.get_all_actors_of_class(world, u.Pawn):
        enemy = pawn.get_component_by_class(u.SDBEnemyComponent)
        if enemy:
            enemy.set_component_tick_enabled(False)
            pawn.get_controller().stop_movement()

    car, = [car for car in u.GameplayStatics.get_all_actors_of_class(world, u.SDBDrivableVehicle)
            if car.actor_has_tag("SDB.DrivableSedan")]
    damage = car.get_component_by_class(u.SDBVehicleDamageComponent)
    chassis = car.get_component_by_class(u.SkeletalMeshComponent)
    car.get_component_by_class(u.ChaosWheeledVehicleMovementComponent).set_parked(True)
    car.set_actor_location_and_rotation(u.Vector(-4250, -1300, 35), u.Rotator(), False, True)
    chassis.set_physics_linear_velocity(u.Vector())
    chassis.set_physics_angular_velocity_in_degrees(u.Vector())
    damage.set_editor_property("explosion_delay", 0.8, NO_EDIT_NOTIFICATION)
    damage.set_editor_property("vehicle_chain_radius", 0.0, NO_EDIT_NOTIFICATION)
    yield from wait(world, 0.55)

    radius = damage.get_editor_property("blast_radius")
    offset = damage.get_editor_property("effect_offset")
    origin = u.MathLibrary.transform_location(chassis.get_world_transform(), offset)
    player.set_actor_location(u.Vector(origin.x, origin.y + distance, 110), False, True)
    yield from wait(world, 0.4)

    shake = pc.get_editor_property("vehicle_explosion_shake")
    if not shake or shake.get_name() != "CS_Explosion_01_C":
        raise RuntimeError("The default vehicle explosion camera shake is unavailable")
    read_feedback = u.SDBWeaponEditorLibrary.read_test_player_feedback
    before = read_feedback(pc, shake)
    if abs(before.x) + abs(before.y) > 0.001:
        raise RuntimeError("Blast feedback runs before the explosion")

    origin = u.MathLibrary.transform_location(chassis.get_world_transform(), offset)
    measured_distance = (origin - player.get_actor_location()).length()
    transform = car.get_actor_transform()
    hit = u.SystemLibrary.line_trace_single(
        world, u.MathLibrary.transform_location(transform, u.Vector(568, 0, 70)),
        u.MathLibrary.transform_location(transform, u.Vector(98, 0, 70)),
        u.TraceTypeQuery.ECC_VISIBILITY, False, [player], u.DrawDebugTrace.NONE, True)
    if not hit:
        raise RuntimeError("The front chassis did not answer the test gunshot trace")
    threshold = damage.get_editor_property("disable_drive_damage")
    multiplier = damage.get_engine_shot_damage_multiplier()
    u.GameplayStatics.apply_point_damage(car, (threshold + 1.0) / multiplier, u.Vector(-1, 0, 0), hit, pc, player, None)
    if not damage.is_drive_disabled():
        raise RuntimeError("The test gunshot did not disable the sedan")
    yield from until(lambda: u.SystemLibrary.is_valid(damage) and damage.has_exploded(), 10,
                     "The feedback test sedan did not explode")
    shake_peak = 0.0
    rumble_peak = 0.0
    sample_until = u.GameplayStatics.get_time_seconds(world) + 0.34
    while u.GameplayStatics.get_time_seconds(world) <= sample_until:
        value = read_feedback(pc, shake)
        shake_peak = max(shake_peak, value.x)
        rumble_peak = max(rumble_peak, value.y)
        yield
    yield from wait(world, 0.16)
    if abs(read_feedback(pc, shake).y) > 0.001:
        raise RuntimeError("The explosion rumble did not stop after the pulse")

    sample = {"label": label, "distance_cm": measured_distance, "radius_cm": radius,
              "camera_shake": shake_peak, "rumble": rumble_peak}
    REPORT["samples"].append(sample)
    u.log("SDB_SEDAN_FEEDBACK " + json.dumps(sample))
    LEVEL.editor_request_end_play()
    yield from until(lambda: EDITOR.get_game_world() is None, 14, "The feedback PIE session did not end")
    return sample


def run():
    near = yield from sample_blast("near", 200)
    middle = yield from sample_blast("middle", 500)
    edge = yield from sample_blast("inside_edge", 810)
    outside = yield from sample_blast("outside", 890)
    for effect in ("camera_shake", "rumble"):
        if not near[effect] > middle[effect] > edge[effect] > 0.0:
            raise AssertionError(f"{effect} did not get weaker with distance")
        if outside[effect] != 0.0:
            raise AssertionError(f"{effect} played outside the blast radius")
    REPORT["passed"] = True


def tick(_delta):
    try:
        next(test)
        return
    except StopIteration:
        u.log("SDB_SEDAN_FEEDBACK_PIE_PASSED")
    except Exception:
        REPORT["error"] = traceback.format_exc()
        u.log_error(REPORT["error"])
    u.unregister_slate_post_tick_callback(handle)
    OUTPUT.write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    if LEVEL.is_in_play_in_editor():
        LEVEL.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


if LEVEL.is_in_play_in_editor():
    raise RuntimeError("Stop PIE before running the sedan blast feedback test")
world = EDITOR.get_editor_world()
if not world or world.get_path_name().split(".", 1)[0] != MAP:
    if u.EditorLoadingAndSavingUtils.get_dirty_map_packages() or not LEVEL.load_level(MAP):
        raise RuntimeError("Save pending map edits before loading the integration map")

u.EditorPythonScripting.set_keep_python_script_alive(True)
test = run()
handle = u.register_slate_post_tick_callback(tick)
