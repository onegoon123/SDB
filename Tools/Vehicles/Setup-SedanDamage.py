"""Generate the sedan's damage meshes and install the native damage component."""
import math
import runpy
from pathlib import Path

import unreal as u


TOOLS = Path(__file__).resolve().parent
DOORS = runpy.run_path(str(TOOLS / "Setup-VehicleDoors.py"))
SETUP = DOORS["SETUP"]
ASSETS = SETUP["ASSET"]
SEDAN = SETUP["VEHICLE"]
SHARED = SETUP["SHARED"] + "/Damage"
OUTPUT = SETUP["OUTPUT"] + "/Damage"
SMOKE = "/Game/VFX/NiagaraExamples/FX_Smoke/NS_Smoke_Plume"
ENGINE_FIRE = "/Game/VFX/Realistic_Starter_VFX_Pack_Vol2/Particles/Fire/P_Fire_Small"
EXPLOSION = "/Game/VFX/NiagaraExamples/FX_Explosions/NS_Explosion"
WRECK_EMBERS = "/Game/VFX/NiagaraExamples/FX_Sparks/NS_Spark_Continuous"
WRECK_SMOKE = "/Game/VFX/NiagaraExamples/FX_Smoke/NS_Chimney_Smoke"
CRACKED_GLASS = "/Game/Vehicles/CitySampleVehicles/Material/MI/MI_Veh_Glass_Clear_Fractured"
SEDAN_GLASS = "/Game/Vehicles/CitySampleVehicles/vehicle05_Car/Material/MI_vehCar_vehicle05_"
DAMAGE_CLASS = "/Script/SDB.SDBVehicleDamageComponent"
WHEELS = tuple(name for name in SETUP["VISUAL_NAMES"] if name.startswith("SM_Wheel_"))


def explosion_effect():
    path = SHARED + "/NS_SDBVehicleExplosion"
    if not ASSETS.does_asset_exist(path) and not ASSETS.duplicate_asset(EXPLOSION, path):
        raise RuntimeError("Could not duplicate the Niagara explosion")
    effect = SETUP["required"](path)
    component_renderer = u.load_class(None, "/Script/Niagara.NiagaraComponentRendererProperties")
    shake_renderers = []
    for renderer in u.ObjectIterator(component_renderer):
        if not renderer.get_path_name().startswith(effect.get_path_name() + ":"):
            continue
        if isinstance(renderer.get_editor_property("TemplateComponent"), u.CameraShakeSourceComponent):
            shake_renderers.append(renderer)
    if not shake_renderers:
        raise RuntimeError("Could not find the explosion's built-in shake renderers")
    for renderer in shake_renderers:
        renderer.set_editor_property("bIsEnabled", False)
    SETUP["save"](effect)
    return effect


def read_mesh(asset, use_section_materials=True):
    mesh = u.new_object(u.DynamicMesh)
    lod = u.GeometryScriptMeshReadLOD(lod_type=u.GeometryScriptLODType.SOURCE_MODEL, lod_index=0)
    _, outcome = u.GeometryScript_AssetUtils.copy_mesh_from_static_mesh_v2(
        asset, mesh, u.GeometryScriptCopyMeshFromAssetOptions(), lod, use_section_materials)
    if outcome != u.GeometryScriptOutcomePins.SUCCESS:
        raise RuntimeError(f"Could not read {asset.get_path_name()}")
    return mesh


def mesh_materials(asset):
    return [slot.get_editor_property("material_interface") for slot in asset.get_editor_property("static_materials")]


def material_parent_name(material):
    if isinstance(material, u.MaterialInstanceConstant):
        material = material.get_editor_property("parent")
    return material.get_name().lower() if material else ""


def smooth(value):
    value = min(1.0, max(0.0, value))
    return value * value * (3.0 - 2.0 * value)


