"""Exercise per-tire gun hits and compare intact versus punctured driving in PIE."""
import json
import runpy
import traceback
from pathlib import Path

import unreal as u


DAMAGE_TEST = runpy.run_path(str(Path(__file__).with_name("Test-SedanDamage-PIE.py")))
Trial = DAMAGE_TEST["Trial"]
until = DAMAGE_TEST["until"]
LEVEL = DAMAGE_TEST["LEVEL"]
EDITOR = DAMAGE_TEST["EDITOR"]
OUTPUT = DAMAGE_TEST["OUTPUT"].with_name("SedanTirePuncturePIE.json")
WHEEL_NAMES = ("SM_Wheel_Front_L", "SM_Wheel_Front_R", "SM_Wheel_Rear_L", "SM_Wheel_Rear_R")
REPORT = {"passed": False, "checks": []}
HIT_COMPONENT_INDEX = 10


def check(condition, message):
    if not condition:
        raise AssertionError(message)
    REPORT["checks"].append(message)
    u.log("SDB_TIRE_PUNCTURE_TEST: " + message)


def trace_tire(trial, wheel, approaches=(0,)):
    hit_mesh, = [part for part in trial.car.get_components_by_class(u.StaticMeshComponent)
                 if part.get_attach_parent() == wheel and part.get_num_materials() > 0]
    center, extent, _ = u.SystemLibrary.get_component_bounds(hit_mesh)
    side = -1 if wheel.get_name().endswith("_L") else 1
    out = trial.car.get_actor_right_vector() * side
    forward = trial.car.get_actor_forward_vector()
    up = trial.car.get_actor_up_vector()
    traces = []
    for x, z in ((0.82, -0.12), (-0.82, -0.12), (0.62, -0.58), (-0.62, -0.58), (0, -0.83),
                 (0.95, 0), (-0.95, 0), (0.4, -0.78), (-0.4, -0.78), (0, -0.94)):
        aim = center + forward * (extent.x * x) + up * (extent.z * z)
        for angle in approaches:
            start = aim + out * 500 + forward * angle
            hit = u.SystemLibrary.line_trace_single(
                trial.world, start, aim, u.TraceTypeQuery.ECC_VISIBILITY, True,
                [trial.player], u.DrawDebugTrace.NONE, True)
            component = hit.to_tuple()[HIT_COMPONENT_INDEX] if hit else None
            if component == hit_mesh:
                return hit, start, aim
            traces.append(component.get_name() if component else None)
    hit_result = hit_mesh.line_trace_component(start, aim - out * 100, True, False, False) is not None
    raise RuntimeError(f"The rubber does not block a shot on {wheel.get_name()} at {center} with extent {extent}, "
                       f"collision {hit_mesh.get_collision_enabled()}, direct hit {hit_result}, scene hits {traces}")


def wheel_radii(trial):
    return [wheel.get_wheel_radius() for wheel in trial.movement.get_editor_property("wheels")]


def coast(trial):
    trial.car.set_actor_location_and_rotation(u.Vector(-5650, -6250, 35), u.Rotator(), False, True)
    trial.chassis.set_physics_linear_velocity(u.Vector())
    trial.chassis.set_physics_angular_velocity_in_degrees(u.Vector())
    yield from trial.wait(0.65)
    trial.pedal("W", True)
    yield from until(lambda: trial.movement.get_forward_speed() > 250, 8, "The sedan did not accelerate")
    trial.pedal("W", False)
    trial.chassis.set_physics_linear_velocity(u.Vector(1000, 0, 0))
    trial.chassis.set_physics_angular_velocity_in_degrees(u.Vector())
    start = trial.car.get_actor_location()
    yaw = trial.car.get_actor_rotation().yaw
    yield from trial.wait(1.5)
    return {"lateral_cm": trial.car.get_actor_location().y - start.y,
            "heading_change_deg": (trial.car.get_actor_rotation().yaw - yaw + 180) % 360 - 180,
            "final_kmh": trial.movement.get_forward_speed() * 0.036}


