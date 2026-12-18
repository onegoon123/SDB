"""Split the City Sample front doors and synchronize them with the SDB seat clips."""
import math
import runpy
from pathlib import Path

import unreal as u


SETUP = runpy.run_path(str(Path(__file__).with_name("Setup-Vehicle.py")))
VEHICLE = SETUP["VEHICLE"]
OUTPUT = SETUP["OUTPUT"] + "/Doors/"
ASSET = SETUP["ASSET"]
LIBRARY = u.BlueprintEditorLibrary
GRAPH = "UpdateFrontDoors"
SEATS = {
    "Driver": ("FDoor_L", "SDB_DriverDoorDegrees", u.Vector(89, -78, 80)),
    "Passenger": ("FDoor_R", "SDB_PassengerDoorDegrees", u.Vector(89, 78, 80)),
}
# These connected islands cover the panels, inner trim, mirrors, handles and glass of the front doors.
ISLANDS = {
    "SM_Frame": ("SM_vehCar_vehicle05_No_Wheel", 833, range(41, 80)),
    "SM_All_Trans": ("SM_All_Trans_vehCar_vehicle05", 53, (23, 52)),
}


def source_lod():
    return u.GeometryScriptMeshReadLOD(lod_type=u.GeometryScriptLODType.SOURCE_MODEL, lod_index=0)


def section_materials(source, component=None):
    # CopyMeshFromStaticMesh numbers triangles by LOD section, not by the asset's material slots.
    materials, indices, _, result = u.GeometryScript_AssetUtils.get_section_material_list_from_static_mesh(
        source, source_lod())
    if result != u.GeometryScriptOutcomePins.SUCCESS:
        raise RuntimeError(f"Could not read the sections on {source.get_path_name()}")
    if component and component.get_editor_property("static_mesh") == source:
        return [component.get_material(index) for index in indices]
    return list(materials)


def restore_mesh_materials(mesh, materials):
    slots = mesh.get_editor_property("static_materials")
    if len(slots) != len(materials):
        raise RuntimeError(f"Unexpected material slot count in {mesh.get_path_name()}")
    changes = [(index, material) for index, (slot, material) in enumerate(zip(slots, materials))
               if slot.get_editor_property("material_interface") != material]
    if changes:
        for index, material in changes:
            mesh.set_material(index, material)
        if any(mesh.get_material(index) != material for index, material in changes):
            raise RuntimeError(f"Could not update the material slots on {mesh.get_path_name()}")
        SETUP["save"](mesh)
    return bool(changes)


def mesh_asset(dynamic, name, materials, output=OUTPUT, material_action=None):
    path = output + name
    if ASSET.does_asset_exist(path):
        mesh = SETUP["required"](path)
        if material_action:
            _, compact = u.GeometryScript_Materials.compact_material_i_ds(dynamic, materials)
            if material_action == "verify":
                saved = [slot.get_editor_property("material_interface")
                         for slot in mesh.get_editor_property("static_materials")]
                if saved != list(compact):
                    raise RuntimeError(f"Incorrect section materials saved on {path}")
            elif restore_mesh_materials(mesh, compact):
                u.log(f"SDB_VEHICLE_MATERIAL_REPAIRED {mesh.get_path_name()}")
        return mesh
    if material_action:
        raise RuntimeError(f"Expected an existing project mesh at {path}")
    _, materials = u.GeometryScript_Materials.compact_material_i_ds(dynamic, materials)
    options = u.GeometryScriptCreateNewStaticMeshAssetOptions(enable_collision=False, enable_recompute_tangents=True)
    mesh, outcome = u.GeometryScript_NewAssetUtils.create_new_static_mesh_asset_from_mesh(dynamic, path, options)
    if not mesh or outcome != u.GeometryScriptOutcomePins.SUCCESS:
        raise RuntimeError(f"Could not create {path}")
    slots = mesh.get_editor_property("static_materials")
    if len(slots) != len(materials):
        raise RuntimeError(f"Unexpected material slot count in {path}")
    for index, material in enumerate(materials):
        mesh.set_material(index, material)
    SETUP["save"](mesh)
    return mesh