def dent(mesh, region, depth, wreck=False):
    u.GeometryScript_MeshRepair.compact_mesh(mesh)
    _, positions, gaps = mesh.get_all_vertex_positions(False)
    if gaps:
        raise RuntimeError("Dent generation needs compact vertex IDs")
    vertices = u.GeometryScript_List.convert_vector_list_to_array(positions)
    bounds = mesh.get_mesh_bounding_box()
    moved = 0
    for index, point in enumerate(vertices):
        if region in ("Front", "Rear"):
            direction = 1 if region == "Front" else -1
            weight = smooth((direction * point.x - 90.0) / 140.0)
            weight *= math.exp(-((point.y - 14.0) / 105.0) ** 2 - ((point.z - 69.0) / 66.0) ** 2)
            fold = 0.86 + 0.14 * math.cos(point.y / 14.0)
            shift = u.Vector(-direction * depth * weight * fold, 0, -depth * weight * 0.27)
            if wreck and region == "Front":
                # Buckle the hood upward while leaving the windshield and door seams in place.
                buckle = math.exp(-((point.x - 171.0) / 37.0) ** 2
                                  - ((point.y - 17.0) / 60.0) ** 2 - ((point.z - 99.0) / 27.0) ** 2)
                buckle *= smooth((point.x - 95.0) / 45.0)
                shift += u.Vector(0, 7.0 * buckle, 46.0 * buckle)
        else:
            direction = 1 if region == "DriverSide" else -1
            width = bounds.max.x - bounds.min.x
            along = (point.x - bounds.min.x) / width
            weight = math.sin(math.pi * along) ** 2
            weight *= math.exp(-((point.z + 9.0) / 43.0) ** 2)
            shift = u.Vector(0, direction * depth * weight, -depth * weight * 0.12)
        if abs(shift.x) + abs(shift.y) + abs(shift.z) > 0.03:
            vertices[index] = point + shift
            moved += 1
    if moved < 30:
        raise RuntimeError(f"Only {moved} vertices moved for {region}")
    mesh.set_all_mesh_vertex_positions(u.GeometryScript_List.convert_array_to_vector_list(vertices))
    mesh.recompute_normals(u.GeometryScriptCalculateNormalsOptions())
    u.log(f"SDB_SEDAN_DENT region={region} depth={depth} vertices={moved}")


def cut_half(mesh, region, minimum_triangles=500):
    frame = u.Transform()
    frame.rotation = u.MathLibrary.make_rot_from_z(u.Vector(1, 0, 0)).quaternion()
    options = u.GeometryScriptMeshPlaneCutOptions(fill_holes=False, fill_spans=False)
    # The default plane cut retains the negative side.
    options.set_editor_property("flip_cut_side", region == "Front")
    mesh.apply_mesh_plane_cut(frame, options)
    bounds = mesh.get_mesh_bounding_box()
    if ((region == "Front" and bounds.min.x < -0.1) or
            (region == "Rear" and bounds.max.x > 0.1) or mesh.get_triangle_count() < minimum_triangles):
        raise RuntimeError(f"Unexpected {region} body cut: {bounds}")


def generated_mesh(base, region, suffix, depth=0, material_overrides=None):
    name = f"SM_SDBSedan_{region}_{suffix}"
    path = OUTPUT + "/" + name
    if ASSETS.does_asset_exist(path):
        return SETUP["required"](path)
    mesh = read_mesh(base)
    if region in ("Front", "Rear"):
        cut_half(mesh, region)
    if depth:
        dent(mesh, region, depth, wreck=suffix.endswith("Wreck"))
    materials = DOORS["section_materials"](base)
    if material_overrides:
        materials = [material_overrides.get(material_parent_name(material), material) for material in materials]
    return DOORS["mesh_asset"](mesh, name, materials, OUTPUT + "/")


def cracked_mesh(base, region):
    name = f"SM_SDBSedan_{region}_CrackedGlass"
    path = OUTPUT + "/" + name
    if ASSETS.does_asset_exist(path):
        return SETUP["required"](path)
    slots = DOORS["section_materials"](base)
    cracked = SETUP["required"](CRACKED_GLASS)
    return DOORS["mesh_asset"](read_mesh(base), name, [cracked] * len(slots), OUTPUT + "/")


def wreck_door_glass(base, region):
    name = f"SM_SDBSedan_{region}_DoorGlassWreck"
    path = OUTPUT + "/" + name
    if ASSETS.does_asset_exist(path):
        return SETUP["required"](path)
    mesh = read_mesh(base)
    bounds = mesh.get_mesh_bounding_box()
    plane = u.Transform()
    plane.translation = u.Vector((bounds.min.x + bounds.max.x) * 0.5, 0,
                                 bounds.min.z + (bounds.max.z - bounds.min.z) * 0.28)
    slope = 0.19 if region == "Driver" else -0.25
    plane.rotation = u.MathLibrary.make_rot_from_z(u.Vector(slope, 0, 1)).quaternion()
    mesh.apply_mesh_plane_cut(plane, u.GeometryScriptMeshPlaneCutOptions(fill_holes=False, fill_spans=False))
    cracked = SETUP["required"](CRACKED_GLASS)
    return DOORS["mesh_asset"](mesh, name, [cracked] * len(DOORS["section_materials"](base)), OUTPUT + "/")


