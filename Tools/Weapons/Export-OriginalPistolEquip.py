"""Run in the original Lyra project to export its complete, unmodified equip."""
import hashlib
import json
from pathlib import Path
import unreal

DESTINATION = Path(__file__).resolve().parents[2]
SOURCE = "/Game/Characters/Heroes/Mannequin/Animations/Actions/MM_Pistol_Equip"
source_file = Path(unreal.Paths.project_content_dir()) / "Characters/Heroes/Mannequin/Animations/Actions/MM_Pistol_Equip.uasset"
before = hashlib.sha256(source_file.read_bytes()).hexdigest()
sequence = unreal.load_asset(SOURCE)
if not sequence:
    raise RuntimeError("Original Lyra pistol equip is missing")
output = DESTINATION / "Game/Content/Weapons/Pistol/SourceArt/MM_Pistol_Equip_LyraOriginal.fbx"
output.parent.mkdir(parents=True, exist_ok=True)
task = unreal.AssetExportTask()
for name, value in {
    "object": sequence, "exporter": unreal.AnimSequenceExporterFBX(),
    "filename": str(output), "automated": True, "prompt": False,
    "replace_identical": True, "options": unreal.FbxExportOption(),
}.items():
    task.set_editor_property(name, value)
if not unreal.Exporter.run_asset_export_task(task) or not output.is_file():
    raise RuntimeError("Original Lyra animation export failed")
if hashlib.sha256(source_file.read_bytes()).hexdigest() != before:
    raise RuntimeError("Original Lyra asset was modified")
(DESTINATION / ".setup/OriginalPistolEquipExport.json").write_text(json.dumps({
    "source_project": str(Path(unreal.Paths.project_dir()).resolve()),
    "source_asset": SOURCE, "source_sha256": before,
    "length_seconds": sequence.get_play_length(), "fbx": str(output),
    "fbx_sha256": hashlib.sha256(output.read_bytes()).hexdigest(),
    "source_unchanged": True,
}, indent=2), encoding="utf-8")
unreal.log("SDB_ORIGINAL_PISTOL_EQUIP_EXPORTED")
