"""Configure rifle carry and pistol relaxed locomotion without resetting tuning."""
import hashlib
import json
import sys
import runpy
from pathlib import Path
import unreal

ROOT = Path(unreal.Paths.project_dir()).resolve().parent
RIFLE_SOURCE = "/Game/Lyra/Characters/Heroes/Mannequin/Animations/Locomotion/Rifle/MF_Rifle_Jog_Fwd"
OUTPUT = "/Game/Weapons/Shared/Animations"
ASSET = unreal.EditorAssetLibrary


def required(path):
    asset = unreal.load_asset(path)
    if not asset:
        raise RuntimeError("Missing weapon motion asset: " + path)
    return asset


def digest(path):
    return hashlib.sha256((ROOT / "Game" / "Content" / (path.removeprefix("/Game/") + ".uasset")).read_bytes()).hexdigest()


before = {path: digest(path) for path in (RIFLE_SOURCE,)}
gasp_path = "/Game/Blueprints/SandboxCharacter_Mover_ABP"
gasp_before = digest(gasp_path)
exports = []


def carry_pose(path):
    output_path = OUTPUT + "/SDB_" + path.rsplit("/", 1)[1]
    reused = ASSET.does_asset_exist(output_path) and "--rebuild" not in sys.argv
    if not reused:
        if not unreal.SDBWeaponEditorLibrary.load_weapon_motion_source(path):
            raise RuntimeError("Could not load weapon motion source: " + path)
        inputs = unreal.IKRetargetBatchOperationInputs()
        for name, value in {
            "assets_to_retarget": [ASSET.find_asset_data(path)],
            "source_mesh": required("/Game/Lyra/Characters/Heroes/Mannequin/Meshes/SKM_Manny"),
            "target_mesh": required("/Game/Characters/UEFN_Mannequin/Meshes/SKM_UEFN_Mannequin"),
            "ik_retarget_asset": required("/Game/Weapons/Shared/RTG_Lyra_to_GASP"),
            "prefix": "SDB_", "target_path": OUTPUT, "use_source_path": False,
            "include_referenced_assets": False, "overwrite_existing_files": True,
            # Carry layers require full poses; fire clips retain additive data.
            "retain_additive_flags": False,
        }.items():
            inputs.set_editor_property(name, value)
        if not unreal.IKRetargetBatchOperation.run_batch_retarget(inputs):
            raise RuntimeError("Could not retarget carry animation: " + path)
    pose = required(output_path)
    unreal.SDBWeaponEditorLibrary.remove_weapon_motion_editor_modifiers(pose)
    pose.set_editor_property("enable_root_motion", False)
    if pose.get_editor_property("additive_anim_type") != unreal.AdditiveAnimationType.AAT_NONE:
        raise RuntimeError("Carry export must contain an absolute pose")
    exports.append({"source": path, "output": pose.get_path_name(), "reused": reused,
                    "length_seconds": pose.get_play_length()})
    return pose


rifle_pose = carry_pose(RIFLE_SOURCE)
rifle = required("/Game/Weapons/Rifle/DA_Rifle")
pistol = required("/Game/Weapons/Pistol/DA_Pistol")
rifle.set_editor_property("idle_animation", rifle_pose)
rifle.set_editor_property("moving_animation", rifle_pose)
rifle.set_editor_property("relaxed_carry", False)
pistol.set_editor_property("relaxed_carry", True)
pistol.set_editor_property("moving_animation", None)
for asset in (rifle_pose, rifle, pistol):
    if not ASSET.save_loaded_asset(asset, False):
        raise RuntimeError("Could not save " + asset.get_path_name())
runpy.run_path(str(ROOT / "Tools/Weapons/Unify-LongGunMotion.py"))
if any(digest(path) != value for path, value in before.items()) or digest(gasp_path) != gasp_before:
    raise RuntimeError("An original animation or GASP Blueprint changed")
(ROOT / ".setup" / "WeaponMotionSetup.json").write_text(json.dumps({
    "exports": exports, "exported_as_absolute_pose": True,
    "each_long_gun_idle_matches_its_moving_pose": True,
    "pistol_relaxed_carry": True, "source_unchanged": True, "gasp_unchanged": True,
}, indent=2), encoding="utf-8")
unreal.log("SDB_WEAPON_MOTION_SETUP_PASSED")
