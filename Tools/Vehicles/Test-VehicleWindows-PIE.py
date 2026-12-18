"""Check actual pistol input and independent complex window hits in the integration map."""

import json
import runpy
import traceback
from pathlib import Path

import unreal as u


TEST = runpy.run_path(str(Path(__file__).with_name("Test-SedanDamage-PIE.py")))
Trial, until, EDITOR, LEVEL = (TEST[key] for key in ("Trial", "until", "EDITOR", "LEVEL"))
OUTPUT = TEST["OUTPUT"].with_name("VehicleWindowsPIE.json")
REPORT = {"passed": False, "checks": [], "vehicles": {}}
V = u.Vector
VISIBILITY = u.CollisionChannel.ECC_VISIBILITY


def check(condition, message):
    if not condition:
        raise AssertionError(message)
    REPORT["checks"].append(message)
    u.log(f"SDB_WINDOW_TEST: {message}")


def get_panes(car):
    return [component for component in car.get_components_by_class(u.StaticMeshComponent)
            if component.component_has_tag("SDB.Vehicle.WindowPane")]


def trace(trial, start, end, complex_collision=True):
    if complex_collision:
        hit = u.SDBVehicleDamageComponent.trace_weapon(trial.world, start, end, trial.player, None)
        component = hit.to_tuple()[10]
        return (hit, component) if component else (None, None)
    hit = u.SystemLibrary.line_trace_single(trial.world, start, end, u.TraceTypeQuery.ECC_VISIBILITY, complex_collision,
                                           [trial.player], u.DrawDebugTrace.NONE, True)
    return (hit, hit.to_tuple()[10]) if hit else (None, None)


def is_broken(pane):
    return pane.get_collision_response_to_channel(VISIBILITY) != u.CollisionResponseType.ECR_BLOCK


def aim_at_pane(trial, pane):
    center, extent, _ = u.SystemLibrary.get_component_bounds(pane)
    car_center = trial.car.get_actor_location()
    axes = [V(1, 0, 0), V(-1, 0, 0), V(0, 1, 0), V(0, -1, 0), V(0, 0, 1)]
    axes += [axis * 0.8 + V(0, 0, 0.6) for axis in axes[:4]]
    axes.sort(key=lambda axis: (center - car_center).dot(axis) / (180 if axis.x else 82), reverse=True)
    blocked_by = set()
    direct_hits = 0
    for outward in axes:
        for x, y, z in ((0, 0, 0), (0.24, 0, 0), (-0.24, 0, 0), (0, 0.24, 0), (0, -0.24, 0),
                        (0, 0, 0.24), (0, 0, -0.24), (0.5, 0, 0.5), (-0.5, 0, 0.5)):
            aim = center + V(x * extent.x, y * extent.y, z * extent.z)
            start = aim + outward * 410
            end = aim - outward * max(35, extent.dot(V(abs(outward.x), abs(outward.y), abs(outward.z))) + 12)
            hit, component = trace(trial, start, end)
            if component == pane:
                return hit, start, hit.to_tuple()[5], outward
            if pane.line_trace_component(start, end, True, False, False):
                direct_hits += 1
                blocked_by.add(component.get_name() + "@" + component.get_owner().get_name() if component else "none")
    raise AssertionError(f"No clear shot for {trial.car.get_class().get_name()} {pane.get_name()} "
                         f"({center}, {extent}; {direct_hits} pane intersections; blockers {sorted(blocked_by)})")


def damage_with_trace(trial, hit, outward):
    u.GameplayStatics.apply_point_damage(trial.car, 26, outward * -1, hit, trial.pc, trial.player, None)