def split_mesh(component, source_name, name, frame, material_action=None):
    meshes = ["SM_SDBSedan" + name, "SM_SDBSedanDriverDoor" + ("" if frame else "Glass"),
              "SM_SDBSedanPassengerDoor" + ("" if frame else "Glass")]
    if not material_action and all(ASSET.does_asset_exist(OUTPUT + mesh) for mesh in meshes):
        return [SETUP["required"](OUTPUT + mesh) for mesh in meshes]
    asset_name, expected_count, door_indices = ISLANDS[source_name]
    source = SETUP["required"](SETUP["CITY_SEDAN"].rsplit("/", 1)[0] + "/Mesh/" + asset_name)
    material_list = section_materials(source, component)
    dynamic = u.new_object(u.DynamicMesh)
    _, outcome = u.GeometryScript_AssetUtils.copy_mesh_from_static_mesh(
        source, dynamic, u.GeometryScriptCopyMeshFromAssetOptions(), source_lod())
    if outcome != u.GeometryScriptOutcomePins.SUCCESS:
        raise RuntimeError(f"Could not read {source.get_path_name()}")
    _, islands = dynamic.split_mesh_by_components(None)
    if len(islands) != expected_count:
        raise RuntimeError(f"Source geometry changed for {source.get_name()}, verify the front door selection")
    body, driver, passenger = [u.new_object(u.DynamicMesh) for _ in meshes]
    for index, island in enumerate(islands):
        target = body
        if index in door_indices:
            box = island.get_mesh_bounding_box()
            if box.min.x < -26 or box.max.x > 94 or (box.min.y < 61 and box.max.y > -61):
                raise RuntimeError(f"Unexpected door island at {index} in {source.get_name()}")
            target = passenger if box.min.y > 0 else driver
        target.append_mesh(island, u.Transform(), True)
    if sum(part.get_triangle_count() for part in (body, driver, passenger)) != dynamic.get_triangle_count():
        raise RuntimeError(f"Triangle counts did not match for {source.get_name()}")
    driver.translate_mesh(SEATS["Driver"][2] * -1)
    passenger.translate_mesh(SEATS["Passenger"][2] * -1)
    return [mesh_asset(part, asset_name, material_list, material_action=material_action)
            for part, asset_name in zip((body, driver, passenger), meshes)]


def connect_door_meshes(blueprint, split=split_mesh, pivots=None):
    if pivots is None:
        pivots = {seat: settings[2] for seat, settings in SEATS.items()}
    subsystem = u.get_engine_subsystem(u.SubobjectDataSubsystem)
    data = u.SubobjectDataBlueprintFunctionLibrary
    handles = {}
    for handle in subsystem.k2_gather_subobject_data_for_blueprint(blueprint):
        item = data.get_data(handle)
        component = data.get_object_for_blueprint(item, blueprint)
        name = str(data.get_variable_name(item))
        if isinstance(component, u.SkeletalMeshComponent) and component.get_name() == "VehicleMesh":
            name = "VehicleMesh"
        handles[name] = handle

    def template(name):
        return data.get_object_for_blueprint(data.get_data(handles[name]), blueprint)

    def mesh_component(name, parent):
        if name not in handles:
            params = u.AddNewSubobjectParams(parent_handle=handles[parent], new_class=u.StaticMeshComponent.static_class(),
                                             blueprint_context=blueprint, skip_mark_blueprint_modified=True)
            handle, failure = subsystem.add_new_subobject(params)
            if str(failure) or not subsystem.rename_subobject(handle, u.Text(name)):
                raise RuntimeError(f"Could not create {name}: {failure}")
            handles[name] = handle
        return template(name)

    def assign(component, mesh):
        component.modify()
        component.set_editor_property("static_mesh", mesh)
        component.set_editor_property("override_materials", [])
        component.set_editor_property("mobility", u.ComponentMobility.MOVABLE)
        component.set_collision_profile_name("NoCollision")

    for source_name, suffix, frame in (("SM_Frame", "Body", True), ("SM_All_Trans", "Glass", False)):
        source = template(source_name)
        body, *doors = split(source, source_name, suffix, frame)
        assign(source, body)
        for seat, mesh in zip(SEATS, doors):
            door = seat + "FrontDoor"
            component = mesh_component(door if frame else door + "Glass", "VehicleMesh" if frame else door)
            assign(component, mesh)
            if frame:
                relative = u.Transform()
                relative.translation = source.get_editor_property("relative_location")
                relative.rotation = source.get_editor_property("relative_rotation").quaternion()
                relative.scale3d = source.get_editor_property("relative_scale3d")
                hinge = u.MathLibrary.transform_location(relative, pivots[seat])
                component.set_editor_property("relative_location", hinge)
                component.set_editor_property("relative_rotation", source.get_editor_property("relative_rotation"))
                component.set_editor_property("relative_scale3d", source.get_editor_property("relative_scale3d"))
            else:
                component.set_editor_property("relative_location", u.Vector())
                component.set_editor_property("relative_rotation", u.Rotator())
                component.set_editor_property("relative_scale3d", u.Vector(1, 1, 1))


