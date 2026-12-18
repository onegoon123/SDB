"""Retarget Lyra weapon sequences and configure the native SDB weapon system."""

import hashlib
import json
import runpy
from pathlib import Path

import unreal


ROOT = Path(unreal.Paths.project_dir()).resolve().parent
LYRA = "/Game/Lyra/Characters/Heroes/Mannequin/Animations"
OUTPUT = "/Game/Weapons"
SHARED = OUTPUT + "/Shared"
ASSET = unreal.EditorAssetLibrary
LIB = unreal.BlueprintEditorLibrary
TOOLS = unreal.AssetToolsHelpers.get_asset_tools()


def required(path):
    value = unreal.load_asset(path)
    if not value:
        raise RuntimeError(f"Required asset not found: {path}")
    return value


def save(asset):
    if not ASSET.save_loaded_asset(asset, False):
        raise RuntimeError(f"Could not save {asset.get_path_name()}")


def digest(path):
    disk = ROOT / "Game" / "Content" / (path.removeprefix("/Game/") + ".uasset")
    return hashlib.sha256(disk.read_bytes()).hexdigest()


paths = []
for kind in ("Pistol", "Rifle"):
    paths.extend([
        f"{LYRA}/Locomotion/{kind}/MM_{kind}_Idle_ADS",
        f"{LYRA}/Actions/MM_{kind}_Fire",
        f"{LYRA}/Actions/MM_{kind}_Reload",
    ])
paths.append(f"{LYRA}/Locomotion/Pistol/MM_Pistol_Idle_Hipfire")
paths.extend([f"{LYRA}/Actions/MM_Pistol_Equip", f"{LYRA}/Actions/MM_Rifle_Equip"])
source_hashes = {path: digest(path) for path in paths}
gasp_path = "/Game/Blueprints/SandboxCharacter_Mover_ABP"
gasp_hash = digest(gasp_path)
source_mesh = required("/Game/Lyra/Characters/Heroes/Mannequin/Meshes/SKM_Manny")
target_mesh = required("/Game/Characters/UEFN_Mannequin/Meshes/SKM_UEFN_Mannequin")
retarget_path = SHARED + "/RTG_Lyra_to_GASP"
retarget = unreal.load_asset(retarget_path) if ASSET.does_asset_exist(retarget_path) else TOOLS.create_asset(
    "RTG_Lyra_to_GASP", SHARED, unreal.IKRetargeter, unreal.IKRetargetFactory())
if not retarget:
    raise RuntimeError("Could not create the project-owned IK Retargeter")
controller = unreal.IKRetargeterController.get_controller(retarget)
source_rig = required("/Game/Lyra/Characters/Heroes/Mannequin/Rig/IK_Mannequin")
target_rig = required("/Game/Characters/UEFN_Mannequin/Rigs/IK_UEFN_Mannequin")
controller.set_ik_rig(unreal.RetargetSourceOrTarget.SOURCE, source_rig)
controller.set_ik_rig(unreal.RetargetSourceOrTarget.TARGET, target_rig)
controller.set_preview_mesh(unreal.RetargetSourceOrTarget.SOURCE, source_mesh)
controller.set_preview_mesh(unreal.RetargetSourceOrTarget.TARGET, target_mesh)
controller.remove_all_ops()
controller.add_default_ops()
controller.assign_ik_rig_to_all_ops(unreal.RetargetSourceOrTarget.SOURCE, source_rig)
controller.assign_ik_rig_to_all_ops(unreal.RetargetSourceOrTarget.TARGET, target_rig)
controller.auto_map_chains(unreal.AutoMapChainType.FUZZY, True)
save(retarget)

for group in ("Pistol", "Shared"):
    inputs = unreal.IKRetargetBatchOperationInputs()
    settings = {
        "assets_to_retarget": [ASSET.find_asset_data(path) for path in paths if ("Pistol" in path) == (group == "Pistol")],
        "source_mesh": source_mesh,
        "target_mesh": target_mesh,
        "ik_retarget_asset": retarget,
        "prefix": "SDB_",
        "target_path": OUTPUT + "/" + group + "/Animations",
        "use_source_path": False,
        "include_referenced_assets": True,
        "overwrite_existing_files": True,
        "retain_additive_flags": True,
    }
    for name, value in settings.items():
        inputs.set_editor_property(name, value)
    created = unreal.IKRetargetBatchOperation.run_batch_retarget(inputs)
    if not created:
        raise RuntimeError("The retarget operation created no animation assets")


def animation(name):
    group = "Pistol" if "Pistol" in name else "Shared"
    asset = required(f"{OUTPUT}/{group}/Animations/SDB_{name}")
    if asset.get_editor_property("skeleton") != target_mesh.get_editor_property("skeleton"):
        raise RuntimeError(f"Retargeted skeleton mismatch: {name}")
    # Weapons only animate above the spine; they must never change GASP root motion.
    asset.set_editor_property("enable_root_motion", False)
    save(asset)
    return asset


