"""PIE checks for SDB walking hulls and front door assemblies in L_SDB_Integration."""
import json
import math
from pathlib import Path
import time
import traceback

import unreal as u

EDITOR = u.get_editor_subsystem(u.UnrealEditorSubsystem)
LEVEL = u.get_editor_subsystem(u.LevelEditorSubsystem)
OUT = Path(u.Paths.project_dir()).resolve().parent / ".setup" / "FitDoors"
OUT.mkdir(parents=True, exist_ok=True)
G = u.GameplayStatics
M = u.MathLibrary
V = u.Vector
S = u.SDBVehicleDriverState


def wait(world, seconds):
    until = G.get_time_seconds(world) + seconds
    while G.get_time_seconds(world) < until:
        yield


def panel_depths(component, points, direction):
    mesh = u.new_object(u.DynamicMesh)
    lod = u.GeometryScriptMeshReadLOD(lod_type=u.GeometryScriptLODType.SOURCE_MODEL, lod_index=0)
    _, result = u.GeometryScript_AssetUtils.copy_mesh_from_static_mesh(
        component.get_editor_property("static_mesh"), mesh, u.GeometryScriptCopyMeshFromAssetOptions(), lod)
    assert result == u.GeometryScriptOutcomePins.SUCCESS
    _, bvh = mesh.build_bvh_for_mesh()
    lists = u.GeometryScript_List
    _, _, _, distances, _, _ = mesh.find_nearest_ray_intersections_with_mesh(
        bvh, lists.convert_array_to_vector_list(points), lists.convert_array_to_vector_list([direction]),
        u.GeometryScriptSpatialQueryOptions())
    mesh.reset()
    return lists.convert_scalar_list_to_array(distances)


def check_panel(parts, seat, sign):
    # A correctly animated handle and window can still leave the entire outer skin behind.
    # Compare the closed door with both fixed body halves along the same side-view rays.
    door = parts[seat + "FrontDoor"]
    pivot = door.get_editor_property("relative_location")
    bounds = door.get_editor_property("static_mesh").get_bounding_box()
    points = [V(x, sign * 65, z)
              for z in range(math.floor(bounds.min.z), math.ceil(bounds.max.z) + 1)
              for x in range(math.floor(bounds.min.x), math.ceil(bounds.max.x) + 1)]
    direction = V(0, -sign, 0)
    moving = panel_depths(door, points, direction)
    assert sum(depth > 0 for depth in moving) > 5000, seat
    body_points = [point + pivot for point in points]
    for part in ("SM_Frame", "DamageFrontBody"):
        fixed = panel_depths(parts[part], body_points, direction)
        assert len(moving) == len(fixed) == len(points)
        covered = sum(0 < body < panel - .1 for body, panel in zip(fixed, moving))
        assert covered == 0, (seat, part, covered)
    return sum(depth > 0 for depth in moving)


def check_car(car):
    parts = {c.get_name(): c for c in car.get_components_by_class(u.SceneComponent)}
    hull = parts["WalkingHull"]
    chassis = car.get_component_by_class(u.SkeletalMeshComponent)
    collision = u.GeometryScript_Collision
    count = collision.get_simple_collision_shape_count
    shapes = collision.get_simple_collision_from_component
    pawn = u.CollisionChannel.ECC_PAWN
    assert 1 <= count(shapes(hull)) == count(shapes(chassis)) <= 4
    assert hull.get_attach_parent() == chassis
    assert hull.get_collision_enabled() == u.CollisionEnabled.QUERY_ONLY
    assert hull.get_collision_response_to_channel(pawn) == u.CollisionResponseType.ECR_BLOCK
    assert not hull.get_editor_property("generate_overlap_events")
    assert parts["PedestrianCollision"].get_collision_enabled() == u.CollisionEnabled.NO_COLLISION
    for key, child in parts.items():
        if key.startswith("Traversal") and isinstance(child, u.ChildActorComponent):
            mesh = child.get_editor_property("child_actor").get_component_by_class(u.StaticMeshComponent)
            assert mesh.get_collision_response_to_channel(pawn) == u.CollisionResponseType.ECR_IGNORE, key
            assert mesh.get_collision_response_to_channel(u.CollisionChannel.ECC_TRAVERSABLE) == u.CollisionResponseType.ECR_BLOCK
    for seat in ("Driver", "Passenger"):
        door = parts[seat+"FrontDoor"]
        glass = parts[seat+"FrontDoorGlass"]
        assert glass.get_attach_parent() == door and door.get_attach_parent() == chassis
    # Sweep rays through the local volume. Empty corners and the roofline are allowed.
    hits = 0
    for z in (70, 100, 135, 160, 210, 300):
        for x in range(-200, 201, 50):
            start = M.transform_location(car.get_actor_transform(), V(x, -240, z))
            end = M.transform_location(car.get_actor_transform(), V(x, 240, z))
            if hull.line_trace_component(start, end, False, False, False):
                hits += 1
    assert hits > 0, car.get_name()
    return dict(shapes=count(shapes(hull)), rays_hit=hits)