def add_door_curves():
    animation = u.AnimationLibrary
    for seat, (bone, curve, _) in SEATS.items():
        for direction in ("GetIn", "GetOut"):
            name = f"AS_Car_{direction}_{seat}"
            source = SETUP["required"](SETUP["PACK"] + "/Animations/EntryExit/" + name + "_Sedan")
            target = SETUP["required"](SETUP["ANIMATIONS"] + "/SDB_" + name)
            duration = source.get_play_length()
            sample_count = round(duration * 60)
            closed = animation.get_bone_pose_for_time(source, bone, 0, False).rotation
            angles = []
            for sample in range(sample_count + 1):
                pose = animation.get_bone_pose_for_time(source, bone, duration * sample / sample_count, False).rotation
                dot = abs(closed.x * pose.x + closed.y * pose.y + closed.z * pose.z + closed.w * pose.w)
                angle = math.degrees(2 * math.acos(min(1, dot)))
                angles.append(0 if angle < 0.1 else angle)
            if max(angles) < 35 or max(angles[0], angles[-1]) > 0.5:
                raise RuntimeError(f"Invalid front door motion on {source.get_name()}")
            curve_type = u.RawCurveTrackTypes.RCT_FLOAT
            times = [target.get_play_length() * i / sample_count for i in range(sample_count + 1)]
            target.modify()
            if not animation.does_curve_exist(target, curve, curve_type):
                animation.add_curve(target, curve, curve_type)
            animation.add_float_curve_keys(target, curve, times, angles)
            SETUP["save"](target)


