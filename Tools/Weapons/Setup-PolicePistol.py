"""Fit the downloaded Police Pistol to the existing SDB handgun slot."""
import os
import runpy
from pathlib import Path

import unreal as u


WEAPONS = "/Game/Weapons/Pistol"
OUTPUT = WEAPONS + "/Meshes"
NAME = "SK_SDB_PolicePistol"
ROOT_RIG = "/Game/Weapons/FPS_Weapon_Bundle/Weapons/Meshes/M9_Knife/SK_M9_Knife_X_Skeleton"
SOURCE = (Path(os.environ["ProgramData"]) / "Epic/EpicGamesLauncher/VaultCache/FabLibrary"
          / "Police_Pistol__Hand_Gun-ec024000/fbx/police_pistol.fbx")
FBX_FLAG = "Interchange.FeatureFlags.Import.FBX"
NATIVE_MUZZLE = u.Vector(22, 0, 3)
SOURCE_MUZZLE = u.Vector(9.7565, 0.036, 2.9992)
SOURCE_TRIGGER = u.Vector(-0.2, -0.02, -0.85)
TRIGGER_AT_GRIP = u.Vector(6.0, 0, 1.0)
TOOLS = u.AssetToolsHelpers.get_asset_tools()
ASSET = u.EditorAssetLibrary
HELPERS = runpy.run_path(str(Path(__file__).with_name("Setup-AR4.py")))
required, save = HELPERS["required"], HELPERS["save"]


def import_source(world):
    if not SOURCE.is_file():
        raise RuntimeError(f"The downloaded Police Pistol FBX was not found at {SOURCE}")
    options = u.FbxImportUI()
    for key, value in {"automated_import_should_detect_type": False, "import_mesh": True,
                       "import_as_skeletal": False, "mesh_type_to_import": u.FBXImportType.FBXIT_STATIC_MESH,
                       "import_textures": False, "import_materials": False}.items():
        options.set_editor_property(key, value)
    data = options.get_editor_property("static_mesh_import_data")
    data.set_editor_property("combine_meshes", True)
    data.set_editor_property("auto_generate_collision", False)
    task = u.AssetImportTask()
    for key, value in {"filename": str(SOURCE), "destination_path": "/Game/Development/PolicePistolImport",
                       "destination_name": "SM_PolicePistol_Import", "factory": u.FbxFactory(), "options": options,
                       "save": False, "automated": True, "replace_existing": True}.items():
        task.set_editor_property(key, value)
    prior = u.SystemLibrary.get_console_variable_bool_value(FBX_FLAG)
    try:
        u.SystemLibrary.execute_console_command(world, FBX_FLAG + " 0")
        TOOLS.import_asset_tasks([task])
    finally:
        u.SystemLibrary.execute_console_command(world, f"{FBX_FLAG} {int(prior)}")
    meshes = [asset for asset in task.get_objects() if isinstance(asset, u.StaticMesh)]
    if len(meshes) != 1:
        raise RuntimeError("The Police Pistol must import as one complete source mesh")
    return meshes[0]


def finish(name, color, metalness, roughness):
    path = WEAPONS + "/Materials/" + name
    edit = u.MaterialEditingLibrary
    usage = u.MaterialUsage.MATUSAGE_SKELETAL_MESH
    created = not ASSET.does_asset_exist(path)
    if created:
        material = TOOLS.create_asset(name, WEAPONS + "/Materials", u.Material, u.MaterialFactoryNew())
        if not material:
            raise RuntimeError(f"Could not create {name}")
        tint = edit.create_material_expression(material, u.MaterialExpressionConstant3Vector, -360, 0)
        tint.set_editor_property("constant", color)
        if not edit.connect_material_property(tint, "", u.MaterialProperty.MP_BASE_COLOR):
            raise RuntimeError(f"Could not set base color for {name}")
        for y, value, prop in ((150, metalness, u.MaterialProperty.MP_METALLIC),
                               (290, roughness, u.MaterialProperty.MP_ROUGHNESS)):
            node = edit.create_material_expression(material, u.MaterialExpressionConstant, -360, y)
            node.set_editor_property("r", value)
            if not edit.connect_material_property(node, "", prop):
                raise RuntimeError(f"Could not set {prop} for {name}")
    else:
        material = required(path)
    needs_usage = not edit.has_material_usage(material, usage)
    if needs_usage:
        edit.set_base_material_usage(material, usage, True)
    if created or needs_usage:
        edit.recompile_material(material)
        save(material)
    return material


