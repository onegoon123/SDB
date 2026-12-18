"""Assemble the Fab Model 12 for the existing SDB long-gun animation set."""

from pathlib import Path
import runpy
import unreal as u


PACK = "/Game/Weapons/Fab/Model_12_Pump_Action_Shotgun_Free_Standard"
SOURCE = PACK + "/model_12_pump_action_shotgun_free_standard"
OUTPUT = "/Game/Weapons/Shotgun/Meshes"
MODEL = OUTPUT + "/SK_SDB_Model12"
CASING = OUTPUT + "/SM_SDB_Model12SpentShell"
DEFINITION = "/Game/Weapons/Shotgun/DA_Shotgun"
ROOT_RIG = "/Game/Weapons/FPS_Weapon_Bundle/Weapons/Meshes/M9_Knife/SK_M9_Knife_X_Skeleton"
MUZZLE = u.Vector(80, 0, 3)
# Measured in the imported GLB mesh frame. Its barrel runs toward -Y and its top faces -Z.
SOURCE_MUZZLE = u.Vector(0, -95.2378, -9.16185)
SOURCE_PORT = u.Vector(-2.2, -10.5, -8.35)
FIT_ROTATION = u.Rotator(roll=180, yaw=-90)
FIT_SCALE = u.Vector(.78, .78, .78)
PUMP_REST_OFFSET = u.Vector(0, 15.5, 0)

ASSETS = u.EditorAssetLibrary
HELPERS = runpy.run_path(str(Path(__file__).with_name("Setup-AR4.py")))
required, save = HELPERS["required"], HELPERS["save"]


def read_mesh(asset, copy):
    lod = u.GeometryScriptMeshReadLOD(lod_type=u.GeometryScriptLODType.SOURCE_MODEL, lod_index=0)
    mesh, result = copy(asset, u.new_object(u.DynamicMesh), u.GeometryScriptCopyMeshFromAssetOptions(), lod)
    if result != u.GeometryScriptOutcomePins.SUCCESS or not mesh.get_triangle_count():
        raise RuntimeError(f"Could not read Model 12 geometry from {asset.get_path_name()}")
    return mesh


def separate_demo_parts(asset, rigged):
    """Isolate the pump and one spent shell, and remove the extra demo shells."""
    component = u.new_object(u.SkeletalMeshComponent)
    component.set_skeletal_mesh_asset(asset)
    groups = {}
    for index in range(component.get_num_bones()):
        ancestor = component.get_bone_name(index)
        while str(ancestor) != "None":
            label = str(ancestor).lower()
            if label == "corncob_03":
                groups[index] = "pump"
            elif label.startswith(("shell", "sheell")) and not label.startswith("shelling"):
                groups[index] = "spent" if label == "shellshot1_013" else "demo"
            ancestor = component.get_parent_bone(ancestor)

    bone_by_vertex = {}
    triangles_by_part = {"demo": [], "spent": [], "pump": []}
    for index in range(rigged.get_triangle_count()):
        triangle, valid = rigged.get_triangle_indices(index)
        if not valid:
            raise RuntimeError("The Model 12 source triangles must be contiguous")
        vertices = (triangle.x, triangle.y, triangle.z)
        for vertex in vertices:
            if vertex not in bone_by_vertex:
                _, weight, found = rigged.get_largest_vertex_bone_weight(vertex)
                bone_by_vertex[vertex] = weight.bone_index if found else -1
        parts = {groups.get(bone_by_vertex[vertex]) for vertex in vertices}
        if len(parts) == 1:
            part = parts.pop()
            if part is not None:
                triangles_by_part[part].append(index)

    if any(len(indices) < 40 for indices in triangles_by_part.values()):
        raise RuntimeError("Could not locate the separate pump and demo shells in the Model 12 import")
    triangles = u.GeometryScriptMeshSelectionType.TRIANGLES
    isolated = {}
    for part in ("spent", "pump"):
        indices = triangles_by_part[part]
        _, selection = rigged.convert_index_array_to_mesh_selection(indices, triangles)
        mesh = u.new_object(u.DynamicMesh)
        rigged.copy_mesh_selection_to_mesh(mesh, selection)
        if mesh.get_triangle_count() != len(indices):
            raise RuntimeError(f"Could not isolate the Model 12 {part} geometry")
        u.GeometryScript_BoneWeights.discard_bones_from_mesh(mesh)
        isolated[part] = mesh
    removed = triangles_by_part["demo"] + triangles_by_part["spent"] + triangles_by_part["pump"]
    _, selection = rigged.convert_index_array_to_mesh_selection(removed, triangles)
    _, deleted = rigged.delete_selected_triangles_from_mesh(selection)
    if deleted != len(removed):
        raise RuntimeError("Could not remove the Model 12 demo parts")
    return isolated["spent"], isolated["pump"]


