"""Retarget the imported front and back combat reactions without editing the vendor pack."""

import unreal

ASSETS = unreal.EditorAssetLibrary
TOOLS = unreal.AssetToolsHelpers.get_asset_tools()
PACK = "/Game/Characters/InfectedNPCSampler"
SOURCE = PACK + "/Characters/Mannequins/Meshes/SKM_Manny_Simple"
TARGET = "/Game/Characters/UEFN_Mannequin"
OUTPUT = "/Game/Characters/Shared/CombatReactions"
CLIPS = ("Hit_Front", "Hit_Back")


def required(path):
    asset = unreal.load_asset(path)
    if not asset:
        raise RuntimeError(f"Missing asset: {path}")
    return asset


def save(asset):
    if not ASSETS.save_loaded_asset(asset, True):
        raise RuntimeError(f"Could not save {asset.get_path_name()}")


def create_retargeter(source_mesh, target_mesh):
    retarget_path = OUTPUT + "/RTG_Infected_to_GASP"
    if ASSETS.does_asset_exist(retarget_path):
        return required(retarget_path)

    source_rig_path = OUTPUT + "/IK_Infected_Manny"
    if ASSETS.does_asset_exist(source_rig_path):
        source_rig = required(source_rig_path)
    else:
        source_rig = TOOLS.create_asset("IK_Infected_Manny", OUTPUT, unreal.IKRigDefinition,
                                        unreal.IKRigDefinitionFactory())
        rig = unreal.IKRigController.get_controller(source_rig)
        if not rig.set_skeletal_mesh(source_mesh) or not rig.apply_auto_generated_retarget_definition():
            raise RuntimeError("Failed to build the imported Manny rig")
        save(source_rig)

    target_rig = required(TARGET + "/Rigs/IK_UEFN_Mannequin")
    retarget = TOOLS.create_asset("RTG_Infected_to_GASP", OUTPUT, unreal.IKRetargeter,
                                  unreal.IKRetargetFactory())
    controller = unreal.IKRetargeterController.get_controller(retarget)
    pairs = ((unreal.RetargetSourceOrTarget.SOURCE, source_rig, source_mesh),
             (unreal.RetargetSourceOrTarget.TARGET, target_rig, target_mesh))
    for side, rig, mesh in pairs:
        controller.set_ik_rig(side, rig)
        controller.set_preview_mesh(side, mesh)
    controller.remove_all_ops()
    controller.add_default_ops()
    for side, rig, _ in pairs:
        controller.assign_ik_rig_to_all_ops(side, rig)
    controller.auto_map_chains(unreal.AutoMapChainType.FUZZY, True)
    save(retarget)
    return retarget


def setup():
    target_mesh = required(TARGET + "/Meshes/SKM_UEFN_Mannequin")
    paths = {clip: f"{OUTPUT}/SDB_A_Infected_{clip}" for clip in CLIPS}
    missing = [clip for clip in CLIPS if not ASSETS.does_asset_exist(paths[clip])]
    if missing:
        source_mesh = required(SOURCE)
        retarget = create_retargeter(source_mesh, target_mesh)
        inputs = unreal.IKRetargetBatchOperationInputs()
        for key, value in {
            "assets_to_retarget": [ASSETS.find_asset_data(f"{PACK}/Animations/RootMotion/A_Infected_{clip}")
                                   for clip in missing],
            "source_mesh": source_mesh,
            "target_mesh": target_mesh,
            "ik_retarget_asset": retarget,
            "prefix": "SDB_",
            "target_path": OUTPUT,
            "use_source_path": False,
            "include_referenced_assets": False,
            "overwrite_existing_files": False,
        }.items():
            inputs.set_editor_property(key, value)
        if not unreal.IKRetargetBatchOperation.run_batch_retarget(inputs):
            raise RuntimeError("No combat reaction animations were retargeted")

    skeleton = target_mesh.get_editor_property("skeleton")
    for clip, path in paths.items():
        sequence = required(path)
        if sequence.get_editor_property("skeleton") != skeleton:
            raise RuntimeError(f"Unexpected skeleton for {path}")
        needs_root_settings = (sequence.get_editor_property("enable_root_motion")
                               or not sequence.get_editor_property("force_root_lock"))
        if needs_root_settings:
            sequence.set_editor_property("enable_root_motion", False)
            sequence.set_editor_property("force_root_lock", True)
        if clip in missing or needs_root_settings:
            save(sequence)
        unreal.log(f"SDB_COMBAT_REACTION {clip} {sequence.get_play_length():.2f}s {path}")


if __name__ == "__main__":
    setup()
