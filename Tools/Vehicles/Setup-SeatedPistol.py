"""Retarget the seated upper-body set independently of the edited on-foot and seat animations."""
from pathlib import Path
import runpy
import unreal as u

NAMES = ["Equip", "Hold_Idle", "Unequip"] + [
    action + "_" + direction for action in ("Point", "Shoot")
    for direction in ("Front", "Right", "Back", "Left")]

if __name__ == "__main__":
    setup = runpy.run_path(str(Path(__file__).with_name("Setup-Vehicle.py")))
    clips = setup["seat_clips"]({"pistol_" + n: "Pistol/AS_Pistol_" + n for n in NAMES})
    for clip in clips.values():
        u.log(f"SDB_SEATED_PISTOL {clip.get_name()} {clip.get_play_length():.3f}s")