def create_meshes():
    tools = u.GeometryScript_AssetUtils
    body_source = required(SOURCE + "/StaticMeshes/strapclipF_8k_Shotgun_Mat_0")
    rigged_source = required(SOURCE + "/SkeletalMeshes/trigger_8k_Shotgun_Mat_0")
    body = read_mesh(body_source, tools.copy_mesh_from_static_mesh)
    moving_parts = read_mesh(rigged_source, tools.copy_mesh_from_skeletal_mesh)
    casing, pump = separate_demo_parts(rigged_source, moving_parts)
    u.GeometryScript_BoneWeights.discard_bones_from_mesh(moving_parts)
    body.append_mesh(moving_parts, u.Transform(), True)
    # Bring the front grip to the support hand's reach in the existing rifle stance.
    pump.translate_mesh(PUMP_REST_OFFSET)
    body.append_mesh(pump, u.Transform(), True)

    transform = u.Transform(rotation=FIT_ROTATION, scale=FIT_SCALE)
    transform.translation = MUZZLE - u.MathLibrary.transform_location(transform, SOURCE_MUZZLE)
    body.transform_mesh(transform)
    trigger = HELPERS["reference_bone_location"](rigged_source, "trigger")
    markers = {
        "b_gun_trigger": u.Transform(location=u.MathLibrary.transform_location(transform, trigger)),
        "SDB_Muzzle": u.Transform(location=MUZZLE),
        "SDB_Ejection": u.Transform(location=u.MathLibrary.transform_location(transform, SOURCE_PORT),
                                   rotation=u.Rotator(yaw=90)),
    }

    material = required(SOURCE + "/Materials/8k_Shotgun_Mat")
    model = required(MODEL) if ASSETS.does_asset_exist(MODEL) else None
    created = not model
    skeleton = (model.get_editor_property("skeleton") if model else
                HELPERS["duplicate"](required(ROOT_RIG), MODEL + "_Skeleton"))
    u.GeometryScript_BoneWeights.copy_bones_from_skeleton(skeleton, body)
    body.mesh_create_bone_weights()
    body.set_all_vertex_bone_weights([u.GeometryScriptBoneWeight(bone_index=0, weight=1)])
    if model:
        options = u.GeometryScriptCopyMeshToAssetOptions(enable_recompute_tangents=True)
        _, result = tools.copy_mesh_to_skeletal_mesh(body, model, options, u.GeometryScriptMeshWriteLOD(lod_index=0))
        if result != u.GeometryScriptOutcomePins.SUCCESS:
            raise RuntimeError("Could not update the assembled Model 12 mesh")
    else:
        options = u.GeometryScriptCreateNewSkeletalMeshAssetOptions(
            materials={"Model12": material}, use_mesh_bone_proportions=True, enable_recompute_tangents=True)
        model, result = u.GeometryScript_NewAssetUtils.create_new_skeletal_mesh_asset_from_mesh(
            body, skeleton, MODEL, options)
        if not model or result != u.GeometryScriptOutcomePins.SUCCESS:
            raise RuntimeError("Could not assemble the Model 12")

    if created:
        component = u.new_object(u.SkeletalMeshComponent)
        component.set_skeletal_mesh_asset(model)
        root = component.get_bone_name(0)
        modifier = u.new_object(u.SkeletonModifier)
        if not modifier.set_skeletal_mesh(model) or not modifier.set_bone_transform(root, u.Transform(), True):
            raise RuntimeError("Could not align the Model 12 weapon root")
        for bone, marker in markers.items():
            if not modifier.add_bone(bone, root, marker):
                raise RuntimeError(f"Could not author Model 12 marker {bone}")
        if not modifier.commit_skeleton_to_skeletal_mesh():
            raise RuntimeError("Could not save Model 12 mount points")
        u.AnimationLibrary.set_skeleton_preview_mesh(skeleton, model, True)
        save(skeleton)
    save(model)

    if not ASSETS.does_asset_exist(CASING):
        bounds = casing.get_mesh_bounding_box()
        casing.translate_mesh(-(bounds.min + bounds.max) * .5)
        casing.transform_mesh(u.Transform(rotation=FIT_ROTATION, scale=FIT_SCALE))
        options = u.GeometryScriptCreateNewStaticMeshAssetOptions(enable_collision=False, enable_recompute_tangents=True)
        shell, result = u.GeometryScript_NewAssetUtils.create_new_static_mesh_asset_from_mesh(casing, CASING, options)
        if not shell or result != u.GeometryScriptOutcomePins.SUCCESS:
            raise RuntimeError("Could not create the Model 12 spent shell")
        shell.set_material(0, material)
    else:
        shell = required(CASING)
    static_meshes = u.get_editor_subsystem(u.StaticMeshEditorSubsystem)
    if static_meshes.get_simple_collision_count(shell) == 0:
        if static_meshes.add_simple_collisions(shell, u.ScriptCollisionShapeType.BOX) < 0:
            raise RuntimeError("Could not create simple collision for the Model 12 casing")
    save(shell)
    return model


def setup():
    if u.get_editor_subsystem(u.UnrealEditorSubsystem).get_game_world():
        raise RuntimeError("Stop PIE before editing the Model 12")
    definition = required(DEFINITION)
    animation_names = ("idle", "moving", "aim", "equip", "fire", "reload")
    prior = [definition.get_editor_property(f"{name}_animation") for name in animation_names]
    model = create_meshes()
    muzzle = HELPERS["reference_bone_location"](model, "SDB_Muzzle")
    port = HELPERS["reference_bone_location"](model, "SDB_Ejection")
    if (muzzle - MUZZLE).length() > .05 or not (0 < port.x < muzzle.x and port.y > 0):
        raise RuntimeError("Unexpected Model 12 muzzle or ejection marker")
    HELPERS["mount_visual"](definition, model, "Shotgun", HELPERS["TRIGGER_AT_GRIP"])
    if prior != [definition.get_editor_property(f"{name}_animation") for name in animation_names]:
        raise RuntimeError("Model 12 setup changed existing animation references")
    if not ASSETS.save_directory(PACK, only_if_is_dirty=True, recursive=True):
        raise RuntimeError("Could not save the source Model 12 import")
    save(definition)
    u.log(f"SDB_MODEL12_SETUP_PASSED muzzle={muzzle} port={port}")


if __name__ == "__main__":
    setup()