def exercise(world, photos=False):
    pc = G.get_player_controller(world, 0)
    pawn = G.get_player_pawn(world, 0)
    driver = pc.get_editor_property("vehicle_driver")
    vehicles = {str(tag).removeprefix("SDB.Drivable"): car
                for car in G.get_all_actors_of_class(world, u.SDBDrivableVehicle)
                for tag in car.tags if str(tag).startswith("SDB.Drivable")}
    assert len(vehicles) == 13, list(vehicles)
    report = {name: check_car(car) for name, car in vehicles.items()}
    for name in ("Hatchback", "CompactVan", "Coupe", "Sedan"):
        car = vehicles[name]
        parts = {c.get_name(): c for c in car.get_components_by_class(u.StaticMeshComponent)}
        if name != "Sedan":
            for seat, sign in (("Driver", -1), ("Passenger", 1)):
                report[name][seat + "_panel_samples"] = check_panel(parts, seat, sign)
                yield
        door, glass = parts["DriverFrontDoor"], parts["DriverFrontDoorGlass"]
        pos = M.transform_location(car.get_actor_transform(), car.get_editor_property("driver_door"))
        face = M.find_look_at_rotation(pos - car.get_actor_right_vector()*42, pos)
        pawn.set_actor_location_and_rotation(pos - car.get_actor_right_vector()*42 + V(0, 0, 115), face, False, True)
        pc.set_control_rotation(u.Rotator(yaw=face.yaw - 28, pitch=-10))
        yield from wait(world, .8)
        for phase, finish in (("enter", S.DRIVING), ("exit", S.ON_FOOT)):
            u.SDBWeaponEditorLibrary.send_test_key(pc, "F", True)
            yield
            u.SDBWeaponEditorLibrary.send_test_key(pc, "F", False)
            start = G.get_time_seconds(world)
            peak = 0
            took_photo = False
            while driver.get_editor_property("state") != finish:
                angle = door.get_editor_property("relative_rotation").yaw
                peak = max(peak, angle)
                assert (door.get_forward_vector() - glass.get_forward_vector()).length() < .001, name
                if photos and not took_photo and angle > 48:
                    file = OUT / f"{name}-{phase}.png"
                    u.SystemLibrary.execute_console_command(world, f'HighResShot 1280x720 filename="{file.as_posix()}"', pc)
                    took_photo = True
                assert G.get_time_seconds(world) - start < 10, (name, phase)
                yield
            yield from wait(world, .45)
            assert peak > 35 and abs(door.get_editor_property("relative_rotation").yaw) < .2, (name, phase, peak)
            report[name][phase] = round(peak, 2)
        assert pawn.get_component_by_class(u.CharacterMoverComponent).is_on_ground(), name
        (OUT/"DoorHullPIE.json").write_text(json.dumps(report, indent=2))
    u.log("SDB_DOOR_HULL_PIE_PASSED")


def run():
    assert EDITOR.get_editor_world().get_name() == "L_SDB_Integration" and not EDITOR.get_game_world()
    LEVEL.editor_request_begin_play()
    while not EDITOR.get_game_world():
        yield
    world = EDITOR.get_game_world()
    yield from wait(world, 3)
    yield from exercise(world)


def tick(_):
    try:
        if time.monotonic() > deadline:
            raise TimeoutError("PIE timeout")
        next(seq)
        return
    except StopIteration:
        pass
    except Exception:
        u.log_error(traceback.format_exc())
    u.unregister_slate_post_tick_callback(handle)
    if LEVEL.is_in_play_in_editor():
        LEVEL.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


if __name__ == "__main__":
    u.EditorPythonScripting.set_keep_python_script_alive(True)
    deadline = time.monotonic() + 180
    seq = run()
    handle = u.register_slate_post_tick_callback(tick)
