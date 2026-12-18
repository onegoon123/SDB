"""Fit the FPS Weapon Bundle AR4 to the SDB rifle's existing hand and muzzle anchors."""
import json
from pathlib import Path

import unreal as u


SOURCE = "/Game/Weapons/FPS_Weapon_Bundle/Weapons/Meshes/AR4/SK_AR4_X"
DESTINATION = "/Game/Weapons/Rifle/Meshes"
NAME = "SK_SDB_AR4"
RIFLE = "/Game/Weapons/Rifle/DA_Rifle"
NATIVE_MUZZLE = u.Vector(62, 0, 3)
MUZZLE_BONE = "b_gun_muzzleflash"
TRIGGER_AT_GRIP = u.Vector(6.2, 0, 0.8)


def required(path):
    asset = u.load_asset(path)
    if not asset:
        raise RuntimeError(f"Missing asset {path}")
    return asset


def reference_bone_location(asset, name):
    mesh = u.new_object(u.SkeletalMeshComponent)
    mesh.set_skeletal_mesh_asset(asset)
    transform = u.Transform()
    while str(name) != "None":
        index = mesh.get_bone_index(name)
        if index < 0:
            raise RuntimeError(f"Missing bone {name} on {asset.get_name()}")
        transform = u.MathLibrary.compose_transforms(transform, mesh.get_ref_pose_transform(index))
        name = mesh.get_parent_bone(name)
    return transform.translation


def save(asset):
    if not u.EditorAssetLibrary.save_loaded_asset(asset, False):
        raise RuntimeError(f"Could not save {asset.get_path_name()}")


def duplicate(source, path):
    library = u.EditorAssetLibrary
    result = required(path) if library.does_asset_exist(path) else library.duplicate_asset(source.get_path_name(), path)
    if not result:
        raise RuntimeError(f"Could not create {path}")
    return result


def fit_mesh(source, skeleton, path):
    # Move the geometry and the complete rig together in mesh space so the
    # muzzle aligns with the existing weapon actor's effects and camera traces.
    offset = NATIVE_MUZZLE - reference_bone_location(source, MUZZLE_BONE)
    lods = u.get_editor_subsystem(u.SkeletalMeshEditorSubsystem).get_lod_count(source)
    library = u.GeometryScript_AssetUtils
    read_options = u.GeometryScriptCopyMeshFromAssetOptions()
    parts = []
    for index in range(lods):
        read = u.GeometryScriptMeshReadLOD(lod_type=u.GeometryScriptLODType.SOURCE_MODEL, lod_index=index)
        dynamic, outcome = library.copy_mesh_from_skeletal_mesh(source, u.new_object(u.DynamicMesh), read_options, read)
        if outcome != u.GeometryScriptOutcomePins.SUCCESS or not dynamic.get_triangle_count():
            raise RuntimeError(f"Could not read AR4 LOD {index}")
        dynamic.translate_mesh(offset)
        parts.append(dynamic)

    materials = {slot.get_editor_property("material_slot_name"): slot.get_editor_property("material_interface")
                 for slot in source.get_editor_property("materials")}
    options = u.GeometryScriptCreateNewSkeletalMeshAssetOptions(materials=materials, use_mesh_bone_proportions=True)
    mesh, outcome = u.GeometryScript_NewAssetUtils.create_new_skeletal_mesh_asset_from_mesh_lods(
        parts, skeleton, path, options)
    if not mesh or outcome != u.GeometryScriptOutcomePins.SUCCESS:
        raise RuntimeError("Could not create the fitted AR4 mesh")

    component = u.new_object(u.SkeletalMeshComponent)
    component.set_skeletal_mesh_asset(source)
    root = component.get_ref_pose_transform(0)
    root.translation += offset
    modifier = u.new_object(u.SkeletonModifier)
    if (not modifier.set_skeletal_mesh(mesh) or not modifier.set_bone_transform(component.get_bone_name(0), root, True) or
            not modifier.commit_skeleton_to_skeletal_mesh()):
        raise RuntimeError("Could not align the AR4 reference skeleton")
    return mesh


def mount_visual(definition, mesh, grip_name, trigger_at_grip):
    # Keep the calibrated direction and fit the new model to the grip pose.
    grips = Path(__file__).with_name("WeaponGripOffsets.json")
    calibration = json.loads(grips.read_text(encoding="utf-8"))[grip_name]
    grip = u.Transform(location=u.Vector(*calibration["translation"]),
                       rotation=u.Quat(*calibration["quaternion"]).rotator())
    delta = trigger_at_grip - reference_bone_location(mesh, "b_gun_trigger")
    grip.translation += u.MathLibrary.transform_direction(grip, delta)
    definition.modify()
    definition.set_editor_property("grip_transform", grip)
    definition.set_editor_property("weapon_mesh", mesh)


def mount_rifle(definition, mesh):
    mount_visual(definition, mesh, "Rifle", TRIGGER_AT_GRIP)


def setup():
    editor = u.get_editor_subsystem(u.UnrealEditorSubsystem)
    if editor.get_game_world():
        raise RuntimeError("Stop PIE before changing the rifle asset")
    source = required(SOURCE)
    path = DESTINATION + "/" + NAME
    skeleton = duplicate(source.get_editor_property("skeleton"), DESTINATION + "/" + NAME + "_Skeleton")
    mesh = required(path) if u.EditorAssetLibrary.does_asset_exist(path) else fit_mesh(source, skeleton, path)
    muzzle = reference_bone_location(mesh, MUZZLE_BONE)
    if (muzzle - NATIVE_MUZZLE).length() > 0.15:
        raise RuntimeError(f"AR4 muzzle did not land on the gameplay muzzle: {muzzle}")
    if mesh.get_editor_property("skeleton") != skeleton:
        raise RuntimeError("The fitted AR4 requires its own project skeleton")
    save(skeleton)
    save(mesh)
    definition = required(RIFLE)
    mount_rifle(definition, mesh)
    save(definition)
    u.log("SDB_AR4_SETUP_PASSED")


if __name__ == "__main__":
    setup()
