"""Measure the visible KH cap during driver entry, idle and exit in rendered integration PIE."""
import json
import time
import traceback
from pathlib import Path
import unreal as u

OUT = Path(u.Paths.project_dir()).resolve().parent / ".setup" / "DriverHeadroom"
OUT.mkdir(exist_ok=True)
EDITOR = u.get_editor_subsystem(u.UnrealEditorSubsystem)
LEVEL = u.get_editor_subsystem(u.LevelEditorSubsystem)
G = u.GameplayStatics
M = u.MathLibrary
S = u.SDBVehicleDriverState
V = u.Vector
REPORT = {}
# Approximate outer edge of the roof opening and maximum cap height while
# passing it, in chassis coordinates. The roof rails, lights and aerials are excluded.
LIMITS = {
    "Sedan": (68, 158, 162), "Hatchback": (65, 130, 133), "SportsCar": (60, 122, 125),
    "SportSedan": (67, 139, 145), "PoliceSedan": (67, 139, 145), "Taxi": (67, 139, 145),
    "Pickup": (79, 171, 176), "CompactVan": (78, 170, 175), "Coupe": (70, 162, 167),
    "CityBus": (115, 227, 258), "DeliveryVan": (100, 224, 239),
    "TractorTruck": (103, 284, 288), "HeavyTruck": (113, 303, 310),
}


def wait(seconds):
    end = G.get_time_seconds(EDITOR.get_game_world()) + seconds
    while G.get_time_seconds(EDITOR.get_game_world()) < end:
        yield


def tap(pc):
    u.SDBWeaponEditorLibrary.send_test_key(pc, "F", True)
    yield
    u.SDBWeaponEditorLibrary.send_test_key(pc, "F", False)
    yield


def roof_mesh(car, height):
    roof = u.new_object(u.DynamicMesh)
    for part in car.get_components_by_class(u.StaticMeshComponent):
        if part.get_name() not in ("SM_Frame", "DamageFrontBody", "SM_All_Trans", "DamageFrontGlass"):
            continue
        if not part.is_visible() or part.get_editor_property("hidden_in_game"):
            continue
        obj = u.new_object(u.DynamicMesh)
        lod = u.GeometryScriptMeshReadLOD(lod_type=u.GeometryScriptLODType.SOURCE_MODEL, lod_index=0)
        u.GeometryScript_AssetUtils.copy_mesh_from_static_mesh(
            part.get_editor_property("static_mesh"), obj, u.GeometryScriptCopyMeshFromAssetOptions(), lod)
        roof.append_mesh(obj, M.make_relative_transform(part.get_world_transform(), car.get_actor_transform()), True)
        obj.reset()
    plane = u.Transform()
    plane.translation = V(0, 0, height - 30)
    roof.apply_mesh_plane_cut(plane, u.GeometryScriptMeshPlaneCutOptions(
        flip_cut_side=True, fill_holes=False, fill_spans=False))
    # Only the front cab of the bus is within reach of the driver.
    if "SDB.DrivableCityBus" in map(str, car.tags):
        plane.translation = V(390, 0, 0)
        plane.rotation = M.make_rot_from_z(V(1, 0, 0)).quaternion()
        roof.apply_mesh_plane_cut(plane, u.GeometryScriptMeshPlaneCutOptions(
            flip_cut_side=True, fill_holes=False, fill_spans=False))
    assert roof.get_triangle_count()
    return roof


def head_pose(body):
    return body.get_socket_transform("head", u.RelativeTransformSpace.RTS_WORLD)


def cap_template(cap):
    # The cap follows the skull. Bind the source mesh to the head once.
    # Reading a skinned component's render buffers can race LOD streaming.
    lod = u.GeometryScriptMeshReadLOD(lod_type=u.GeometryScriptLODType.SOURCE_MODEL, lod_index=0)
    mesh, outcome = u.GeometryScript_AssetUtils.copy_mesh_from_skeletal_mesh(
        cap.get_editor_property("skeletal_mesh_asset"), u.new_object(u.DynamicMesh),
        u.GeometryScriptCopyMeshFromAssetOptions(), lod)
    assert mesh.get_triangle_count(), outcome
    pose = u.Transform()
    bone = "head"
    while str(bone) != "None":
        index = cap.get_bone_index(bone)
        assert index >= 0
        pose = M.compose_transforms(pose, cap.get_ref_pose_transform(index))
        bone = cap.get_parent_bone(bone)
    mesh.transform_mesh(M.make_relative_transform(u.Transform(), pose))
    return mesh


def measure(template, body, car, roof, hits, stamp):
    mesh = u.new_object(u.DynamicMesh)
    mesh.append_mesh(template, M.make_relative_transform(head_pose(body), car.get_actor_transform()), True)
    box = mesh.get_mesh_bounding_box()
    if mesh.is_intersecting_mesh(u.Transform(), roof, u.Transform())[1]:
        hits.append(stamp)
    mesh.reset()
    return [round(x, 2) for x in (box.min.x, box.max.x, box.min.y, box.max.y, box.max.z)]


