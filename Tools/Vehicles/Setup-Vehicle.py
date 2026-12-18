"""Import the seat clips onto the GASP skeleton and wire the integration sedan."""
import runpy
import sys
from pathlib import Path

import unreal

SHARED = "/Game/Vehicles/Shared"
OUTPUT = "/Game/Vehicles/Sedan"
ANIMATIONS = OUTPUT + "/Animations"
ASSET = unreal.EditorAssetLibrary
TOOLS = unreal.AssetToolsHelpers.get_asset_tools()
PACK = "/Game/Vehicles/CarInteractAnimVol1"
SOURCE = PACK + "/Demo/Characters/Mannequins"
TARGET = "/Game/Characters/UEFN_Mannequin"
CLIPS = {
    "enter_animation": "EntryExit/AS_Car_GetIn_Driver",
    "exit_animation": "EntryExit/AS_Car_GetOut_Driver",
    "drive_animation": "Driving/Idle/AS_Driver_Idle",
    "passenger_enter_animation": "EntryExit/AS_Car_GetIn_Passenger",
    "passenger_exit_animation": "EntryExit/AS_Car_GetOut_Passenger",
    "passenger_idle_animation": "Driving/Idle/AS_Passenger_Idle",
}


def required(path):
    asset = unreal.load_asset(path)
    if not asset:
        raise RuntimeError(f"Required asset not found: {path}")
    return asset


def save(asset):
    if not ASSET.save_loaded_asset(asset, False):
        raise RuntimeError(f"Could not save {asset.get_path_name()}")


def seat_clip_folder(field):
    if field.startswith(("jack_", "pistol_")) or field in ("jump_exit_animation", "passenger_to_driver"):
        return SHARED + "/Animations"
    return ANIMATIONS


def seat_clips(clips=CLIPS):
    target_mesh = required(TARGET + "/Meshes/SKM_UEFN_Mannequin")
    if "jump_exit_animation" in clips and len(clips) > 1:
        return {**seat_clips({k: v for k, v in clips.items() if k != "jump_exit_animation"}),
                **seat_clips({"jump_exit_animation": clips["jump_exit_animation"]})}
    folder = seat_clip_folder(next(iter(clips)))
    paths = {field: folder + "/SDB_" + clip.split("/")[-1] for field, clip in clips.items()}
    missing = [clips[field] for field, path in paths.items() if not ASSET.does_asset_exist(path)]
    if missing:
        source_mesh = required(SOURCE + "/Meshes/SKM_Manny")
        retarget_path = SHARED + "/RTG_CarInteract_to_GASP"
        if ASSET.does_asset_exist(retarget_path):
            retarget = required(retarget_path)
        else:
            retarget = TOOLS.create_asset("RTG_CarInteract_to_GASP", SHARED,
                                          unreal.IKRetargeter, unreal.IKRetargetFactory())
            controller = unreal.IKRetargeterController.get_controller(retarget)
            source = unreal.RetargetSourceOrTarget.SOURCE
            target = unreal.RetargetSourceOrTarget.TARGET
            controller.set_ik_rig(source, required(SOURCE + "/Rigs/IK_Mannequin"))
            controller.set_ik_rig(target, required(TARGET + "/Rigs/IK_UEFN_Mannequin"))
            controller.set_preview_mesh(source, source_mesh)
            controller.set_preview_mesh(target, target_mesh)
            controller.remove_all_ops()
            controller.add_default_ops()
            controller.assign_ik_rig_to_all_ops(source, required(SOURCE + "/Rigs/IK_Mannequin"))
            controller.assign_ik_rig_to_all_ops(target, required(TARGET + "/Rigs/IK_UEFN_Mannequin"))
            controller.auto_map_chains(unreal.AutoMapChainType.FUZZY, True)
            save(retarget)
        inputs = unreal.IKRetargetBatchOperationInputs()
        for key, value in {
            "assets_to_retarget": [ASSET.find_asset_data(PACK + "/Animations/" + clip) for clip in missing],
            "source_mesh": source_mesh,
            "target_mesh": target_mesh,
            "ik_retarget_asset": retarget,
            "prefix": "SDB_",
            "target_path": folder,
            "use_source_path": False,
            "include_referenced_assets": False,
            "overwrite_existing_files": False,
        }.items():
            inputs.set_editor_property(key, value)
        if not unreal.IKRetargetBatchOperation.run_batch_retarget(inputs):
            raise RuntimeError("Seat retarget produced no animation assets.")
    result = {field: required(path) for field, path in paths.items()}
    for sequence in result.values():
        if sequence.get_editor_property("skeleton") != target_mesh.get_editor_property("skeleton"):
            raise RuntimeError(f"Seat animation skeleton mismatch: {sequence.get_path_name()}")
        changed = sequence.get_name().removeprefix("SDB_") in {clip.split("/")[-1] for clip in missing}
        for setting in ("enable_root_motion", "force_root_lock"):
            if sequence.get_editor_property(setting):
                sequence.set_editor_property(setting, False)
                changed = True
        if changed:
            save(sequence)
    return result
