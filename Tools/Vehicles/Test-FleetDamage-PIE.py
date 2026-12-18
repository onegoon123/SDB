"""Exercise front shell damage, individual wheel hits, ignition and wrecks across the fleet."""
import json
import math
import runpy
import traceback
from pathlib import Path

import unreal as u


TOOLS = Path(__file__).resolve().parent
TEST = runpy.run_path(str(TOOLS / "Test-SedanDamage-PIE.py"))
TIRE = runpy.run_path(str(TOOLS / "Test-SedanTirePuncture-PIE.py"))
REGION = TEST["REGION"]
Trial, until, LEVEL, EDITOR = (TEST[key] for key in ("Trial", "until", "LEVEL", "EDITOR"))
OUTPUT = TEST["OUTPUT"].with_name("FleetDamagePIE.json")
REPORT = {"passed": False, "vehicles": {}, "failures": {}}
V = u.Vector


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def test_vehicle(trial, vehicle, label, capture):
    trial.car = vehicle
    trial.chassis = vehicle.get_component_by_class(u.SkeletalMeshComponent)
    trial.movement = vehicle.get_component_by_class(u.ChaosWheeledVehicleMovementComponent)
    damage = vehicle.get_component_by_class(u.SDBVehicleDamageComponent)
    trial.movement.set_parked(True)
    start = V(-5600, -5200, max(30, vehicle.get_actor_location().z))
    vehicle.set_actor_location_and_rotation(start, u.Rotator(), False, True)
    trial.chassis.set_physics_linear_velocity(V())
    trial.chassis.set_physics_angular_velocity_in_degrees(V())
    trial.move_pawn(trial.player, V(-1050, -495, 110))
    yield from trial.wait(0.45)

    parts = {part.get_name(): part for part in vehicle.get_components_by_class(u.StaticMeshComponent)}
    profiles = {str(profile.get_editor_property("mesh_component")): profile
                for profile in damage.get_editor_property("visuals")}
    wheel_indices = {str(setup.get_editor_property("bone_name")).casefold(): index
                     for index, setup in enumerate(trial.movement.get_editor_property("wheel_setups"))}
    wheels = {name: part for name, part in parts.items() if name.startswith("SM_Wheel_")}
    require(len(wheels) == len(wheel_indices), f"{label}: wheel count mismatch")
    before = set()
    intact_radii = TIRE["wheel_radii"](trial)
    for name, wheel in wheels.items():
        index = wheel_indices[str(wheel.get_attach_socket_name()).casefold()]
        hit, origin, target = TIRE["trace_tire"](trial, wheel, approaches=(0, -260, 260))
        direction = target - origin
        u.GameplayStatics.apply_point_damage(vehicle, 26, direction / direction.length(), hit, trial.pc, trial.player, None)
        before.add(index)
        require(before == {i for i in range(len(wheels)) if damage.is_tire_punctured(i)}, f"{label}: incorrect hit on {name}")
        require(wheel.get_editor_property("static_mesh") == profiles[name].get_editor_property("wreck_mesh"),
                f"{label}: missing torn rubber on {name}")
        yield from until(lambda: TIRE["wheel_radii"](trial)[index] < 0.85 * intact_radii[index], 8,
                         f"{label}: Chaos did not apply the radius for {name}")
        radii = TIRE["wheel_radii"](trial)
        require(0 < radii[index] < 0.85 * intact_radii[index] and
                all(abs(radii[i] - intact_radii[i]) < 0.03 for i in range(len(wheels)) if i not in before),
                f"{label}: wrong Chaos radius after hitting {name}: {intact_radii} -> {radii}")
    require(not damage.is_drive_disabled(), f"{label}: tire damage unexpectedly disabled the engine")

    front = parts["DamageFrontBody"]
    offset = damage.get_editor_property("effect_offset")
    center, extent, _ = u.SystemLibrary.get_component_bounds(front)
    hit = trace_front(trial, center, extent)
    require(hit, f"{label}: front chassis was unreachable")
    intact = front.get_editor_property("static_mesh")
    rifle = u.load_asset("/Game/Weapons/Rifle/DA_Rifle")
    shot_damage = rifle.get_editor_property("damage")
    modifier = damage.get_engine_shot_damage_multiplier()
    shots = math.ceil(damage.get_editor_property("disable_drive_damage") / (shot_damage * modifier))
    require(40 <= shots <= 50, f"{label}: engine durability falls outside the rifle hit target")
    for _ in range(shots - 1):
        u.GameplayStatics.apply_point_damage(vehicle, shot_damage, V(-1, 0, 0), hit, trial.pc, trial.player, None)
    require(not damage.is_drive_disabled(), f"{label}: the engine shut down before the last hit")
    u.GameplayStatics.apply_point_damage(vehicle, shot_damage, V(-1, 0, 0), hit, trial.pc, trial.player, None)
    require(front.get_editor_property("static_mesh") == intact and damage.get_region_damage(REGION.FRONT) == 0
            and damage.is_drive_disabled() and
            not damage.is_engine_burning() and not damage.has_exploded(), f"{label}: gunfire did not start the smoke stage")
    triggered = trial.now()
    if capture:
        x = 1 if offset.x > 0 else -1
        yield from trial.camera(V(x * (extent.x + 630), 680, 380), offset + V(0, 0, 50))
    yield from until(damage.is_engine_burning, 10, f"{label}: no engine fire")
    require(any(isinstance(effect, u.ParticleSystemComponent) and effect.is_active()
                for effect in trial.chassis.get_children_components(False)), f"{label}: no flame particles")
    if capture:
        yield from trial.wait(0.65)
        yield from trial.capture(label + "Fire")
    yield from until(damage.has_exploded, 12, f"{label}: no automatic explosion")
    wreck_time = damage.get_explosion_world_time() - triggered
    require(abs(wreck_time - damage.get_editor_property("explosion_delay")) < 0.35 and not damage.is_engine_burning(),
            f"{label}: incorrect detonation or flame cleanup")
    for name, profile in profiles.items():
        require(parts[name].get_editor_property("static_mesh") == profile.get_editor_property("wreck_mesh"),
                f"{label}: missing wreck on {name}")
    soot = damage.get_editor_property("scorched_paint")
    require(soot in front.get_materials() and all(soot in wheel.get_materials() for wheel in wheels.values()),
            f"{label}: dark wreck materials missing")
    REPORT["vehicles"][label] = {"tires": len(wheels), "rifle_engine_hits_to_disable": shots, "fuse_seconds": wreck_time}
    u.log(f"SDB_FLEET_DAMAGE_PIE: {label} passed")
    if capture:
        yield from trial.wait(0.5)
        yield from trial.capture(label + "Wreck")


