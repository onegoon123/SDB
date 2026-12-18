"""Read additive base references without editing weapon or imported assets."""
import json
from pathlib import Path
import unreal

report = []
for name in ("Pistol", "Rifle", "Shotgun"):
    definition = unreal.load_asset(f"/Game/Weapons/{name}/DA_{name}")
    item = {"weapon": name}
    for field in ("idle_animation", "moving_animation", "aim_animation", "equip_animation", "reload_animation", "fire_animation"):
        clip = definition.get_editor_property(field)
        if not clip:
            continue
        info = {"path": clip.get_path_name(), "length": clip.get_play_length()}
        for prop in ("additive_anim_type", "ref_pose_type", "ref_frame_index", "ref_pose_seq", "skeleton"):
            try:
                value = clip.get_editor_property(prop)
                info[prop] = value.get_path_name() if isinstance(value, unreal.Object) else str(value)
            except Exception as error:
                info[prop] = str(error)
        item[field] = info
    report.append(item)
(Path(unreal.Paths.project_dir()).resolve().parent / ".setup" / "WeaponFireInspection.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