def wire_door_animation(blueprint, *, shared_entrance=False):
    graphs = {graph.get_name(): graph for graph in LIBRARY.list_graphs(blueprint)}
    events = u.BlueprintGraphEditor.get_graph_editor(graphs["EventGraph"])
    if any(node.get_node_title().replace(" ", "").startswith(GRAPH) for node in events.list_all_nodes()):
        return
    if GRAPH in graphs:
        graph = u.BlueprintGraphEditor.get_graph_editor(graphs[GRAPH])
        graph.remove_nodes([node for node in graph.list_all_nodes() if node.get_class().get_name() != "K2Node_FunctionEntry"])
        for seat in SEATS:
            graph.remove_local_variable(seat + "DoorAngle")
    else:
        graph = u.BlueprintGraphEditor.create_and_edit_function_graph(blueprint, GRAPH)

    def call(path):
        node = graph.add_call_function_node("/Script/Engine." + path)
        if not node:
            raise RuntimeError(f"Could not create node {path}")
        return node

    def link(source, destination):
        if not source.try_create_connection(destination):
            raise RuntimeError(f"Could not connect {source.get_pin_name()} to {destination.get_pin_name()}")

    def value(node, pin, default):
        if not node.find_input_pin(pin).set_pin_value(default):
            raise RuntimeError(f"Could not set {pin} to {default}")

    attached = call("Actor.GetAttachedActors")
    value(attached, "bRecursivelyIncludeAttachedActors", "false")
    loop = graph.add_macro_node("/Engine/EditorBlueprintResources/StandardMacros.StandardMacros:ForEachLoop")
    if not loop:
        raise RuntimeError("Could not resolve the For Each Loop macro")
    link(graph.find_graph_entry_pin(), loop.find_input_pin("Exec"))
    link(attached.find_output_pin("OutActors"), loop.find_input_pin("Array"))
    component = call("Actor.GetComponentByClass")
    value(component, "ComponentClass", "/Script/Engine.SkeletalMeshComponent")
    link(loop.find_output_pin("Array Element"), component.find_input_pin("self"))
    mesh = component.find_output_pin("ReturnValue")
    has_mesh = call("KismetSystemLibrary.IsValid")
    link(mesh, has_mesh.find_input_pin("Object"))
    branch = graph.add_branch_node()
    link(loop.find_output_pin("LoopBody"), branch.find_execute_pin())
    link(has_mesh.find_output_pin("ReturnValue"), branch.find_input_pin("Condition"))
    pose_end = branch.find_output_pin("then")
    rotation_end = loop.find_output_pin("Completed")
    angles = {}
    for seat, (_, curve, _) in SEATS.items():
        variable = seat + "DoorAngle"
        graph.add_local_variable(variable, LIBRARY.get_basic_type_by_name("real"), "0.0")
        current = graph.add_get_local_variable_node(variable).find_output_pin(variable)
        angle = call("SkeletalMeshComponent.GetCurveValue")
        link(mesh, angle.find_input_pin("self"))
        value(angle, "CurveName", curve)
        maximum = call("KismetMathLibrary.FMax")
        link(current, maximum.find_input_pin("A"))
        link(angle.find_output_pin("Value"), maximum.find_input_pin("B"))
        store = graph.add_set_local_variable_node(variable)
        link(pose_end, store.find_execute_pin())
        link(maximum.find_output_pin("ReturnValue"), store.find_input_pin(variable))
        pose_end = store.find_output_pin("then")
        angles[seat] = current

    if shared_entrance:
        widest = call("KismetMathLibrary.FMax")
        link(angles["Driver"], widest.find_input_pin("A"))
        link(angles["Passenger"], widest.find_input_pin("B"))
        angles = dict.fromkeys(SEATS, widest.find_output_pin("ReturnValue"))
    for seat, yaw in angles.items():
        if seat == "Passenger":
            negate = call("KismetMathLibrary.Multiply_DoubleDouble")
            link(yaw, negate.find_input_pin("A"))
            value(negate, "B", "-1")
            yaw = negate.find_output_pin("ReturnValue")
        rotation = call("KismetMathLibrary.MakeRotator")
        link(yaw, rotation.find_input_pin("Yaw"))
        setting = call("SceneComponent.K2_SetRelativeRotation")
        door = seat + "FrontDoor"
        link(graph.add_get_member_variable_node(door).find_output_pin(door), setting.find_input_pin("self"))
        link(rotation.find_output_pin("ReturnValue"), setting.find_input_pin("NewRotation"))
        link(rotation_end, setting.find_execute_pin())
        rotation_end = setting.find_output_pin("then")

    if not LIBRARY.compile_blueprint(blueprint):
        raise RuntimeError("Could not compile the front door animation function")
    tick = events.find_event_node("ReceiveTick")
    if not tick:
        raise RuntimeError("Could not find the sedan Tick event")
    entry = tick.find_output_pin("then")
    previous = entry.list_connected_pins()
    update = events.add_call_function_node(GRAPH)
    if previous and not entry.break_pin_links():
        raise RuntimeError("Could not insert the door animation into the sedan Tick event")
    link(entry, update.find_execute_pin())
    for pin in previous:
        link(update.find_output_pin("then"), pin)


def setup_doors():
    if u.get_editor_subsystem(u.UnrealEditorSubsystem).get_game_world():
        raise RuntimeError("Stop PIE before editing the front doors")
    blueprint = SETUP["required"](VEHICLE)
    connect_door_meshes(blueprint)
    if not LIBRARY.compile_blueprint(blueprint):
        raise RuntimeError("Could not compile the sedan door components")
    wire_door_animation(blueprint)
    if not LIBRARY.compile_blueprint(blueprint):
        raise RuntimeError("Could not compile the sedan door animation")
    add_door_curves()
    SETUP["save"](blueprint)
    u.log("SDB_VEHICLE_DOORS_SAVED")


if __name__ == "__main__":
    setup_doors()