def save_wheel_mesh(path, mesh, materials, collision=False):
    _, materials = u.GeometryScript_Materials.compact_material_i_ds(mesh, materials)
    if ASSETS.does_asset_exist(path):
        asset = SETUP["required"](path)
        options = u.GeometryScriptCopyMeshToAssetOptions(
            replace_materials=True, new_materials=materials, enable_recompute_tangents=True)
        _, outcome = u.GeometryScript_AssetUtils.copy_mesh_to_static_mesh(
            mesh, asset, options, u.GeometryScriptMeshWriteLOD(lod_index=0))
    else:
        options = u.GeometryScriptCreateNewStaticMeshAssetOptions(
            enable_collision=collision, collision_mode=u.CollisionTraceFlag.CTF_USE_COMPLEX_AS_SIMPLE,
            enable_recompute_tangents=True)
        asset, outcome = u.GeometryScript_NewAssetUtils.create_new_static_mesh_asset_from_mesh(mesh, path, options)
        if asset and outcome == u.GeometryScriptOutcomePins.SUCCESS:
            for index, material in enumerate(materials):
                asset.set_material(index, material)
    if not asset or outcome != u.GeometryScriptOutcomePins.SUCCESS:
        raise RuntimeError(f"Could not save wheel geometry at {path}")
    SETUP["save"](asset)
    return asset


def read_sedan_wheel(source, name):
    materials = mesh_materials(source)
    tire_slot, = [slot for slot, material in enumerate(materials) if material_parent_name(material) == "m_veh_tire"]
    if name == "SM_Wheel_Rear_R":
        # The imported right-rear mesh swaps the rubber and rim section assignments.
        rim_slot, = [slot for slot, material in enumerate(materials) if material_parent_name(material) == "m_veh_rim"]
        materials[tire_slot], materials[rim_slot] = materials[rim_slot], materials[tire_slot]
        tire_slot = rim_slot
    return read_mesh(source, use_section_materials=False), materials, tire_slot


def burst_wheel_mesh(source, name, refresh=False, *, output=OUTPUT, vehicle="Sedan", read_wheel=read_sedan_wheel):
    asset_name = f"SM_SDB{vehicle}_{name.removeprefix('SM_')}_BurstWreck"
    path = output + "/" + asset_name
    if ASSETS.does_asset_exist(path) and not refresh:
        return SETUP["required"](path)

    mesh, materials, rubber_slot = read_wheel(source, name)
    u.GeometryScript_MeshRepair.compact_mesh(mesh)
    _, position_list, has_gaps = mesh.get_all_vertex_positions(False)
    if has_gaps:
        raise RuntimeError(f"Expected compact wheel vertices for {name}")
    positions = u.GeometryScript_List.convert_vector_list_to_array(position_list)
    rubber_faces = {}
    other_vertices = set()
    for face in range(mesh.get_triangle_count()):
        material_id, _ = mesh.get_triangle_material_id(face)
        triangle, _ = mesh.get_triangle_indices(face)
        vertices = (triangle.x, triangle.y, triangle.z)
        if material_id == rubber_slot:
            rubber_faces[face] = vertices
        else:
            other_vertices.update(vertices)
    rubber_vertices = {vertex for face in rubber_faces.values() for vertex in face}
    points = {vertex: (positions[vertex].x, positions[vertex].y, positions[vertex].z) for vertex in rubber_vertices}
    low = [min(point[axis] for point in points.values()) for axis in range(3)]
    high = [max(point[axis] for point in points.values()) for axis in range(3)]
    axle = min(range(3), key=lambda axis: high[axis] - low[axis])
    radial_x, radial_y = [axis for axis in range(3) if axis != axle]
    center = [(a + b) * 0.5 for a, b in zip(low, high)]
    offsets = {vertex: [coord - origin for coord, origin in zip(point, center)] for vertex, point in points.items()}
    radii = {vertex: math.hypot(point[radial_x], point[radial_y]) for vertex, point in offsets.items()}
    inner, outer = min(radii.values()), max(radii.values())
    if inner <= 0 or outer - inner < 2:
        raise RuntimeError(f"Could not identify the rubber sidewall on {name}")

    tear_angle = -0.95 if name.endswith("_L") else -1.85
    torn_triangles = []
    for face, vertices in rubber_faces.items():
        x = sum(offsets[vertex][radial_x] for vertex in vertices) / 3
        y = sum(offsets[vertex][radial_y] for vertex in vertices) / 3
        angle = math.atan2(y, x)
        if abs(angle - tear_angle) < 0.36 + 0.08 * math.sin(face) and math.hypot(x, y) > inner + (outer - inner) * 0.43:
            torn_triangles.append(face)
    if not torn_triangles:
        raise RuntimeError(f"Could not tear the tread on {name}")

    for vertex in rubber_vertices - other_vertices:
        point = offsets[vertex]
        radius = radii[vertex]
        angle = math.atan2(point[radial_y], point[radial_x])
        collapsed = 0.47 + 0.18 * math.sin(angle) + 0.04 * math.sin(7.0 * angle)
        scale = (inner + (radius - inner) * collapsed) / radius
        point[radial_x] *= scale
        point[radial_y] *= scale
        positions[vertex] = u.Vector(*(offset + origin for offset, origin in zip(point, center)))
    mesh.set_all_mesh_vertex_positions(u.GeometryScript_List.convert_array_to_vector_list(positions))
    deletion = u.GeometryScript_List.convert_array_to_index_list(torn_triangles, u.GeometryScriptIndexType.TRIANGLE)
    _, deleted = mesh.delete_triangles_from_mesh(deletion)
    if deleted != len(torn_triangles):
        raise RuntimeError(f"Could not cut all torn tread faces on {name}")
    mesh.recompute_normals(u.GeometryScriptCalculateNormalsOptions())
    return save_wheel_mesh(path, mesh, materials)