def test(world, only=None, shots=False):
    pc = G.get_player_controller(world, 0)
    pawn = G.get_player_pawn(world, 0)
    driver = pc.get_editor_property("vehicle_driver")
    def appearance():
        visual = next(o for o in pawn.get_components_by_class(u.ChildActorComponent)
                      if o.get_name() == "KHAppearance").get_editor_property("child_actor")
        return {o.get_name(): o for o in visual.get_components_by_class(u.SkeletalMeshComponent)}

    if "-nullrhi" in u.SystemLibrary.get_command_line().lower():
        for component in appearance().values():
            component.set_editor_property("visibility_based_anim_tick_option",
                                          u.VisibilityBasedAnimTickOption.ALWAYS_TICK_POSE_AND_REFRESH_BONES)
        # Editing a Blueprint component can rerun construction and replace the child meshes.
        yield from wait(.4)
    parts = appearance()
    cap = parts["SkeletalMesh1"]
    assert cap.is_visible()
    body = parts["Body"]
    template = cap_template(cap)
    vehicles = {str(tag).removeprefix("SDB.Drivable"): car
                for car in G.get_all_actors_of_class(world, u.SDBDrivableVehicle)
                for tag in car.tags if str(tag).startswith("SDB.Drivable")}

    def state():
        return driver.get_editor_property("state")

    def now():
        return G.get_time_seconds(world)

    for name in only or LIMITS:
        car = vehicles[name]
        assert state() == S.ON_FOOT
        edge, header, ceiling = LIMITS[name]
        target = M.transform_location(car.get_actor_transform(), car.get_editor_property("driver_door"))
        pos = target + car.get_actor_right_vector() * (42 if name == "CityBus" else -42) + V(0, 0, 115)
        face = M.find_look_at_rotation(pos, target + V(0, 0, 115))
        pawn.set_actor_location_and_rotation(pos, face, False, True)
        pc.set_control_rotation(u.Rotator(yaw=face.yaw-28, pitch=-10))
        yield from wait(.8)
        roof = roof_mesh(car, header)
        record = REPORT[name] = {"intersections": []}
        for phase, end in (("enter", S.DRIVING), ("exit", S.ON_FOOT)):
            start = now()
            yield from tap(pc)
            rows = record[phase] = []
            shot_at = [1.38, 1.59] if shots and phase == "enter" else []
            while state() != end:
                elapsed = now() - start
                assert elapsed < 10, (name, phase, state())
                if not rows or elapsed - rows[-1][0] >= .024:
                    box = measure(template, body, car, roof, record["intersections"], (phase, round(elapsed, 3)))
                    lateral = box[2] if name == "CityBus" else -box[3]
                    outside = lateral > edge
                    under_header = not outside and (box[3] if name == "CityBus" else -box[2]) >= edge-7
                    limit = None if outside else header if under_header else ceiling
                    rows.append([round(elapsed, 4), *box, limit])
                    if shot_at and elapsed >= shot_at[0]:
                        file = OUT / f"{name}-{shot_at.pop(0)}.png"
                        u.SystemLibrary.execute_console_command(world, f'HighResShot 960x540 filename="{file.as_posix()}"', pc)
                yield
            assert len(rows) > 10, name
            yield from wait(.5)
            if phase == "enter":
                record["idle"] = measure(template, body, car, roof, record["intersections"], ("idle", 0))
        assert abs(record["idle"][2]) < 150 and abs(record["idle"][3]) < 150, (name, record["idle"])
        roof.reset()
        record["walking"] = state() == S.ON_FOOT and pawn.get_component_by_class(u.CharacterMoverComponent).is_on_ground()
        record["clearance_cm"] = round(min([ceiling-record["idle"][-1]] + [
            r[-1]-r[-2] for phase in ("enter", "exit") for r in record[phase] if r[-1] is not None]), 2)
        (OUT / "PIE.json").write_text(json.dumps(REPORT, indent=1))
    template.reset()


def run():
    assert EDITOR.get_editor_world().get_name() == "L_SDB_Integration" and not EDITOR.get_game_world()
    LEVEL.editor_request_begin_play()
    while not EDITOR.get_game_world():
        yield
    yield from wait(3)
    yield from test(EDITOR.get_game_world())
    assert all(r["walking"] and not r["intersections"] and r["clearance_cm"] >= 0 for r in REPORT.values()), "Check driver headroom results"


def tick(_):
    try:
        if time.monotonic() > deadline:
            raise TimeoutError("PIE timeout")
        next(seq)
        return
    except StopIteration:
        u.log("SDB_DRIVER_HEADROOM_PASSED")
    except Exception:
        u.log_error(traceback.format_exc())
    u.unregister_slate_post_tick_callback(handle)
    if LEVEL.is_in_play_in_editor():
        LEVEL.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


if __name__ == "__main__":
    u.EditorPythonScripting.set_keep_python_script_alive(True)
    deadline = time.monotonic() + 350
    seq = run()
    handle = u.register_slate_post_tick_callback(tick)