VEHICLE = OUTPUT + "/BP_SDBSedan"
PEDESTRIAN = "/Game/Characters/Player/BP_SDBPlayerCharacter"
CITY_SEDAN = "/Game/Vehicles/CitySampleVehicles/vehicle05_Car/BP_vehicle05_Car"
MAP = "/Game/Maps/L_SDB_Integration"
TAG = "SDB.DrivableSedan"
VISUAL_NAMES = (
    "SM_Frame", "SM_All_Trans", "SM_Brake_Pad_L", "SM_Brake_Pad_R",
    "SM_Wheel_Front_L", "SM_Wheel_Front_R", "SM_Wheel_Rear_L", "SM_Wheel_Rear_R",
)
PAWN_COLLIDER = "PedestrianCollision"
STEERING_CURVE = "CF_SDBSedanSteeringBySpeed"
SEDAN_CENTER_CM = (32, 0, 17)
SEDAN_MASS_KG = 1650.0
SEDAN_BRAKE_TORQUE_NM = 1250.0
SEDAN_WHEEL_ASSETS = ("CVW_SDBSedanFront", "CVW_SDBSedanRear")
# Chaos samples in mph. Preserve parking lock and reduce large lateral loads at speed.
STEERING_KEYS = ((0, 1.0), (10, 0.90), (15, 0.735), (20, 0.56), (26, 0.45),
                 (32, 0.365), (37.5, 0.315), (45, 0.255), (50, 0.22),
                 (56, 0.197), (62, 0.175), (68, 0.157), (80, 0.13), (120, 0.10))


def get_steering_curve():
    path = SHARED + "/" + STEERING_CURVE
    if ASSET.does_asset_exist(path):
        curve = required(path)
        if all(abs(curve.get_float_value(speed) - angle) < 0.001 for speed, angle in STEERING_KEYS):
            return curve

    staging = Path(unreal.Paths.project_dir()).resolve().parent / ".setup"
    staging.mkdir(parents=True, exist_ok=True)
    csv = staging / (STEERING_CURVE + ".csv")
    csv.write_text("".join(f"{speed},{angle}\n" for speed, angle in STEERING_KEYS), encoding="utf-8")
    factory = unreal.CSVImportFactory()
    settings = factory.get_editor_property("automated_import_settings")
    settings.set_editor_property("import_type", unreal.CSVImportType.ECSV_CURVE_FLOAT)
    factory.set_editor_property("automated_import_settings", settings)
    task = unreal.AssetImportTask()
    for name, value in {
        "filename": str(csv), "destination_path": SHARED, "destination_name": STEERING_CURVE,
        "factory": factory, "automated": True, "replace_existing": True, "save": True,
    }.items():
        task.set_editor_property(name, value)
    TOOLS.import_asset_tasks([task])
    curve = required(path)
    if not isinstance(curve, unreal.CurveFloat) or any(
            abs(curve.get_float_value(speed) - angle) >= 0.001 for speed, angle in STEERING_KEYS):
        raise RuntimeError("The sedan's speed-dependent steering curve did not import correctly.")
    return curve


def configure_vehicle_stability(blueprint):
    """Stop character sweeps from shoving the chassis and tune the sedan's handling."""
    configure_vehicle_collision(blueprint, unreal.Vector(213, 91, 60), unreal.Vector(0, 0, 72))
    configure_vehicle_handling(blueprint)


