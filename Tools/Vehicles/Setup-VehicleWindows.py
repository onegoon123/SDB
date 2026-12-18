"""Generate individual shootable panes from the existing City Sample vehicle meshes."""

import runpy
from pathlib import Path

import unreal as u


FLEET = runpy.run_path(str(Path(__file__).with_name("Setup-FleetDamage.py")))
SETUP = FLEET["SETUP"]
DAMAGE = FLEET["DAMAGE"]
VARIANTS = FLEET["VARIANTS"]
ASSETS = u.EditorAssetLibrary
MASK = SETUP["SHARED"] + "/Damage/M_SDBHiddenWindow"
SHARDS = "/Game/VFX/NiagaraExamples/FX_Weapons/Impacts/NS_Impact_Glass"
SOURCES = ("SM_All_Trans", "DriverFrontDoorGlass", "PassengerFrontDoorGlass")
OCCLUDERS = ("SM_Frame", "DriverFrontDoor", "PassengerFrontDoor")


def hidden_material():
    if ASSETS.does_asset_exist(MASK):
        return SETUP["required"](MASK)
    directory, name = MASK.rsplit("/", 1)
    material = u.AssetToolsHelpers.get_asset_tools().create_asset(name, directory, u.Material, u.MaterialFactoryNew())
    if not material:
        raise RuntimeError(f"Could not create {MASK}")
    material.set_editor_property("blend_mode", u.BlendMode.BLEND_MASKED)
    graph = u.MaterialEditingLibrary
    zero = graph.create_material_expression(material, u.MaterialExpressionConstant, -200, 0)
    if not graph.connect_material_property(zero, "", u.MaterialProperty.MP_OPACITY_MASK):
        raise RuntimeError("Could not connect the window opacity mask")
    graph.recompile_material(material)
    SETUP["save"](material)
    return material


def bounds(mesh):
    box = mesh.get_mesh_bounding_box()
    return tuple((getattr(box.min, axis), getattr(box.max, axis)) for axis in "xyz")


def overlaps_pane(first, second):
    """Merge coincident inner/outer surfaces while keeping adjacent panes distinct."""
    axes = sorted(zip(first, second), key=lambda pair: min(b - a for a, b in pair), reverse=True)
    for index, ((low, high), (other_low, other_high)) in enumerate(axes):
        overlap = min(high, other_high) - max(low, other_low)
        if overlap < (-0.7 if index == 2 else min(high - low, other_high - other_low) * 0.72):
            return False
    return True


def split_panes(asset):
    mesh = DAMAGE["read_mesh"](asset, use_section_materials=False)
    u.GeometryScript_MeshRepair.compact_mesh(mesh)
    materials = DAMAGE["mesh_materials"](asset)
    glazing = {index for index, material in enumerate(materials) if FLEET["is_window"](material)}
    trim = [face for face in range(mesh.get_triangle_count()) if mesh.get_triangle_material_id(face)[0] not in glazing]
    if trim:
        _, deleted = mesh.delete_triangles_from_mesh(
            u.GeometryScript_List.convert_array_to_index_list(trim, u.GeometryScriptIndexType.TRIANGLE))
        if deleted != len(trim):
            raise RuntimeError(f"Could not separate glass and trim on {asset.get_path_name()}")
    _, islands = mesh.split_mesh_by_components(None)
    groups = []
    for piece in sorted(islands, key=lambda part: part.get_triangle_count(), reverse=True):
        extent = bounds(piece)
        for group, envelope in groups:
            if overlaps_pane(extent, envelope):
                group.append_mesh(piece, u.Transform(), True)
                break
        else:
            groups.append((piece, extent))
    groups.sort(key=lambda pair: tuple((low + high) * sign for (low, high), sign in zip(pair[1], (-1, 1, 1))))
    panes = [part for part, _ in groups]
    if not panes or sum(part.get_triangle_count() for part in panes) != mesh.get_triangle_count():
        raise RuntimeError(f"Unable to preserve all glazing triangles on {asset.get_path_name()}")
    return panes, materials


def save_pane(path, mesh, materials):
    collision_mode = u.CollisionTraceFlag.CTF_USE_SIMPLE_AND_COMPLEX
    created = not ASSETS.does_asset_exist(path)
    if not created:
        asset = SETUP["required"](path)
    else:
        _, compact = u.GeometryScript_Materials.compact_material_i_ds(mesh, materials)
        options = u.GeometryScriptCreateNewStaticMeshAssetOptions(enable_collision=True, collision_mode=collision_mode)
        asset, result = u.GeometryScript_NewAssetUtils.create_new_static_mesh_asset_from_mesh(mesh, path, options)
        if not asset or result != u.GeometryScriptOutcomePins.SUCCESS:
            raise RuntimeError(f"Could not create {path}")
        for index, material in enumerate(compact):
            if material:
                asset.set_material(index, material)

    # Keep the triangles available for complex weapon traces and leave simple traces empty.
    setup = asset.get_editor_property("body_setup")
    needs_mode = setup.get_editor_property("collision_trace_flag") != collision_mode
    needs_two_sides = not setup.get_editor_property("double_sided_geometry")
    if needs_mode:
        setup.set_editor_property("collision_trace_flag", collision_mode)
    if needs_two_sides:
        setup.set_editor_property("double_sided_geometry", True)
    if created or needs_mode or needs_two_sides:
        SETUP["save"](asset)
    return asset