def tire_hit_mesh(source, name, refresh=False, *, output=OUTPUT, vehicle="Sedan", read_wheel=read_sedan_wheel):
    path = output + f"/SM_SDB{vehicle}_{name.removeprefix('SM_')}_TireHit"
    if ASSETS.does_asset_exist(path) and not refresh:
        return SETUP["required"](path)

    mesh, materials, rubber_slot = read_wheel(source, name)
    u.GeometryScript_MeshRepair.compact_mesh(mesh)
    other_faces = [face for face in range(mesh.get_triangle_count())
                   if mesh.get_triangle_material_id(face)[0] != rubber_slot]
    deletion = u.GeometryScript_List.convert_array_to_index_list(other_faces, u.GeometryScriptIndexType.TRIANGLE)
    _, deleted = mesh.delete_triangles_from_mesh(deletion)
    if deleted != len(other_faces) or mesh.get_triangle_count() == 0:
        raise RuntimeError(f"Could not isolate the tire surface on {name}")
    return save_wheel_mesh(path, mesh, materials, collision=True)


def burst_wheel_visuals(template, refresh=False):
    visuals = []
    for name in WHEELS:
        source = template(name).get_editor_property("static_mesh")
        visuals.append(u.SDBVehicleDamageVisual(
            mesh_component=name, wreck_mesh=burst_wheel_mesh(source, name, refresh),
            tire_hit_mesh=tire_hit_mesh(source, name, refresh)))
    return visuals


def build_scorched_paint_graph(material):
    edit = u.MaterialEditingLibrary
    dark = edit.create_material_expression(material, u.MaterialExpressionConstant3Vector, -410, -120)
    ash = edit.create_material_expression(material, u.MaterialExpressionConstant3Vector, -410, 30)
    noise = edit.create_material_expression(material, u.MaterialExpressionNoise, -495, 180)
    noise.set_editor_property("scale", 0.032)
    noise.set_editor_property("levels", 2)
    noise.set_editor_property("quality", 1)
    noise.set_editor_property("output_min", 0.0)
    noise.set_editor_property("output_max", 1.0)
    tint = edit.create_material_expression(material, u.MaterialExpressionLinearInterpolate, -170, 0)
    for source, pin in ((dark, "A"), (ash, "B"), (noise, "Alpha")):
        if not edit.connect_material_expressions(source, "", tint, pin):
            raise RuntimeError(f"Could not wire scorched paint input {pin}")
    if not edit.connect_material_property(tint, "", u.MaterialProperty.MP_BASE_COLOR):
        raise RuntimeError("Could not set scorched paint color")
    rough = edit.create_material_expression(material, u.MaterialExpressionConstant, -360, 135)
    rough.set_editor_property("r", 0.86)
    if not edit.connect_material_property(rough, "", u.MaterialProperty.MP_ROUGHNESS):
        raise RuntimeError("Could not set scorched paint roughness")