def configure_vehicle_collision(blueprint, extent, location):
    subsystem = unreal.get_engine_subsystem(unreal.SubobjectDataSubsystem)
    data_lib = unreal.SubobjectDataBlueprintFunctionLibrary
    mesh_handle = guard_handle = None
    has_hull = False
    for handle in subsystem.k2_gather_subobject_data_for_blueprint(blueprint):
        data = data_lib.get_data(handle)
        component = data_lib.get_object_for_blueprint(data, blueprint)
        if isinstance(component, unreal.SkeletalMeshComponent) and component.get_name() == "VehicleMesh":
            mesh_handle = handle
        if str(data_lib.get_variable_name(data)) == PAWN_COLLIDER:
            guard_handle = handle
        if str(data_lib.get_variable_name(data)) == "WalkingHull":
            has_hull = True
    if mesh_handle is None:
        raise RuntimeError("Could not find the Chaos chassis.")
    if guard_handle is None:
        params = unreal.AddNewSubobjectParams(parent_handle=mesh_handle, new_class=unreal.BoxComponent.static_class(),
                                               blueprint_context=blueprint, skip_mark_blueprint_modified=True)
        guard_handle, failure = subsystem.add_new_subobject(params)
        if str(failure) or not subsystem.rename_subobject(guard_handle, unreal.Text(PAWN_COLLIDER)):
            raise RuntimeError(f"Could not add pedestrian collision: {failure}")
    guard = data_lib.get_object_for_blueprint(data_lib.get_data(guard_handle), blueprint)
    guard.modify()
    guard.set_box_extent(extent)
    guard.set_editor_property("relative_location", location)
    guard.set_editor_property("mobility", unreal.ComponentMobility.MOVABLE)
    guard.set_collision_object_type(unreal.CollisionChannel.ECC_VEHICLE)
    guard.set_collision_enabled(unreal.CollisionEnabled.NO_COLLISION if has_hull else unreal.CollisionEnabled.QUERY_ONLY)
    guard.set_collision_response_to_all_channels(unreal.CollisionResponseType.ECR_IGNORE)
    if not has_hull:
        guard.set_collision_response_to_channel(unreal.CollisionChannel.ECC_PAWN, unreal.CollisionResponseType.ECR_BLOCK)
    guard.set_editor_property("generate_overlap_events", False)
    guard.set_editor_property("can_ever_affect_navigation", False)

    vehicle_class = ASSET.load_blueprint_class(blueprint.get_path_name().split(".", 1)[0])
    defaults = unreal.get_default_object(vehicle_class)
    chassis = defaults.get_component_by_class(unreal.SkeletalMeshComponent)
    chassis.modify()
    chassis.set_collision_response_to_channel(unreal.CollisionChannel.ECC_PAWN, unreal.CollisionResponseType.ECR_IGNORE)
    chassis.set_angular_damping(0.6)


def configure_walking_collision():
    editor = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
    dirty = unreal.EditorLoadingAndSavingUtils.get_dirty_content_packages()
    if editor.get_game_world() or any(package.get_name() == PEDESTRIAN for package in dirty):
        raise RuntimeError("Stop PIE and save pending character edits before changing vehicle contact.")
    blueprint = required(PEDESTRIAN)
    subsystem = unreal.get_engine_subsystem(unreal.SubobjectDataSubsystem)
    library = unreal.SubobjectDataBlueprintFunctionLibrary
    handles = subsystem.k2_gather_subobject_data_for_blueprint(blueprint)
    for handle in handles:
        data = library.get_data(handle)
        if str(library.get_variable_name(data)) == "SkeletalMesh":
            mesh = library.get_object_for_blueprint(data, blueprint)
            if isinstance(mesh, unreal.SkeletalMeshComponent) and mesh.get_path_name().split(".", 1)[0] == PEDESTRIAN:
                break
    else:
        raise RuntimeError("Could not override the mesh on the project pedestrian Blueprint.")

    channel = unreal.CollisionChannel.ECC_VEHICLE
    ignore = unreal.CollisionResponseType.ECR_IGNORE
    if mesh.get_collision_response_to_channel(channel) != ignore:
        blueprint.modify()
        mesh.modify()
        # The capsule blocks the car's query guard. The animated mesh must not push its physics body.
        mesh.set_collision_response_to_channel(channel, ignore)
        if not unreal.BlueprintEditorLibrary.compile_blueprint(blueprint):
            raise RuntimeError("Could not compile the project pedestrian Blueprint.")
        save(blueprint)
    unreal.log("SDB_WALKING_VEHICLE_COLLISION_SAVED")