definitions = []
grip_file = ROOT / "Tools" / "Weapons" / "WeaponGripOffsets.json"
grips = json.loads(grip_file.read_text(encoding="utf-8")) if grip_file.exists() else {}
weapon_specs = [
    ("Pistol", unreal.SDBWeaponType.PISTOL, False, .25, 26., 12, 72, 1, .4, .35),
    ("Rifle", unreal.SDBWeaponType.RIFLE, True, .10, 18., 30, 180, 1, .75, .2),
    ("Shotgun", unreal.SDBWeaponType.SHOTGUN, False, .9, 12., 8, 40, 8, 4., 1.2),
]
for kind, enum, automatic, interval, damage, capacity, reserve, pellets, spread, recoil in weapon_specs:
    path = f"{OUTPUT}/{kind}/DA_{kind}"
    if ASSET.does_asset_exist(path):
        definition = required(path)
    else:
        factory = unreal.DataAssetFactory()
        factory.set_editor_property("data_asset_class", unreal.SDBWeaponDefinition)
        definition = TOOLS.create_asset("DA_" + kind, OUTPUT + "/" + kind, unreal.SDBWeaponDefinition, factory)
    if not definition:
        raise RuntimeError(f"Could not create weapon definition: {kind}")
    animation_kind = "Pistol" if kind == "Pistol" else "Rifle"
    properties = {
        "weapon_type": enum,
        "display_name": kind,
        "automatic": automatic,
        "fire_interval": interval,
        "damage": damage,
        "magazine_size": capacity,
        "starting_reserve": reserve,
        "pellets": pellets,
        "spread_degrees": spread,
        "recoil_pitch": recoil,
        # Long guns receive their final shared carry from Setup-WeaponMotion.
        # Avoid generating unused shotgun/legacy rifle hip-fire duplicates.
        "idle_animation": animation("MM_Pistol_Idle_Hipfire" if kind == "Pistol" else "MM_Rifle_Idle_ADS"),
        "aim_animation": animation(f"MM_{animation_kind}_Idle_ADS"),
        "equip_animation": animation("MM_Pistol_Equip" if kind == "Pistol" else "MM_Rifle_Equip"),
        "fire_animation": animation(f"MM_{animation_kind}_Fire"),
        "reload_animation": animation(f"MM_{animation_kind}_Reload"),
        "hand_bone": "hand_r",
        "grip_transform": unreal.Transform(
            location=unreal.Vector(*grips[kind]["translation"]),
            rotation=unreal.Quat(*grips[kind]["quaternion"]).rotator()) if kind in grips else unreal.Transform(),
    }
    if definition.get_editor_property("weapon_mesh"):
        properties.pop("grip_transform")
    for name, value in properties.items():
        definition.set_editor_property(name, value)
    if definition.get_editor_property("fire_animation").get_editor_property("additive_anim_type") != unreal.AdditiveAnimationType.AAT_ROTATION_OFFSET_MESH_SPACE:
        raise RuntimeError(f"Expected mesh-space additive fire animation: {kind}")
    save(definition)
    definitions.append(definition)

controller_bp = required("/Game/Core/BP_SDBPlayerController")
overlay = unreal.SDBWeaponEditorLibrary.create_weapon_overlay_blueprint(
    SHARED + "/ABP_SDBWeaponOverlay", target_mesh.get_editor_property("skeleton"))
if not overlay:
    raise RuntimeError("Could not create the post-process input adapter")
save(overlay)
if not LIB.compile_blueprint(controller_bp):
    raise RuntimeError("Controller Blueprint did not compile against the new native class")
controller_class = ASSET.load_blueprint_class("/Game/Core/BP_SDBPlayerController")
unreal.get_default_object(controller_class).set_editor_property("weapon_definitions", definitions)
unreal.get_default_object(controller_class).set_editor_property(
    "weapon_overlay_class", ASSET.load_blueprint_class(SHARED + "/ABP_SDBWeaponOverlay"))
save(controller_bp)
mode_bp = required("/Game/Core/BP_SDBGameMode")
if not LIB.compile_blueprint(mode_bp):
    raise RuntimeError("GameMode Blueprint compile failed")
mode_class = ASSET.load_blueprint_class("/Game/Core/BP_SDBGameMode")
unreal.get_default_object(mode_class).set_editor_property("hud_class", unreal.SDBWeaponHUD)
save(mode_bp)

level = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
if not level.load_level("/Game/Maps/L_SDB_Integration"):
    raise RuntimeError("Could not load the project test level")
labels = {actor.get_actor_label() for actor in actors.get_all_level_actors()}
for index, y in enumerate((0, -300, 300)):
    label = f"SDB Weapon Target {index + 1}"
    if label not in labels:
        target = actors.spawn_actor_from_class(unreal.SDBWeaponTarget, unreal.Vector(1200, y, 120))
        target.set_actor_label(label)
if not level.save_current_level():
    raise RuntimeError("Could not save weapon test targets")

for path, original_hash in source_hashes.items():
    if digest(path) != original_hash:
        raise RuntimeError(f"An imported animation changed unexpectedly: {path}")
if digest(gasp_path) != gasp_hash:
    raise RuntimeError("The source GASP animation Blueprint changed")

report = {
    "weapons": [definition.get_path_name() for definition in definitions],
    "retargeter": retarget.get_path_name(),
    "target_skeleton": target_mesh.get_editor_property("skeleton").get_path_name(),
    "retargeted_asset_count": len(created),
    "source_animations_unchanged": True,
    "gasp_animation_blueprint_unchanged": True,
    "shotgun_equip_uses_shared_rifle_animation": True,
    "models": "replaceable procedural prototype geometry",
    "gameplay_tested": False,
}
report_path = ROOT / ".setup" / "WeaponsSetup.json"
report_path.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
unreal.log(f"SDB_WEAPONS_SETUP_PASSED: {report_path}")
runpy.run_path(str(ROOT / "Tools" / "Weapons" / "Setup-WeaponMotion.py"))