def scorched_material():
    name = "M_SDBSedan_ScorchedPaint"
    path = SHARED + "/" + name
    edit = u.MaterialEditingLibrary
    if ASSETS.does_asset_exist(path):
        material = SETUP["required"](path)
    else:
        material = u.AssetToolsHelpers.get_asset_tools().create_asset(name, SHARED, u.Material, u.MaterialFactoryNew())
    if not material:
        raise RuntimeError("Could not create scorched paint material")
    if edit.get_num_material_expressions(material) < 5:
        edit.delete_all_material_expressions(material)
        build_scorched_paint_graph(material)

    tint = edit.get_material_property_input_node(material, u.MaterialProperty.MP_BASE_COLOR)
    if not isinstance(tint, u.MaterialExpressionLinearInterpolate):
        raise RuntimeError("Could not find the scorched paint color blend")
    dark, ash, _ = edit.get_inputs_for_material_expression(material, tint)
    colors = ((dark, u.LinearColor(0.0025, 0.0023, 0.0022, 1)),
              (ash, u.LinearColor(0.028, 0.025, 0.023, 1)))
    if not all(isinstance(node, u.MaterialExpressionConstant3Vector) for node, _ in colors):
        raise RuntimeError("Could not find the two scorched paint colors")
    color_changed = any(node.get_editor_property("constant") != color for node, color in colors)
    nanite_usage = u.MaterialUsage.MATUSAGE_NANITE
    usage_changed = not edit.has_material_usage(material, nanite_usage)
    if color_changed:
        for node, color in colors:
            node.set_editor_property("constant", color)
    if usage_changed:
        edit.set_base_material_usage(material, nanite_usage)
    elif color_changed:
        edit.recompile_material(material)
    if color_changed or usage_changed:
        SETUP["save"](material)
    return material


