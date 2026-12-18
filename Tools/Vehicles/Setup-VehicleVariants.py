"""Create the project sport sedan and pickup from the installed City Sample vehicles."""

import runpy
from pathlib import Path

import unreal as u


TOOLS_DIR = Path(__file__).resolve().parent
SETUP = runpy.run_path(str(TOOLS_DIR / "Setup-Vehicle.py"))
DOORS = runpy.run_path(str(TOOLS_DIR / "Setup-VehicleDoors.py"))
RIDER_TOOLS = runpy.run_path(str(TOOLS_DIR / "Setup-VehicleRiders.py"))
ASSETS = u.EditorAssetLibrary
LIBRARY = u.BlueprintEditorLibrary
ANIMATION = u.AnimationLibrary
V = u.Vector
ROOT = "/Game/Vehicles"

# Source-model connected islands for the front doors. The rear panels stay in the body.
VARIANTS = (
    {
        "name": "SportSedan", "label": "SDB Sport Sedan", "source": "vehicle03_Car",
        "mesh_family": "vehCar_vehicle03", "placement": (490, 630, 35),
        "mass": 1750, "torque": 360, "center": (26, 0, 19),
        "extent": (259, 101, 55), "guard_center": (-14, 0, 68),
        "seat_shift": (-7, 4, -12), "door": (-67, 153, 0), "hinge": (84, 85, 73),
        "frame": (642, tuple(range(529, 547)), tuple(range(511, 529))),
        "glass": (26, (24,), (25,)), "brake_meshes": True,
    },
    {
        "name": "Pickup", "label": "SDB Pickup", "source": "vehicle04_Truck",
        "mesh_family": "vehTruck_vehicle04", "placement": (490, -360, 40),
        "mass": 2250, "torque": 420, "center": (30, 0, 15),
        "extent": (266, 103, 67), "guard_center": (-22, 0, 85),
        "seat_shift": (17, 4, 19), "door": (-43, 156, 0), "hinge": (99, 84, 104),
        "frame": (808, tuple(range(126, 143)), tuple(range(143, 162))),
        "glass": (24, (14,), (13,)), "brake_meshes": False,
    },
)

CLIP_FIELDS = {
    "enter_animation": ("SDB_AS_Car_GetIn_Driver", "enter"),
    "drive_animation": ("SDB_AS_Driver_Idle", "idle"),
    "exit_animation": ("SDB_AS_Car_GetOut_Driver", "exit"),
    "passenger_enter_animation": ("SDB_AS_Car_GetIn_Passenger", "enter"),
    "passenger_idle_animation": ("SDB_AS_Passenger_Idle", "idle"),
    "passenger_exit_animation": ("SDB_AS_Car_GetOut_Passenger", "exit"),
    "jump_exit_animation": ("SDB_AS_Jump_from_the_Car", "jump"),
}

required = SETUP["required"]
save = SETUP["save"]


def variant_path(variant):
    return f"{ROOT}/{variant['name']}/BP_SDB{variant['name']}"


def variant_tag(variant):
    return "SDB.Drivable" + variant["name"]


def model_path(variant):
    kind = variant["source"]
    return f"/Game/Vehicles/CitySampleVehicles/{kind}/BP_{kind}"


def seat_weight(kind, alpha):
    if kind == "idle":
        return 1.0
    if kind == "enter":
        return RIDER_TOOLS["smoothstep"]((alpha - 0.49) / 0.26)
    if kind == "exit":
        return 1.0 - RIDER_TOOLS["smoothstep"]((alpha - 0.14) / 0.30)
    return 1.0 - RIDER_TOOLS["smoothstep"](alpha / 0.16)


def bus_seat_offset(field, kind, alpha):
    smooth = RIDER_TOOLS["smoothstep"]
    seated = step = 1.0
    if kind == "enter":
        seated = smooth((alpha - 0.58) / 0.34)
        step = smooth((alpha - 0.29) / 0.37)
    elif kind == "exit":
        seated = 1.0 - smooth((alpha - 0.05) / 0.34)
        step = 1.0 - smooth((alpha - 0.38) / 0.38)
    # In clip space, +Y points forward and +X points toward the driver's seat.
    if field.startswith("passenger_"):
        return V(30 * seated, -58 * seated, 30 * step)
    return V(176 * seated, 0, 72 * step)


