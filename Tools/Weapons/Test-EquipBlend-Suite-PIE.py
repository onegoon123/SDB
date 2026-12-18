"""Test equip entry and weapon handoffs without replacing or saving the open map."""
import runpy
from pathlib import Path
import unreal

ROOT = Path(unreal.Paths.project_dir()).resolve().parent
level = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
editor = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
if level.is_in_play_in_editor():
    raise RuntimeError("Stop PIE before running the equip blend suite")
if editor.get_editor_world().get_name() != "L_SDB_Integration":
    raise RuntimeError("Open L_SDB_Integration first; this suite preserves the open map")

performance = unreal.get_default_object(unreal.load_class(None, "/Script/UnrealEd.EditorPerformanceSettings"))
previous_throttle = performance.get_editor_property("bThrottleCPUWhenNotForeground")
performance.set_editor_property("bThrottleCPUWhenNotForeground", False)
try:
    suite = runpy.run_path(str(ROOT / "Tools/Weapons/Test-WeaponArms-Suite-PIE.py"), init_globals={
        "TESTS_OVERRIDE": globals().get("TESTS_OVERRIDE", [
            ("Test-PistolHolster-PIE.py", "EquipBlend/PistolHolsterPIE.json"),
            ("Test-PistolSwitch-PIE.py", "EquipBlend/PistolSwitchPIE.json"),
        ]),
        "REPORT_NAME": globals().get("REPORT_NAME", "EquipBlendSuitePIE.json"),
        "REUSE_CURRENT_LEVEL": True,
    })
except Exception:
    performance.set_editor_property("bThrottleCPUWhenNotForeground", previous_throttle)
    raise


def restore_performance(delta):
    if suite["REPORT"].get("passed") or suite["REPORT"].get("error"):
        performance.set_editor_property("bThrottleCPUWhenNotForeground", previous_throttle)
        unreal.unregister_slate_post_tick_callback(restore_handle)


restore_handle = unreal.register_slate_post_tick_callback(restore_performance)