def configure_sedan_wheels(movement):
    city = unreal.get_default_object(ASSET.load_blueprint_class(CITY_SEDAN))
    vendor_movement = city.get_component_by_class(unreal.ChaosWheeledVehicleMovementComponent)
    configure = runpy.run_path(str(Path(__file__).with_name("Setup-VehicleRoll.py")))["configure_wheels"]
    configure("Sedan", movement, vendor_movement, OUTPUT, sedan_brake=SEDAN_BRAKE_TORQUE_NM)


def configure_vehicle_handling(blueprint, *, steering_only=False):
    steering_curve = get_steering_curve()
    defaults = unreal.get_default_object(ASSET.load_blueprint_class(VEHICLE))
    movement = defaults.get_component_by_class(unreal.ChaosWheeledVehicleMovementComponent)
    movement.modify()
    if not steering_only:
        movement.set_editor_property("mass", SEDAN_MASS_KG)
        movement.set_editor_property("enable_center_of_mass_override", True)
        movement.set_editor_property("center_of_mass_override", unreal.Vector(*SEDAN_CENTER_CM))
        movement.set_editor_property("inertia_tensor_scale", unreal.Vector(1.65, 1.25, 1.15))
        engine = movement.get_editor_property("engine_setup")
        engine.set_editor_property("max_torque", 250.0)
        engine.set_editor_property("engine_idle_rpm", 900.0)
        engine.set_editor_property("engine_brake_effect", 0.07)
        movement.set_editor_property("engine_setup", engine)
        configure_sedan_wheels(movement)
    setup = movement.get_editor_property("steering_setup")
    speed_curve = setup.get_editor_property("steering_curve")
    speed_curve.set_editor_property("external_curve", steering_curve)
    setup.set_editor_property("steering_curve", speed_curve)
    movement.set_editor_property("steering_setup", setup)
    rate = movement.get_editor_property("steering_input_rate")
    rate.set_editor_property("rise_rate", 4.0)
    rate.set_editor_property("fall_rate", 5.0)
    movement.set_editor_property("steering_input_rate", rate)
    if not unreal.BlueprintEditorLibrary.compile_blueprint(blueprint):
        raise RuntimeError("Could not compile the sedan's handling settings.")


def set_wheel_attachment_rules(attach):
    # Attach first, then apply the authored offset in the new bone space.
    for name in ("LocationRule", "RotationRule", "ScaleRule"):
        if not attach.find_input_pin(name).set_pin_value("SnapToTarget"):
            raise RuntimeError(f"Could not set the wheel attachment rule {name}.")


def reference_bone_transform(mesh, bone):
    transform = unreal.Transform()
    while str(bone) != "None":
        index = mesh.get_bone_index(bone)
        if index < 0:
            raise RuntimeError(f"Missing vehicle reference bone {bone}.")
        transform = unreal.MathLibrary.compose_transforms(transform, mesh.get_ref_pose_transform(index))
        bone = mesh.get_parent_bone(bone)
    return transform