def setup():
    if u.get_editor_subsystem(u.UnrealEditorSubsystem).get_game_world():
        raise RuntimeError("Stop PIE before editing the sedan")
    blueprint = SETUP["required"](SEDAN)
    component_class = u.load_class(None, DAMAGE_CLASS)
    if not component_class:
        raise RuntimeError("Build the SDB Editor target before installing sedan damage")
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

    def add_component(name, kind):
        if name not in handles:
            params = u.AddNewSubobjectParams(parent_handle=handles["VehicleMesh"], new_class=kind,
                                             blueprint_context=blueprint, skip_mark_blueprint_modified=True)
            handle, reason = subsystem.add_new_subobject(params)
            if str(reason) or not subsystem.rename_subobject(handle, u.Text(name)):
                raise RuntimeError(f"Could not create {name}: {reason}")
            handles[name] = handle
        return template(name)

    original_body = SETUP["required"](DOORS["OUTPUT"] + "SM_SDBSedanBody")
    original_glass = SETUP["required"](DOORS["OUTPUT"] + "SM_SDBSedanGlass")
    original_doors = {
        "DriverSide": SETUP["required"](DOORS["OUTPUT"] + "SM_SDBSedanDriverDoor"),
        "PassengerSide": SETUP["required"](DOORS["OUTPUT"] + "SM_SDBSedanPassengerDoor"),
    }
    front = generated_mesh(original_body, "Front", "Intact")
    rear = generated_mesh(original_body, "Rear", "Intact")
    profiles = [
        ("Front", "DamageFrontBody", original_body, 14, 34, 63),
        ("Rear", "SM_Frame", original_body, 13, 30, 46),
        ("DriverSide", "DriverFrontDoor", original_doors["DriverSide"], 8, 18, 27),
        ("PassengerSide", "PassengerFrontDoor", original_doors["PassengerSide"], 8, 18, 31),
    ]
    visuals = []
    regions = u.SDBVehicleDamageRegion
    for region, component_name, source, dented, crushed, wreck_depth in profiles:
        stage_one = generated_mesh(source, region, "Dented", dented)
        stage_two = generated_mesh(source, region, "Crushed", crushed)
        wreck = generated_mesh(source, region, "Wreck", wreck_depth)
        materials = [material_parent_name(material) for material in mesh_materials(wreck)]
        if "m_veh_carpaint" not in materials:
            raise RuntimeError(f"Could not locate the outer paint material in {region}")
        slots = [index for index, name in enumerate(materials) if name in ("m_veh_carpaint", "m_veh_light")]
        region_type = getattr(regions, {"DriverSide": "DRIVER_SIDE", "PassengerSide": "PASSENGER_SIDE"}.get(region, region.upper()))
        visuals.append(u.SDBVehicleDamageVisual(region=region_type, mesh_component=component_name,
                                               dented_mesh=stage_one, crushed_mesh=stage_two, wreck_mesh=wreck,
                                               scorch_material_slots=slots))

    for region, name in ((regions.DRIVER_SIDE, "Driver"), (regions.PASSENGER_SIDE, "Passenger")):
        source = SETUP["required"](DOORS["OUTPUT"] + f"SM_SDBSedan{name}DoorGlass")
        visuals.append(u.SDBVehicleDamageVisual(
            region=region, mesh_component=name + "FrontDoorGlass", crushed_mesh=cracked_mesh(source, name),
            wreck_mesh=wreck_door_glass(source, name)))

    def split_render_component(original, added, front_mesh, rear_mesh):
        rear_component = template(original)
        front_component = add_component(added, u.StaticMeshComponent.static_class())
        for name in ("relative_location", "relative_rotation", "relative_scale3d"):
            front_component.set_editor_property(name, rear_component.get_editor_property(name))
        for component, mesh in ((rear_component, rear_mesh), (front_component, front_mesh)):
            component.set_editor_property("static_mesh", mesh)
            component.set_editor_property("mobility", u.ComponentMobility.MOVABLE)
            component.set_collision_profile_name("NoCollision")

    # Light covers share the body deformation so they stay attached to the damaged shell.
    shattered_glass = {
        "m_veh_windshield": SETUP["required"](SEDAN_GLASS + "0_Fractured"),
        "m_veh_window": SETUP["required"](SEDAN_GLASS + "2_Fractured"),
    }
    for region, name, dented, crushed, wreck_depth in (
            ("Front", "DamageFrontGlass", 14, 34, 63), ("Rear", "SM_All_Trans", 13, 30, 46)):
        wreck = generated_mesh(original_glass, region, "GlassWreck", wreck_depth, shattered_glass)
        lamp_slots = [index for index, material in enumerate(mesh_materials(wreck))
                      if material_parent_name(material).startswith("m_veh_glass")]
        visuals.append(u.SDBVehicleDamageVisual(
            region=getattr(regions, region.upper()), mesh_component=name,
            dented_mesh=generated_mesh(original_glass, region, "GlassDented", dented),
            crushed_mesh=generated_mesh(original_glass, region, "GlassCrushed", crushed), wreck_mesh=wreck,
            scorch_material_slots=lamp_slots))
    split_render_component("SM_Frame", "DamageFrontBody", front, rear)
    split_render_component("SM_All_Trans", "DamageFrontGlass",
                           generated_mesh(original_glass, "Front", "GlassIntact"),
                           generated_mesh(original_glass, "Rear", "GlassIntact"))

    damage = add_component("VehicleDamage", component_class)
    damage.set_editor_property("visuals", visuals + burst_wheel_visuals(template))
    damage.set_editor_property("warning_effect", SETUP["required"](SMOKE))
    damage.set_editor_property("engine_flame_effect", SETUP["required"](ENGINE_FIRE))
    damage.set_editor_property("explosion_effect", explosion_effect())
    damage.set_editor_property("explosion_visual_scale", 1.35)
    damage.set_editor_property("wreck_ember_effect", SETUP["required"](WRECK_EMBERS))
    damage.set_editor_property("wreck_smoke_effect", SETUP["required"](WRECK_SMOKE))
    damage.set_editor_property("blast_damage", 145.0)
    damage.set_editor_property("blast_radius", 850.0)
    damage.set_editor_property("vehicle_chain_radius", 780.0)
    damage.set_editor_property("vehicle_blast_damage", 215.0)
    damage.set_editor_property("effect_offset", u.Vector(165, 0, 122))
    damage.set_editor_property("scorched_paint", scorched_material())
    if not u.BlueprintEditorLibrary.compile_blueprint(blueprint):
        raise RuntimeError("Could not compile the sedan damage integration")
    SETUP["save"](blueprint)
    u.log("SDB_SEDAN_DAMAGE_SAVED")


if __name__ == "__main__":
    setup()