def test_pistol(trial):
    panes = get_panes(trial.car)
    target, = [pane for pane in panes if pane.get_attach_parent().get_name() == "DriverFrontDoorGlass"]
    _, start, aim, outward = aim_at_pane(trial, target)
    yield from trial.camera(V(270, -490, 200), V(37, -45, 125))
    capture_camera = u.GameplayStatics.get_actor_of_class(trial.world, u.CameraActor)
    yield from trial.capture("WindowBefore")
    trial.pc.set_view_target_with_blend(trial.player, 0.0)
    trial.player.set_actor_location(V(start.x, start.y, trial.player.get_actor_location().z), False, True)
    yield from trial.wait(0.35)
    yield from trial.tap("One")
    weapons = trial.pc.get_editor_property("weapons")
    yield from until(lambda: weapons.get_editor_property("weapon_state") == u.SDBWeaponState.READY, 10,
                     "The pistol did not equip")
    trial.pedal("RightMouseButton", True)
    for _ in range(40):
        camera = trial.pc.player_camera_manager
        trial.pc.set_control_rotation(u.MathLibrary.find_look_at_rotation(camera.get_camera_location(), aim))
        yield
    yield from trial.tap("LeftMouseButton")
    yield from until(lambda: is_broken(target), 8,
                     "Actual pistol fire did not break the driver window")
    trial.pedal("RightMouseButton", False)
    parent = target.get_attach_parent()
    mask = trial.damage.get_editor_property("hidden_window_material")
    check(target.get_editor_property("hidden_in_game") and mask in parent.get_materials(),
          "A pistol shot removes the driver window from the render mesh")
    check(all(not is_broken(p) for p in panes if p != target),
          "The remaining windows retain their collision")
    check(trace(trial, start, aim - outward * 10)[1] != target,
          "The broken opening no longer blocks the same shot")
    check(all(trial.damage.get_region_damage(region) == 0 for region in
              (u.SDBVehicleDamageRegion.FRONT, u.SDBVehicleDamageRegion.REAR,
               u.SDBVehicleDamageRegion.DRIVER_SIDE, u.SDBVehicleDamageRegion.PASSENGER_SIDE)),
          "The shot only damages the glass")
    yield from trial.tap("Q")
    yield from until(lambda: weapons.get_editor_property("weapon_state") == u.SDBWeaponState.HOLSTERED, 10,
                     "The pistol did not holster after the shot")
    trial.pc.set_view_target_with_blend(capture_camera, 0.0)
    yield from until(lambda: (trial.pc.player_camera_manager.get_camera_location() -
                              capture_camera.get_actor_location()).length() < 5, 5,
                     "The comparison camera did not return after the shot")
    yield from trial.capture("WindowAfter")
    REPORT["images"] = {stage.lower(): TEST["REPORT"][f"Window{stage}_image"] for stage in ("Before", "After")}


def test_vehicle(trial, car):
    trial.car = car
    trial.chassis = car.get_component_by_class(u.SkeletalMeshComponent)
    trial.movement = car.get_component_by_class(u.ChaosWheeledVehicleMovementComponent)
    trial.damage = car.get_component_by_class(u.SDBVehicleDamageComponent)
    trial.movement.set_parked(True)
    car.set_actor_location_and_rotation(V(-5600, -5200, max(30, car.get_actor_location().z)), u.Rotator(), False, True)
    trial.chassis.set_physics_linear_velocity(V())
    trial.chassis.set_physics_angular_velocity_in_degrees(V())
    trial.move_pawn(trial.player, V(-1050, -495, 110))
    yield from trial.wait(0.45)
    panes = get_panes(car)
    name = car.get_class().get_name()
    check(len(panes) >= 3, f"{name} has individual windows")
    target = max((pane for pane in panes if "Fixed" in pane.get_name()),
                 key=lambda pane: u.SystemLibrary.get_component_bounds(pane)[2])
    hit, start, aim, outward = aim_at_pane(trial, target)
    source = target.get_attach_parent()
    front = next(part for part in car.get_components_by_class(u.StaticMeshComponent) if part.get_name() == "DamageFrontGlass")
    materials = trial.damage.get_editor_property("combined_window_materials")
    trim = {part: [(idx, mat) for idx, mat in enumerate(part.get_materials()) if mat not in materials]
            for part in (source, front)}
    collisions = {pane: is_broken(pane) for pane in panes if pane != target}
    check(trace(trial, start, aim - outward * 10, complex_collision=False)[1] not in panes,
          f"{name} windows do not intercept simple traces")
    damage_with_trace(trial, hit, outward)
    check(is_broken(target) and target.get_editor_property("hidden_in_game") and
          trace(trial, start, aim - outward * 10)[1] != target, f"{name} breaks the selected fixed pane")
    check(all(is_broken(pane) == state for pane, state in collisions.items()) and
          all(part.get_material(index) == mat for part, slots in trim.items() for index, mat in slots),
          f"{name} keeps the other glass and light covers")
    check(all(not pane.get_editor_property("hidden_in_game") for pane in panes
              if pane != target and pane.get_attach_parent() == source),
          f"{name} draws the surviving fixed panes")
    REPORT["vehicles"][name] = len(panes)


def run():
    trial = Trial()
    yield from trial.start()
    yield from test_pistol(trial)
    hitch = next(actor for actor in u.GameplayStatics.get_all_actors_of_class(trial.world, u.PhysicsConstraintActor)
                 if actor.actor_has_tag("SDB.TractorHitch"))
    hitch.get_component_by_class(u.PhysicsConstraintComponent).break_constraint()
    cars = u.GameplayStatics.get_all_actors_of_class(trial.world, u.SDBDrivableVehicle)
    check(len(cars) == 13, "The integration map contains all 13 vehicles")
    failures = REPORT.setdefault("failures", {})
    for car in cars:
        try:
            yield from test_vehicle(trial, car)
        except (AssertionError, RuntimeError, TimeoutError) as error:
            failures[car.get_class().get_name()] = str(error)
        finally:
            car.destroy_actor()
    REPORT["passed"] = not failures


def tick(_delta):
    try:
        next(test)
        return
    except StopIteration:
        if REPORT["passed"]:
            u.log("SDB_VEHICLE_WINDOWS_PIE_PASSED")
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