def configure_vehicle_visuals(blueprint, source_path=CITY_SEDAN, visual_names=VISUAL_NAMES):
    """Copy the City Sample render components onto the existing Chaos vehicle."""
    subsystem = unreal.get_engine_subsystem(unreal.SubobjectDataSubsystem)
    data_lib = unreal.SubobjectDataBlueprintFunctionLibrary
    handles = {}
    root_handle = None
    for handle in subsystem.k2_gather_subobject_data_for_blueprint(blueprint):
        data = data_lib.get_data(handle)
        handles[str(data_lib.get_variable_name(data))] = handle
        obj = data_lib.get_object_for_blueprint(data, blueprint)
        if isinstance(obj, unreal.SkeletalMeshComponent) and obj.get_name() == "VehicleMesh":
            root_handle = handle
    if root_handle is None:
        raise RuntimeError("Could not find the native vehicle mesh component.")

    graph_name = "AttachWheelVisuals"
    library = unreal.BlueprintEditorLibrary
    graphs = {graph.get_name(): graph for graph in library.list_graphs(blueprint)}
    event_graph = unreal.BlueprintGraphEditor.get_graph_editor(graphs["EventGraph"])
    event_connected = any(node.get_node_title().replace(" ", "").startswith(graph_name)
                          for node in event_graph.list_all_nodes())
    attach_graph = unreal.BlueprintGraphEditor.get_graph_editor(graphs[graph_name]) if graph_name in graphs else None
    mounted_parts = sum(str(pin.get_pin_name()) == "NewTransform" and bool(pin.list_connected_pins())
                        for node in attach_graph.list_all_nodes() for pin in node.list_input_pins()) if attach_graph else 0
    movable_parts = sum(name.startswith(("SM_Wheel_", "SM_Brake_Pad_")) for name in visual_names)
    if all(name in handles for name in visual_names) and event_connected and mounted_parts == movable_parts:
        return

    # Read the imported component transforms, materials and bone attachments from the assembled vendor actor.
    vendor_blueprint = required(source_path)
    templates = {}
    for handle in subsystem.k2_gather_subobject_data_for_blueprint(vendor_blueprint):
        template = data_lib.get_object_for_blueprint(data_lib.get_data(handle), vendor_blueprint)
        if isinstance(template, unreal.StaticMeshComponent):
            templates[template.get_name().removesuffix("_GEN_VARIABLE")] = template
    actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
    vendor = actors.spawn_actor_from_class(ASSET.load_blueprint_class(source_path),
                                           unreal.Vector(0, 0, -5000), unreal.Rotator(), True)
    if not vendor:
        raise RuntimeError(f"Could not inspect the City Sample components: {source_path}")
    try:
        source = {obj.get_name(): obj for obj in vendor.get_components_by_class(unreal.StaticMeshComponent)}
        vendor_mesh = vendor.get_component_by_class(unreal.SkeletalMeshComponent)
        sockets = {}
        for name in visual_names:
            sample = templates[name]
            sockets[name] = str(source[name].get_attach_socket_name())
            if name.startswith(("SM_Wheel_", "SM_Brake_Pad_")) and sockets[name] == "None":
                raise RuntimeError(f"Missing a wheel bone for the City Sample component {name}.")
            handle = handles.get(name)
            if handle is None:
                params = unreal.AddNewSubobjectParams(parent_handle=root_handle,
                                                        new_class=unreal.StaticMeshComponent.static_class(),
                                                        blueprint_context=blueprint,
                                                        skip_mark_blueprint_modified=True)
                handle, failure = subsystem.add_new_subobject(params)
                if str(failure):
                    raise RuntimeError(f"Could not add {name}: {failure}")
                if not subsystem.rename_subobject(handle, unreal.Text(name)):
                    raise RuntimeError(f"Could not name the visual component {name}.")
            data = data_lib.get_data(handle)
            visual = data_lib.get_object_for_blueprint(data, blueprint)
            visual.modify()
            for field in ("static_mesh", "override_materials"):
                visual.set_editor_property(field, sample.get_editor_property(field))
            location = sample.get_editor_property("relative_location")
            rotation = sample.get_editor_property("relative_rotation")
            scale = sample.get_editor_property("relative_scale3d")
            if sockets[name] != "None":
                reference = reference_bone_transform(vendor_mesh, sockets[name])
                authored = unreal.Transform()
                authored.translation = location
                authored.rotation = rotation.quaternion()
                authored.scale3d = scale
                wheel_offset = unreal.MathLibrary.make_relative_transform(authored, reference)
                sockets[name] = (sockets[name], wheel_offset)
            visual.set_editor_property("relative_location", location)
            visual.set_editor_property("relative_rotation", rotation)
            visual.set_editor_property("relative_scale3d", scale)
            visual.set_editor_property("mobility", unreal.ComponentMobility.MOVABLE)
            visual.set_collision_profile_name("NoCollision")
    finally:
        actors.destroy_actor(vendor)

    if not library.compile_blueprint(blueprint):
        raise RuntimeError("Could not register the vehicle visual components.")
    # The render meshes are authored around the car origin. Keep that layout in edit
    # mode and convert their offsets to bone space when the Chaos vehicle starts.
    if attach_graph:
        attach_graph.remove_nodes([node for node in attach_graph.list_all_nodes()
                                   if node.get_class().get_name() != "K2Node_FunctionEntry"])
    else:
        attach_graph = unreal.BlueprintGraphEditor.create_and_edit_function_graph(blueprint, graph_name)
    parent = attach_graph.add_call_function_node("/Script/Engine.Actor.K2_GetRootComponent").find_output_pin("ReturnValue")
    previous = attach_graph.find_graph_entry_pin()
    for name, mounting in sockets.items():
        if mounting == "None":
            continue
        socket, offset = mounting
        component = attach_graph.add_get_member_variable_node(name).find_output_pin(name)
        attach = attach_graph.add_call_function_node("/Script/Engine.SceneComponent.K2_AttachToComponent")
        pose = attach_graph.add_call_function_node("/Script/Engine.SceneComponent.K2_SetRelativeTransform")
        transform = attach_graph.add_call_function_node("/Script/Engine.KismetMathLibrary.MakeTransform")
        location = offset.translation
        rotation = offset.rotation.rotator()
        scale = offset.scale3d
        set_wheel_attachment_rules(attach)
        if not (attach.find_input_pin("SocketName").set_pin_value(socket) and
                attach.find_input_pin("bWeldSimulatedBodies").set_pin_value("false") and
                transform.find_input_pin("Location").set_pin_value(f"{location.x},{location.y},{location.z}") and
                transform.find_input_pin("Rotation").set_pin_value(f"{rotation.pitch},{rotation.yaw},{rotation.roll}") and
                transform.find_input_pin("Scale").set_pin_value(f"{scale.x},{scale.y},{scale.z}") and
                transform.find_output_pin("ReturnValue").try_create_connection(pose.find_input_pin("NewTransform")) and
                component.try_create_connection(attach.find_input_pin("self")) and
                component.try_create_connection(pose.find_input_pin("self")) and
                parent.try_create_connection(attach.find_input_pin("Parent")) and
                previous.try_create_connection(attach.find_execute_pin()) and
                attach.find_output_pin("then").try_create_connection(pose.find_execute_pin())):
            raise RuntimeError(f"Could not attach {name} to {socket}.")
        previous = pose.find_output_pin("then")

    construction = unreal.BlueprintGraphEditor.get_graph_editor(graphs["UserConstructionScript"])
    for old_call in construction.list_all_nodes():
        if not old_call.get_node_title().replace(" ", "").startswith(graph_name):
            continue
        sources = old_call.find_execute_pin().list_connected_pins()
        targets = old_call.find_output_pin("then").list_connected_pins()
        construction.remove_nodes([old_call])
        for source in sources:
            for target in targets:
                if not source.try_create_connection(target):
                    raise RuntimeError("Could not preserve the existing construction script.")

    if event_connected:
        if not library.compile_blueprint(blueprint):
            raise RuntimeError("Could not compile the vehicle visual attachments.")
        return
    begin_play = event_graph.find_event_node("ReceiveBeginPlay")
    if not begin_play:
        raise RuntimeError("Could not find the sedan's BeginPlay event.")
    entry = begin_play.find_output_pin("then")
    following = entry.list_connected_pins()
    call = event_graph.add_call_function_node(graph_name)
    if not call:
        raise RuntimeError("Could not resolve the local vehicle visual setup function.")
    if following and not entry.break_pin_links():
        raise RuntimeError("Could not insert the visual setup after BeginPlay.")
    if not entry.try_create_connection(call.find_execute_pin()):
        raise RuntimeError("Could not call the vehicle visual setup.")
    for pin in following:
        if not call.find_output_pin("then").try_create_connection(pin):
            raise RuntimeError("Could not restore the existing BeginPlay connection.")
    if not library.compile_blueprint(blueprint):
        raise RuntimeError("Could not compile the vehicle visual attachments.")


