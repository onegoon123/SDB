"""Share the configured rifle animation set with the shotgun; preserve tuning."""
import hashlib
import json
from pathlib import Path
import unreal

ROOT = Path(unreal.Paths.project_dir()).resolve().parent
ASSET = unreal.EditorAssetLibrary
rifle = unreal.load_asset("/Game/Weapons/Rifle/DA_Rifle")
shotgun = unreal.load_asset("/Game/Weapons/Shotgun/DA_Shotgun")
if not rifle or not shotgun:
    raise RuntimeError("Both project long-gun definitions are required")
fields = ("idle_animation", "moving_animation", "aim_animation", "equip_animation", "fire_animation", "reload_animation")
rules = ("weapon_type", "automatic", "fire_interval", "damage", "range", "spread_degrees", "pellets", "magazine_size", "starting_reserve", "recoil_pitch")
original_rules = {field: shotgun.get_editor_property(field) for field in rules}
protected = [ROOT / "Game/Content/Weapons/Rifle/DA_Rifle.uasset", ROOT / "Game/Content/Weapons/Pistol/DA_Pistol.uasset"]
hashes = {str(path): hashlib.sha256(path.read_bytes()).hexdigest() for path in protected}
shared = {}
for field in fields:
    animation = rifle.get_editor_property(field)
    if not animation:
        raise RuntimeError("Rifle animation is missing: " + field)
    shotgun.set_editor_property(field, animation)
    shared[field] = {"path": animation.get_path_name(), "seconds": animation.get_play_length()}
shotgun.set_editor_property("relaxed_carry", rifle.get_editor_property("relaxed_carry"))
if not ASSET.save_loaded_asset(shotgun, False):
    raise RuntimeError("Could not save shared shotgun motion references")
if any(shotgun.get_editor_property(field) != value for field, value in original_rules.items()):
    raise RuntimeError("Shotgun gameplay tuning changed")
if any(hashlib.sha256(Path(path).read_bytes()).hexdigest() != before for path, before in hashes.items()):
    raise RuntimeError("An unrelated weapon definition was saved")
(ROOT / ".setup/LongGunMotionSetup.json").write_text(json.dumps({
    "passed": True, "shared": shared, "shotgun_rules_preserved": True,
    "rifle_and_pistol_preserved": True,
}, indent=2), encoding="utf-8")
unreal.log("SDB_LONG_GUN_MOTION_SETUP_PASSED")
