"""Bake retargeted local tracks into standalone mannequin sequences."""
import json
from pathlib import Path
import unreal as u

work = Path(u.Paths.project_dir()).resolve().parent / ".setup/Fight"
dest = "/Game/Combat/Unarmed"
lib = u.EditorAssetLibrary
tools = u.AssetToolsHelpers.get_asset_tools()
factory = u.AnimSequenceFactory()
rig = u.load_asset("/Game/Characters/Mannequins/Meshes/SK_Mannequin")
factory.set_editor_property("target_skeleton", rig)
factory.set_editor_property("preview_skeletal_mesh", u.load_asset("/Game/Characters/UEFN_Mannequin/Meshes/SKM_UEFN_Mannequin"))
ref = u.AnimPoseExtensions.get_reference_pose(rig)
for action, data in json.loads((work/"tracks.json").read_text()).items():
    name = "AS_Fight_" + action
    path = dest + "/" + name
    seq = lib.load_asset(path) if lib.does_asset_exist(path) else tools.create_asset(name, dest, u.AnimSequence, factory)
    assert seq.get_editor_property("skeleton") == rig
    num = len(data["pelvis"])
    controller = seq.get_editor_property("controller")
    controller.open_bracket("Retarget unarmed combat", False)
    try:
        controller.set_frame_rate(u.FrameRate(30, 1), False)
        controller.set_number_of_frames(u.FrameNumber(num - 1), False)
        existing = set(map(str, u.AnimationLibrary.get_animation_track_names(seq)))
        for bone, rotations in data["tracks"].items():
            local = u.AnimPoseExtensions.get_ref_bone_pose(ref, bone, u.AnimPoseSpaces.LOCAL)
            translations = [local.translation] * num
            if bone == "pelvis":
                translations = [u.Vector(*p) for p in data["pelvis"]]
            if bone not in existing:
                controller.add_bone_curve(bone, False)
            if not controller.set_bone_track_keys(bone, translations, [u.Quat(*q) for q in rotations],
                                                  [local.scale3d] * num, False):
                raise RuntimeError(f"{name} failed on {bone}")
    finally:
        controller.close_bracket(False)
    assert abs(seq.get_play_length() * 30 - num + 1) < .01
    assert lib.save_loaded_asset(seq, False)
    u.log(f"Baked {name}, {num} keys")