def setup_vehicle():
    configure_walking_collision()
    clips = seat_clips()
    if ASSET.does_asset_exist(VEHICLE):
        blueprint = required(VEHICLE)
    else:
        factory = unreal.BlueprintFactory()
        factory.set_editor_property("parent_class", unreal.SDBDrivableVehicle.static_class())
        blueprint = TOOLS.create_asset("BP_SDBSedan", OUTPUT, unreal.Blueprint, factory)
    if not blueprint or not unreal.BlueprintEditorLibrary.compile_blueprint(blueprint):
        raise RuntimeError("Could not compile the SDB sedan Blueprint.")

    defaults = unreal.get_default_object(ASSET.load_blueprint_class(VEHICLE))
    city = unreal.get_default_object(ASSET.load_blueprint_class(CITY_SEDAN))
    defaults.modify()
    defaults.set_editor_property("max_walk_out_speed_kmh", 15.0)
    for field, clip in clips.items():
        defaults.set_editor_property(field, clip)

    city_mesh = city.get_component_by_class(unreal.SkeletalMeshComponent)
    mesh = defaults.get_component_by_class(unreal.SkeletalMeshComponent)
    mesh.modify()
    mesh.set_editor_property("skeletal_mesh_asset", city_mesh.get_editor_property("skeletal_mesh_asset"))
    mesh.set_editor_property("anim_class", city_mesh.get_editor_property("anim_class"))
    if physics_asset := city_mesh.get_editor_property("physics_asset_override"):
        mesh.set_editor_property("physics_asset_override", physics_asset)
    mesh.set_simulate_physics(True)

    city_movement = city.get_component_by_class(unreal.ChaosWheeledVehicleMovementComponent)
    movement = defaults.get_component_by_class(unreal.ChaosWheeledVehicleMovementComponent)
    movement.modify()
    for field in ("wheel_setups", "engine_setup", "differential_setup", "transmission_setup", "steering_setup"):
        movement.set_editor_property(field, city_movement.get_editor_property(field))
    configure_vehicle_visuals(blueprint)
    configure_vehicle_stability(blueprint)
    save(blueprint)

    level = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
    editor = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
    if editor.get_game_world() or unreal.EditorLoadingAndSavingUtils.get_dirty_map_packages():
        raise RuntimeError("Stop PIE and save pending level edits before placing the sedan.")
    world = editor.get_editor_world()
    if not world or world.get_path_name().split(".", 1)[0] != MAP:
        if not level.load_level(MAP):
            raise RuntimeError(f"Could not load {MAP}.")
        world = editor.get_editor_world()
    existing = [car for car in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.SDBDrivableVehicle)
                if car.actor_has_tag(TAG)]
    if len(existing) > 1:
        raise RuntimeError(f"Multiple integration vehicles are tagged {TAG}.")
    changed = not existing
    if not existing:
        location = unreal.Vector(490, 150, 35)
        rotation = unreal.Rotator(0, 0, 0)
        actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
        sedan = actors.spawn_actor_from_class(ASSET.load_blueprint_class(VEHICLE), location, rotation)
        if not sedan:
            raise RuntimeError("Could not place the integration sedan.")
        sedan.set_actor_label("SDB Drivable Sedan")
        sedan.set_editor_property("tags", [unreal.Name(TAG)])
    else:
        sedan = existing[0]
    for field, clip in clips.items():
        if sedan.get_editor_property(field) != clip:
            sedan.modify()
            sedan.set_editor_property(field, clip)
            changed = True
    if changed and not level.save_current_level():
        raise RuntimeError("Could not save the integration map.")
    unreal.log("SDB_VEHICLE_SETUP_PASSED")


if __name__ == "__main__":
    steering_only = "--steering-only" in sys.argv
    if "--walking-collision-only" in sys.argv:
        configure_walking_collision()
    elif steering_only or "--handling-only" in sys.argv:
        level = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
        targets = {VEHICLE, SHARED + "/" + STEERING_CURVE}
        if not steering_only:
            targets.update(OUTPUT + "/" + name for name in SEDAN_WHEEL_ASSETS)
        dirty = unreal.EditorLoadingAndSavingUtils.get_dirty_content_packages()
        if level.is_in_play_in_editor() or any(package.get_name() in targets for package in dirty):
            raise RuntimeError("Stop PIE and save pending sedan handling assets first.")
        sedan_blueprint = required(VEHICLE)
        configure_vehicle_handling(sedan_blueprint, steering_only=steering_only)
        save(sedan_blueprint)
        unreal.log("SDB_VEHICLE_HANDLING_SETUP_PASSED")
    else:
        setup_vehicle()
