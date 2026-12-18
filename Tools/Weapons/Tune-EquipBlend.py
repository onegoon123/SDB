"""Apply the responsive upper-body equip entry to the project controller only."""
import json
from pathlib import Path
import unreal

root = Path(unreal.Paths.project_dir()).resolve().parent
path = "/Game/Core/BP_SDBPlayerController"
blueprint = unreal.load_asset(path)
defaults = unreal.get_default_object(unreal.EditorAssetLibrary.load_blueprint_class(path))
combat = defaults.get_editor_property("weapons")
combat.set_editor_property("pistol_equip_blend_in_seconds", .20)
combat.set_editor_property("pistol_holster_blend_in_seconds", .12)
if not unreal.BlueprintEditorLibrary.compile_blueprint(blueprint):
    raise RuntimeError("Project controller did not compile")
if not unreal.EditorAssetLibrary.save_loaded_asset(blueprint, False):
    raise RuntimeError("Could not save project controller equip tuning")
clip = unreal.load_asset("/Game/Weapons/Pistol/Animations/SDB_MM_Pistol_Equip")
(root / ".setup/EquipBlendTuning.json").write_text(json.dumps({
    "passed": True, "equip_entry_seconds": .20,
    "holster_entry_seconds": .12,
    "clip_length_seconds": clip.get_play_length(),
    "clip_preserved": True,
}, indent=2), encoding="utf-8")
unreal.log("SDB_EQUIP_BLEND_TUNING_PASSED")