def run():
    baseline = Trial()
    yield from baseline.start()
    yield from baseline.board()
    REPORT["intact_coast"] = yield from coast(baseline)
    LEVEL.editor_request_end_play()
    yield from until(lambda: EDITOR.get_game_world() is None, 14, "The intact PIE session did not end")

    trial = Trial()
    yield from trial.start()
    setups = trial.movement.get_editor_property("wheel_setups")
    wheel_indices = {str(setup.get_editor_property("bone_name")).casefold(): index for index, setup in enumerate(setups)}
    wheels = {name: trial.parts[name] for name in WHEEL_NAMES}
    index_by_name = {name: wheel_indices[str(wheel.get_attach_socket_name()).casefold()] for name, wheel in wheels.items()}
    intact_radii = wheel_radii(trial)
    intact_meshes = {name: wheel.get_editor_property("static_mesh") for name, wheel in wheels.items()}
    trial.shoot_damage(8, u.Vector(218, 0, 70))
    check(not any(trial.damage.is_tire_punctured(index) for index in index_by_name.values()),
          "A body hit leaves all four tires intact")
    for wheel in wheels.values():
        trace_tire(trial, wheel)
    target = WHEEL_NAMES[0]
    target_index = index_by_name[target]
    _, start, aim = trace_tire(trial, wheels[target])
    trial.player.set_actor_location(start + u.Vector(0, 0, 70), False, True)
    yield from trial.wait(0.4)
    yield from trial.tap("One")
    weapons = trial.pc.get_editor_property("weapons")
    yield from until(lambda: weapons.get_editor_property("weapon_state") == u.SDBWeaponState.READY, 8,
                     "The pistol did not equip")
    trial.pedal("RightMouseButton", True)
    for _ in range(30):
        camera = trial.pc.player_camera_manager
        trial.pc.set_control_rotation(u.MathLibrary.find_look_at_rotation(camera.get_camera_location(), aim))
        yield
    yield from trial.tap("LeftMouseButton")
    yield from until(lambda: trial.damage.is_tire_punctured(target_index), 8,
                     "The actual pistol shot did not puncture the selected tire")
    trial.pedal("RightMouseButton", False)
    yield from trial.wait(0.18)
    punctured_radii = wheel_radii(trial)
    REPORT["intact_wheel_radii_cm"] = intact_radii
    REPORT["punctured_wheel_radii_cm"] = punctured_radii
    check(wheels[target].get_editor_property("static_mesh").get_name().endswith("_BurstWreck")
          and 0 < punctured_radii[target_index] < intact_radii[target_index] * 0.85
          and all(not trial.damage.is_tire_punctured(index_by_name[name]) and
                  wheels[name].get_editor_property("static_mesh") == intact_meshes[name] and
                  abs(punctured_radii[index_by_name[name]] - intact_radii[index_by_name[name]]) < 0.01
                  for name in WHEEL_NAMES[1:]),
          "The pistol changes the mesh and Chaos radius of only the struck front-left tire")
    check(not trial.damage.is_drive_disabled() and not trial.damage.has_exploded(),
          "A puncture leaves the sedan drivable")

    yield from trial.camera(u.Vector(320, -450, 183), u.Vector(100, -36, 49))
    yield from trial.capture("PuncturedTire")
    REPORT["punctured_tire_image"] = DAMAGE_TEST["REPORT"]["PuncturedTire_image"]
    yield from trial.board()
    REPORT["punctured_coast"] = yield from coast(trial)
    intact, punctured = REPORT["intact_coast"], REPORT["punctured_coast"]
    check(punctured["heading_change_deg"] < intact["heading_change_deg"] - 2.0 and
          punctured["lateral_cm"] < intact["lateral_cm"] - 12.0 and punctured["final_kmh"] > 10.0,
          "With the wheel centered, the sedan keeps rolling and pulls toward the punctured left tire")
    LEVEL.editor_request_end_play()
    yield from until(lambda: EDITOR.get_game_world() is None, 14, "The punctured PIE session did not end")

    trial = Trial()
    yield from trial.start()
    for name in WHEEL_NAMES:
        before = {index for index in index_by_name.values() if trial.damage.is_tire_punctured(index)}
        hit, start, aim = trace_tire(trial, trial.parts[name])
        direction = aim - start
        u.GameplayStatics.apply_point_damage(trial.car, 26, direction / direction.length(), hit, trial.pc, trial.player, None)
        after = {index for index in index_by_name.values() if trial.damage.is_tire_punctured(index)}
        check(after == before | {index_by_name[name]}, f"Only the struck tire is added for {name}")
    REPORT["passed"] = True


def tick(_delta):
    try:
        next(test)
        return
    except StopIteration:
        u.log("SDB_TIRE_PUNCTURE_PIE_PASSED")
    except Exception:
        REPORT["error"] = traceback.format_exc()
        u.log_error(REPORT["error"])
    u.unregister_slate_post_tick_callback(handle)
    OUTPUT.write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    LEVEL.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


if __name__ == "__main__":
    DAMAGE_TEST["prepare_map"]()
    u.EditorPythonScripting.set_keep_python_script_alive(True)
    test = run()
    handle = u.register_slate_post_tick_callback(tick)