def variant_clips(variant, directory):
    height = variant["seat_shift"][2]
    bus = variant.get("bus", False)
    clips = {}
    destination = directory + "/Animations"
    ASSETS.make_directory(destination)
    for field, (name, kind) in CLIP_FIELDS.items():
        if bus and kind == "jump":
            clips[field] = None
            continue
        if bus and field in ("enter_animation", "exit_animation"):
            # The bus driver uses the entrance on the right.
            name = name.replace("_Driver", "_Passenger")
        source = required(SETUP["seat_clip_folder"](field) + "/" + name)
        path = f"{destination}/{CLIP_FIELDS[field][0]}_{variant['name']}"
        clip = required(path) if ASSETS.does_asset_exist(path) else ASSETS.duplicate_asset(source.get_path_name(), path)
        if not clip:
            raise RuntimeError(f"Could not duplicate {name} for {variant['name']}")
        fit = "bus-right-front-v1" if bus else str(height)
        if ASSETS.get_metadata_tag(clip, "SDBSeatHeight") != fit:
            model = source.get_editor_property("data_model_interface")
            frames = model.get_number_of_keys()
            duration = source.get_play_length()
            poses = []
            for frame in range(frames):
                alpha = frame / (frames - 1)
                pose = ANIMATION.get_bone_pose_for_time(source, "root", duration * alpha, False)
                if bus:
                    pose.translation += bus_seat_offset(field, kind, alpha)
                else:
                    weight = seat_weight(kind, alpha)
                    if height > 80 and kind == "enter":
                        weight = RIDER_TOOLS["smoothstep"]((alpha - 0.29) / 0.45)
                    if height > 80 and kind == "exit":
                        weight = 1.0 - RIDER_TOOLS["smoothstep"]((alpha - 0.26) / 0.43)
                    pose.translation += V(0, 0, height * weight)
                poses.append(pose)
            clip.modify()
            controller = clip.get_editor_property("controller")
            controller.open_bracket("Fit seat height to vehicle", False)
            try:
                if not controller.set_bone_track_keys("root", [p.translation for p in poses],
                                                      [p.rotation for p in poses], [p.scale3d for p in poses], False):
                    raise RuntimeError(f"Could not fit {path}")
            finally:
                controller.close_bracket(False)
            ASSETS.set_metadata_tag(clip, "SDBSeatHeight", fit)
            save(clip)
        clips[field] = clip
    return clips


def split_variant_doors(variant, output, pivots, component, _source_name, _suffix, frame, material_action=None,
                        writer=None):
    names = ("SM_Body" if frame else "SM_Glass", "SM_DriverDoor" + ("" if frame else "Glass"),
             "SM_PassengerDoor" + ("" if frame else "Glass"))
    if not writer and not material_action and all(ASSETS.does_asset_exist(output + name) for name in names):
        return [required(output + name) for name in names]

    family = variant["mesh_family"]
    mesh_name = ("SM_" + family + "_No_Wheel" if frame else
                 variant.get("glass_mesh", "SM_All_Trans_" + family))
    source = required(model_path(variant).rsplit("/", 1)[0] + "/Mesh/" + mesh_name)
    materials = DOORS["section_materials"](source, component)

    dynamic = u.new_object(u.DynamicMesh)
    _, outcome = u.GeometryScript_AssetUtils.copy_mesh_from_static_mesh(
        source, dynamic, u.GeometryScriptCopyMeshFromAssetOptions(), DOORS["source_lod"]())
    if outcome != u.GeometryScriptOutcomePins.SUCCESS:
        raise RuntimeError(f"Could not read {source.get_path_name()}")
    _, islands = dynamic.split_mesh_by_components(None)
    expected, driver, passenger = variant["frame" if frame else "glass"]
    if len(islands) != expected:
        raise RuntimeError(f"Source topology changed for {mesh_name}")
    parts = [u.new_object(u.DynamicMesh) for _ in names]
    for index, island in enumerate(islands):
        if index in driver:
            box = island.get_mesh_bounding_box()
            if (box.min.y <= 0 if variant.get("bus") else box.max.y >= 0):
                raise RuntimeError(f"Invalid driver's door island {index} in {mesh_name}")
            part = parts[1]
        elif index in passenger:
            if island.get_mesh_bounding_box().min.y <= 0:
                raise RuntimeError(f"Invalid passenger's door island {index} in {mesh_name}")
            part = parts[2]
        else:
            part = parts[0]
        part.append_mesh(island, u.Transform(), True)
    if sum(part.get_triangle_count() for part in parts) != dynamic.get_triangle_count():
        raise RuntimeError(f"Door separation changed the triangle count of {mesh_name}")
    for part, seat, sign in zip(parts[1:], ("Driver", "Passenger"), (-1, 1)):
        pivot = pivots[seat]
        if frame and "panel_hinge" in variant:
            x, y, z = variant["panel_hinge"]
            pivot = V(x, sign * y, z)
        part.translate_mesh(pivot * -1)
    return [(writer or DOORS["mesh_asset"])(part, name, materials, output=output, material_action=material_action)
            for name, part in zip(names, parts)]


