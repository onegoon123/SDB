"""Reimport the complete Lyra export and retarget only the pistol equip clip."""
import hashlib
import json
import shutil
from pathlib import Path
import unreal

ROOT = Path(unreal.Paths.project_dir()).resolve().parent
ASSET = unreal.EditorAssetLibrary
SOURCE_PATH = "/Game/Weapons/Pistol/SourceAnimations/MM_Pistol_Equip"
TARGET_PATH = "/Game/Weapons/Pistol/Animations/SDB_MM_Pistol_Equip"
FBX = ROOT / "Game/Content/Weapons/Pistol/SourceArt/MM_Pistol_Equip_LyraOriginal.fbx"
REPORT = {"passed": False}


def required(path):
    asset = unreal.load_asset(path)
    if not asset:
        raise RuntimeError("Missing pistol retarget input: " + path)
    return asset


def disk(path):
    return ROOT / "Game/Content" / (path.removeprefix("/Game/")+".uasset")


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


try:
    export = json.loads((ROOT / ".setup/OriginalPistolEquipExport.json").read_text(encoding="utf-8"))
    if not FBX.is_file() or digest(FBX) != export["fbx_sha256"]:
        raise RuntimeError("Export the original Lyra project animation before rebuilding")
    dirty_before = [p.get_name() for p in list(unreal.EditorLoadingAndSavingUtils.get_dirty_content_packages()) +
                    list(unreal.EditorLoadingAndSavingUtils.get_dirty_map_packages())]
    protected_paths = [
        "/Game/Weapons/Shared/RTG_Lyra_to_GASP",
        "/Game/Lyra/Characters/Heroes/Mannequin/Animations/Actions/MM_Pistol_Equip",
        "/Game/Characters/Mannequins/Meshes/SK_Mannequin",
        "/Game/Blueprints/SandboxCharacter_Mover_ABP",
        "/Game/Weapons/Rifle/DA_Rifle", "/Game/Weapons/Shotgun/DA_Shotgun",
    ]
    protected = {path: digest(disk(path)) for path in protected_paths}
    map_file = ROOT / "Game/Content/Maps/L_SDB_Integration.umap"
    map_before = digest(map_file)
    old = required(TARGET_PATH)
    old_length = old.get_play_length()
    backup = ROOT / ".setup/PistolEquipBeforeRebuild.uasset"
    shutil.copy2(disk(TARGET_PATH), backup)
    options = unreal.FbxImportUI()
    for name, value in {
        "import_animations": True, "import_mesh": False, "import_as_skeletal": True,
        "import_materials": False, "import_textures": False,
        "automated_import_should_detect_type": False,
        "mesh_type_to_import": unreal.FBXImportType.FBXIT_ANIMATION,
        "skeleton": required("/Game/Characters/Mannequins/Meshes/SK_Mannequin"),
    }.items():
        options.set_editor_property(name, value)
    data = options.get_editor_property("anim_sequence_import_data")
    data.set_editor_property("animation_length", unreal.FBXAnimationLengthImportType.FBXALIT_EXPORTED_TIME)
    data.set_editor_property("use_default_sample_rate", False)
    data.set_editor_property("custom_sample_rate", 0)
    data.set_editor_property("import_custom_attribute", False)
    task = unreal.AssetImportTask()
    for name, value in {
        "filename": str(FBX), "destination_path": "/Game/Weapons/Pistol/SourceAnimations",
        "destination_name": "MM_Pistol_Equip", "automated": True,
        "replace_existing": True, "replace_existing_settings": True, "save": True,
        "factory": unreal.FbxFactory(), "options": options,
    }.items():
        task.set_editor_property(name, value)
    unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
    source = required(SOURCE_PATH)
    if abs(source.get_play_length()-export["length_seconds"]) > .002:
        raise RuntimeError("FBX import did not preserve the complete original clip length")
    inputs = unreal.IKRetargetBatchOperationInputs()
    for name, value in {
        "assets_to_retarget": [ASSET.find_asset_data(SOURCE_PATH)],
        "source_mesh": required("/Game/Lyra/Characters/Heroes/Mannequin/Meshes/SKM_Manny"),
        "target_mesh": required("/Game/Characters/UEFN_Mannequin/Meshes/SKM_UEFN_Mannequin"),
        "ik_retarget_asset": required("/Game/Weapons/Shared/RTG_Lyra_to_GASP"),
        "prefix": "SDB_", "target_path": "/Game/Weapons/Pistol/Animations",
        "use_source_path": False, "include_referenced_assets": False,
        "overwrite_existing_files": True, "retain_additive_flags": False,
    }.items():
        inputs.set_editor_property(name, value)
    if not unreal.IKRetargetBatchOperation.run_batch_retarget(inputs):
        raise RuntimeError("Pistol equip retargeting failed")
    target = required(TARGET_PATH)
    unreal.SDBWeaponEditorLibrary.remove_weapon_motion_editor_modifiers(target)
    target.set_editor_property("enable_root_motion", False)
    target_skeleton = required("/Game/Characters/Mannequins/Meshes/SK_Mannequin")
    if target.get_editor_property("skeleton") != target_skeleton or abs(target.get_play_length()-export["length_seconds"]) > .002:
        raise RuntimeError("Converted pistol equip has the wrong skeleton or length")
    definition = required("/Game/Weapons/Pistol/DA_Pistol")
    definition.set_editor_property("equip_animation", target)
    for asset in (source, target, definition):
        if not ASSET.save_loaded_asset(asset, False):
            raise RuntimeError("Could not save " + asset.get_path_name())
    for path, before in protected.items():
        if digest(disk(path)) != before:
            raise RuntimeError("An unrelated protected asset changed: " + path)
    if digest(map_file) != map_before:
        raise RuntimeError("The editor saved the integration map unexpectedly")
    REPORT.update({
        "passed": True, "source_project": export["source_project"],
        "original_length_seconds": export["length_seconds"],
        "previous_length_seconds": old_length, "converted_length_seconds": target.get_play_length(),
        "source": SOURCE_PATH, "target": TARGET_PATH, "fbx": str(FBX),
        "equip_reference": definition.get_editor_property("equip_animation").get_path_name(),
        "protected_assets_unchanged": True, "integration_map_not_saved": True,
        "dirty_packages_before": dirty_before,
        "dirty_packages_after": [p.get_name() for p in list(unreal.EditorLoadingAndSavingUtils.get_dirty_content_packages())+
                                  list(unreal.EditorLoadingAndSavingUtils.get_dirty_map_packages())],
    })
    unreal.log("SDB_PISTOL_EQUIP_REBUILD_PASSED")
except Exception:
    import traceback
    REPORT["error"] = traceback.format_exc()
    unreal.log_error(REPORT["error"])
    raise
finally:
    (ROOT / ".setup/PistolEquipRebuild.json").write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