def create_mesh(world, path, materials):
    source = import_source(world)
    lod = u.GeometryScriptMeshReadLOD(lod_type=u.GeometryScriptLODType.SOURCE_MODEL, lod_index=0)
    model, outcome = u.GeometryScript_AssetUtils.copy_mesh_from_static_mesh(
        source, u.new_object(u.DynamicMesh), u.GeometryScriptCopyMeshFromAssetOptions(), lod)
    if outcome != u.GeometryScriptOutcomePins.SUCCESS or not model.get_triangle_count():
        raise RuntimeError("Could not read the Police Pistol geometry")
    _, islands = model.split_mesh_by_components(None)
    bounds = model.get_mesh_bounding_box()
    if not 19.9 < bounds.max.x - bounds.min.x < 20.1 or abs(bounds.max.x - SOURCE_MUZZLE.x) > .03:
        raise RuntimeError("The source FBX no longer matches the measured front and grip positions")

    fitted = u.new_object(u.DynamicMesh)
    for part in islands:
        # Separate the upper assembly from the dark polymer body and magazine.
        if part.get_mesh_bounding_box().min.z > .98:
            u.GeometryScript_Materials.remap_material_i_ds(part, 0, 1)
        fitted.append_mesh(part, u.Transform(), True)
    if fitted.get_triangle_count() != model.get_triangle_count():
        raise RuntimeError("The fitted model lost source triangles")
    offset = NATIVE_MUZZLE - SOURCE_MUZZLE
    fitted.translate_mesh(offset)

    # Start with the bundle's one-bone rig, then author the handgun's own markers.
    skeleton = HELPERS["duplicate"](required(ROOT_RIG), OUTPUT + "/" + NAME + "_Skeleton")
    u.GeometryScript_BoneWeights.copy_bones_from_skeleton(skeleton, fitted)
    fitted.mesh_create_bone_weights()
    fitted.set_all_vertex_bone_weights([u.GeometryScriptBoneWeight(bone_index=0, weight=1)])
    options = u.GeometryScriptCreateNewSkeletalMeshAssetOptions(materials=materials, use_mesh_bone_proportions=True,
                                                               enable_recompute_tangents=True)
    mesh, outcome = u.GeometryScript_NewAssetUtils.create_new_skeletal_mesh_asset_from_mesh(fitted, skeleton, path, options)
    if not mesh or outcome != u.GeometryScriptOutcomePins.SUCCESS:
        raise RuntimeError("Could not create the fitted Police Pistol")

    component = u.new_object(u.SkeletalMeshComponent)
    component.set_skeletal_mesh_asset(mesh)
    if component.get_num_bones() != 1:
        raise RuntimeError("Expected the single-root rig for the unskinned pistol")
    root = component.get_bone_name(0)
    modifier = u.new_object(u.SkeletonModifier)
    if (not modifier.set_skeletal_mesh(mesh) or
            not modifier.set_bone_transform(root, u.Transform(), True) or
            not modifier.add_bone("b_gun_muzzleflash", root, u.Transform(location=NATIVE_MUZZLE)) or
            not modifier.add_bone("b_gun_trigger", root, u.Transform(location=SOURCE_TRIGGER + offset)) or
            not modifier.commit_skeleton_to_skeletal_mesh()):
        raise RuntimeError("Could not author the Police Pistol visual landmarks")
    u.AnimationLibrary.set_skeleton_preview_mesh(skeleton, mesh, True)
    return mesh


def setup():
    editor = u.get_editor_subsystem(u.UnrealEditorSubsystem)
    if editor.get_game_world():
        raise RuntimeError("Stop PIE before changing the pistol asset")
    path = OUTPUT + "/" + NAME
    materials = {"Polymer": finish("M_SDBPistolPolymer", u.LinearColor(.023, .026, .033, 1), .05, .57),
                 "Steel": finish("M_SDBPistolSteel", u.LinearColor(.058, .068, .086, 1), .73, .37)}
    mesh = required(path) if ASSET.does_asset_exist(path) else create_mesh(editor.get_editor_world(), path, materials)
    if (HELPERS["reference_bone_location"](mesh, "b_gun_muzzleflash") - NATIVE_MUZZLE).length() > .15:
        raise RuntimeError("The pistol model and gameplay muzzle do not line up")
    skeleton = mesh.get_editor_property("skeleton")
    if not skeleton or not skeleton.get_path_name().startswith(OUTPUT + "/"):
        raise RuntimeError("The pistol model needs its project skeleton")
    save(skeleton)
    save(mesh)
    definition = required(WEAPONS + "/DA_Pistol")
    HELPERS["mount_visual"](definition, mesh, "Pistol", TRIGGER_AT_GRIP)
    save(definition)
    u.log("SDB_POLICE_PISTOL_SETUP_PASSED")


if __name__ == "__main__":
    setup()
