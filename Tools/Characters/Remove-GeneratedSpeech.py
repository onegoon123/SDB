"""Remove the original synthesized street dialogue only, using Unreal's asset registry."""
from pathlib import Path

import unreal as u


library = u.EditorAssetLibrary
registry = u.AssetRegistryHelpers.get_asset_registry()
registry.wait_for_completion()
lines = ("Stop", "Hands", "Radio", "Caught", "Bump", "Fright", "Crash", "Fight",
         "Medic", "Film", "Pay", "Witness")
street = Path(u.Paths.convert_relative_path_to_full(u.Paths.project_content_dir())) / "Street"
pending = []
for line in lines:
    name = "S_" + line
    package = "/Game/Street/" + name
    if not (street / (name + ".uasset")).is_file():
        continue
    sound = library.load_asset(package)
    if not isinstance(sound, u.SoundWave):
        raise RuntimeError(f"Expected a SoundWave at {package}")
    sources = sound.get_editor_property("asset_import_data").extract_filenames()
    if len(sources) != 1 or Path(sources[0]).name != name + ".wav":
        raise RuntimeError(f"Unexpected import for {package}: {sources}")
    refs = list(library.find_package_referencers_for_asset(package, False))
    if refs:
        raise RuntimeError(f"Resolve references to {package} before removal: {refs}")
    pending.append(package)

for package in pending:
    if not library.delete_asset(package):
        raise RuntimeError(f"Failed to remove {package}")
    u.log("REMOVED_SPEECH " + package)
for name in ("Cuff", "Glass", "Beep"):
    if not isinstance(library.load_asset("/Game/Street/S_" + name), u.SoundWave):
        raise RuntimeError(f"Missing retained sound: {name}")
u.log(f"STREET_AUDIO_CLEANED removed={len(pending)} effects=3")