def occlusion_geometry(body):
    shell = DAMAGE["read_mesh"](body, use_section_materials=False)
    u.GeometryScript_Materials.clear_material_i_ds(shell, 0)
    # The hidden shell only tests shot occlusion. Keep the silhouette within half a centimetre.
    options = u.GeometryScriptSimplifyMeshOptions(method=u.GeometryScriptRemoveMeshSimplificationType.STANDARD_QEM)
    shell.apply_simplify_to_tolerance(0.5, options)
    return shell


def configure(config, geometry_only=False):
    kind = config["name"] if config else "Sedan"
    path = VARIANTS["variant_path"](config) if config else SETUP["VEHICLE"]
    blueprint = SETUP["required"](path)
    component, _ = FLEET["subobjects"](blueprint)
    directory = path.rsplit("/", 1)[0]
    fixed_glass = directory + "/Doors/SM_Glass" if config else DAMAGE["DOORS"]["OUTPUT"] + "SM_SDBSedanGlass"
    panes = []
    for label, parent in zip(("Fixed", "DriverDoor", "PassengerDoor"), SOURCES):
        source = SETUP["required"](fixed_glass) if parent == SOURCES[0] else component(parent).get_editor_property("static_mesh")
        parts, materials = split_panes(source)
        for index, part in enumerate(parts, 1):
            pane = save_pane(f"{directory}/Windows/SM_Window_{label}_{index:02}", part, materials)
            panes.append((parent, pane))
        u.log(f"SDB_WINDOW_PANES {kind} {label}: {len(parts)}")

    fixed_body = directory + "/Doors/SM_Body" if config else DAMAGE["DOORS"]["OUTPUT"] + "SM_SDBSedanBody"
    occluders = {}
    for label, parent in zip(("Fixed", "DriverDoor", "PassengerDoor"), OCCLUDERS):
        path = f"{directory}/Windows/SM_WindowOccluder_{label}"
        if ASSETS.does_asset_exist(path):
            occluders[parent] = SETUP["required"](path)
            continue
        body = SETUP["required"](fixed_body) if parent == "SM_Frame" else component(parent).get_editor_property("static_mesh")
        occluders[parent] = save_pane(path, occlusion_geometry(body), [None])

    if not geometry_only:
        damage = component("VehicleDamage")
        glass_components = (*SOURCES, "DamageFrontGlass")
        combined = [component(name).get_editor_property("static_mesh") for name in glass_components]
        for visual in damage.get_editor_property("visuals"):
            if str(visual.get_editor_property("mesh_component")) in glass_components:
                combined.extend(visual.get_editor_property(field) for field in ("dented_mesh", "crushed_mesh", "wreck_mesh"))
        combined_materials = {mat for mesh in combined if mesh for mat in DAMAGE["mesh_materials"](mesh)
                              if FLEET["is_window"](mat)}
        damage.set_editor_property("window_panes", [u.SDBVehicleWindowPane(parent_component=name, mesh=pane)
                                                   for name, pane in panes])
        damage.set_editor_property("window_occluders", occluders)
        damage.set_editor_property("combined_window_materials", combined_materials)
        damage.set_editor_property("hidden_window_material", hidden_material())
        damage.set_editor_property("window_break_effect", SETUP["required"](SHARDS))
        if not u.BlueprintEditorLibrary.compile_blueprint(blueprint):
            raise RuntimeError(f"Could not compile the window setup on {kind}")
        SETUP["save"](blueprint)
        u.log(f"SDB_VEHICLE_WINDOWS_SAVED {kind}: {len(panes)} panes")


def run(names=(), geometry_only=False):
    if u.get_editor_subsystem(u.UnrealEditorSubsystem).get_game_world():
        raise RuntimeError("Stop PIE before setting up vehicle windows")
    if any(package.get_name().startswith("/Game/Vehicles/")
           for package in u.EditorLoadingAndSavingUtils.get_dirty_content_packages()):
        raise RuntimeError("Save existing vehicle asset edits before setting up vehicle windows")
    for config in (None, *VARIANTS["VARIANTS"], *FLEET["DATA"]["FLEET"]):
        if not names or (config["name"] if config else "Sedan") in names:
            configure(config, geometry_only)


if __name__ == "__main__":
    run()