def align_panel_hinges(blueprint, variant):
    # Retain the local coordinates of the existing glass and its damaged variants.
    if "panel_hinge" not in variant:
        return
    sub = u.get_engine_subsystem(u.SubobjectDataSubsystem)
    lib = u.SubobjectDataBlueprintFunctionLibrary
    for handle in sub.k2_gather_subobject_data_for_blueprint(blueprint):
        item = lib.get_data(handle)
        name = str(lib.get_variable_name(item))
        for seat, sign in (("Driver", -1), ("Passenger", 1)):
            if name not in (seat + "FrontDoor", seat + "FrontDoorGlass"):
                continue
            old, hinge = (V(x, sign*y, z) for x, y, z in (variant["hinge"], variant["panel_hinge"]))
            component = lib.get_object_for_blueprint(item, blueprint)
            component.modify()
            component.set_editor_property("relative_location", old - hinge if name.endswith("Glass") else hinge)


def set_center_of_mass(movement, center):
    movement.set_editor_property("enable_center_of_mass_override", True)
    movement.set_editor_property("center_of_mass_override", V(*center))


def configure_variant(variant):
    path = variant_path(variant)
    directory, name = path.rsplit("/", 1)
    if ASSETS.does_asset_exist(path):
        blueprint = required(path)
        if LIBRARY.get_blueprint_parent_class(blueprint) != u.SDBDrivableVehicle.static_class():
            raise RuntimeError(f"Unexpected parent for {path}")
    else:
        ASSETS.make_directory(directory)
        factory = u.BlueprintFactory()
        factory.set_editor_property("parent_class", u.SDBDrivableVehicle.static_class())
        blueprint = SETUP["TOOLS"].create_asset(name, directory, u.Blueprint, factory)
        if not blueprint or not LIBRARY.compile_blueprint(blueprint):
            raise RuntimeError(f"Could not create {path}")

    vehicle = u.get_default_object(ASSETS.load_blueprint_class(path))
    vendor = u.get_default_object(ASSETS.load_blueprint_class(model_path(variant)))
    vendor_mesh = vendor.get_component_by_class(u.SkeletalMeshComponent)
    mesh = vehicle.get_component_by_class(u.SkeletalMeshComponent)
    mesh.modify()
    for field in ("skeletal_mesh_asset", "physics_asset_override", "anim_class"):
        mesh.set_editor_property(field, vendor_mesh.get_editor_property(field))
    mesh.set_simulate_physics(True)

    vehicle.modify()
    dx, dy, _ = variant["seat_shift"]
    door_x, door_y, door_z = variant["door"]
    for side, field in ((-1, "driver"), (1, "passenger")):
        origin = u.Transform()
        origin.translation = V(-32 + dx, side * (46 + dy), 0)
        door = V(door_x, side * door_y, door_z)
        if variant.get("bus"):
            origin.translation = V(475 if side < 0 else 432, 92, 0)
            door = V(door_x + (40 if side < 0 else -40), door_y, door_z)
        origin.rotation = u.Rotator(pitch=0, yaw=-90, roll=0).quaternion()
        vehicle.set_editor_property(f"{field}_animation_origin", origin)
        vehicle.set_editor_property(f"{field}_door", door)
    vehicle.set_editor_property("jump_exit_launch_offset", V(5 + dx, -door_y - 4, 102))
    vehicle.set_editor_property("max_walk_out_speed_kmh", 15.0)
    for field, clip in variant_clips(variant, directory).items():
        vehicle.set_editor_property(field, clip)

    movement = vehicle.get_component_by_class(u.ChaosWheeledVehicleMovementComponent)
    vendor_movement = vendor.get_component_by_class(u.ChaosWheeledVehicleMovementComponent)
    movement.modify()
    for field in ("wheel_setups", "differential_setup", "transmission_setup"):
        movement.set_editor_property(field, vendor_movement.get_editor_property(field))
    configure_wheels = runpy.run_path(str(TOOLS_DIR / "Setup-VehicleRoll.py"))["configure_wheels"]
    configure_wheels(variant["name"], movement, vendor_movement, directory)
    engine = vendor_movement.get_editor_property("engine_setup")
    engine.set_editor_property("max_torque", variant["torque"])
    engine.set_editor_property("engine_idle_rpm", 900.0)
    movement.set_editor_property("engine_setup", engine)
    steering = vendor_movement.get_editor_property("steering_setup")
    curve = steering.get_editor_property("steering_curve")
    curve.set_editor_property("external_curve", required(SETUP["SHARED"] + "/" + SETUP["STEERING_CURVE"]))
    steering.set_editor_property("steering_curve", curve)
    movement.set_editor_property("steering_setup", steering)
    movement.set_editor_property("mass", variant["mass"])
    set_center_of_mass(movement, variant["center"])
    movement.set_editor_property("inertia_tensor_scale", V(1.65, 1.25, 1.15))

    visible = SETUP["VISUAL_NAMES"]
    if not variant["brake_meshes"]:
        visible = tuple(part for part in visible if not part.startswith("SM_Brake_Pad_"))
    if variant.get("wheel_count") == 6:
        visible += ("SM_Wheel_Axel3_L", "SM_Wheel_Axel3_R")
    if camera := variant.get("camera"):
        chase = vehicle.get_component_by_class(u.SpringArmComponent)
        chase.modify()
        chase.set_editor_property("target_offset", V(0, 0, camera[0]))
        chase.set_editor_property("target_arm_length", float(camera[1]))
    SETUP["configure_vehicle_visuals"](blueprint, model_path(variant), visible)
    SETUP["configure_vehicle_collision"](blueprint, V(*variant["extent"]), V(*variant["guard_center"]))

    if variant.get("bus"):
        pivots = dict(zip(("Driver", "Passenger"), (V(*pivot) for pivot in variant["pivots"])))
    else:
        x, y, z = variant["hinge"]
        pivots = {"Driver": V(x, -y, z), "Passenger": V(x, y, z)}
    output = directory + "/Doors/"
    ASSETS.make_directory(output.rstrip("/"))
    DOORS["connect_door_meshes"](blueprint, lambda *args: split_variant_doors(variant, output, pivots, *args), pivots)
    align_panel_hinges(blueprint, variant)
    if not LIBRARY.compile_blueprint(blueprint):
        raise RuntimeError(f"Could not compile the door components for {path}")
    DOORS["wire_door_animation"](blueprint, shared_entrance=variant.get("bus", False))
    if not LIBRARY.compile_blueprint(blueprint):
        raise RuntimeError(f"Could not compile {path}")
    save(blueprint)
    return ASSETS.load_blueprint_class(path)