def trace_front(trial, center, extent):
    # Test the actual visibility collision at several heights and across the grille.
    for width in (0, -0.32, 0.32):
        for height in (0, -0.25, -0.45, 0.25, -0.65):
            origin = center + V(extent.x + 280, width * extent.y, height * extent.z)
            target = V(trial.car.get_actor_location().x, origin.y, origin.z)
            hit = u.SystemLibrary.line_trace_single(trial.world, origin, target, u.TraceTypeQuery.ECC_VISIBILITY,
                                                   True, [trial.player], u.DrawDebugTrace.NONE, True)
            if hit:
                _, _, _, _, _, impact_point, _, _, _, _, component, *_ = hit.to_tuple()
                local = u.MathLibrary.inverse_transform_location(trial.car.get_actor_transform(), impact_point)
                if component == trial.chassis and local.x > 120.0:
                    return hit


def run():
    trial = Trial()
    yield from trial.start()
    hitch, = [actor for actor in u.GameplayStatics.get_all_actors_of_class(trial.world, u.PhysicsConstraintActor)
              if actor.actor_has_tag("SDB.TractorHitch")]
    hitch.get_component_by_class(u.PhysicsConstraintComponent).break_constraint()
    all_cars = u.GameplayStatics.get_all_actors_of_class(trial.world, u.SDBDrivableVehicle)
    cars = sorted((car.get_class().get_name().removeprefix("BP_SDB").removesuffix("_C"), car) for car in all_cars)
    require(len(cars) == 13, "Expected 13 drivable vehicles in the integration map")
    for label, car in cars:
        try:
            yield from test_vehicle(trial, car, label, capture=label in {"CityBus", "Pickup", "TractorTruck"})
        except (AssertionError, RuntimeError, TimeoutError) as error:
            REPORT["failures"][label] = str(error)
            u.log_error(f"SDB_FLEET_DAMAGE_PIE: {label}: {error}")
        finally:
            car.destroy_actor()
    REPORT["passed"] = not REPORT["failures"]


def tick(_delta):
    try:
        next(test)
        return
    except StopIteration:
        if REPORT["passed"]:
            u.log("SDB_FLEET_DAMAGE_PIE_PASSED")
    except Exception:
        REPORT["error"] = traceback.format_exc()
        u.log_error(REPORT["error"])
    u.unregister_slate_post_tick_callback(handle)
    OUTPUT.write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    LEVEL.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


if __name__ == "__main__":
    TEST["prepare_map"]()
    u.EditorPythonScripting.set_keep_python_script_alive(True)
    test = run()
    handle = u.register_slate_post_tick_callback(tick)