def place_variants(world, variants=VARIANTS):
    actors = u.get_editor_subsystem(u.EditorActorSubsystem)
    existing = u.GameplayStatics.get_all_actors_of_class(world, u.SDBDrivableVehicle)
    placed = False
    for variant in variants:
        cls = configure_variant(variant)
        tag = variant_tag(variant)
        matches = [actor for actor in existing if actor.actor_has_tag(tag)]
        if len(matches) > 1 or (matches and matches[0].get_class() != cls):
            raise RuntimeError(f"Unexpected actor with tag {tag}")
        if not matches:
            car = actors.spawn_actor_from_class(cls, V(*variant["placement"]), u.Rotator())
            if not car:
                raise RuntimeError(f"Could not place {tag}")
            car.set_actor_label(variant["label"])
            car.set_editor_property("tags", [u.Name(tag)])
            placed = True
    return placed


def setup_variants():
    editor = u.get_editor_subsystem(u.UnrealEditorSubsystem)
    level = u.get_editor_subsystem(u.LevelEditorSubsystem)
    if level.is_in_play_in_editor() or u.EditorLoadingAndSavingUtils.get_dirty_map_packages():
        raise RuntimeError("Run outside PIE with a saved map.")
    world = editor.get_editor_world()
    if not world or world.get_path_name().split(".", 1)[0] != SETUP["MAP"]:
        world = u.EditorLoadingAndSavingUtils.load_map(SETUP["MAP"])
        if not world:
            raise RuntimeError("Could not load the integration map.")
    if (place_variants(world) or u.EditorLoadingAndSavingUtils.get_dirty_map_packages()) and not level.save_current_level():
        raise RuntimeError("Could not save the integration map.")
    u.log("SDB_VEHICLE_VARIANTS_SAVED")


if __name__ == "__main__":
    setup_variants()
