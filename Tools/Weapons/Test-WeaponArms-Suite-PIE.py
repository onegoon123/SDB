"""Run the arm-layer regressions and pose captures sequentially in one editor."""
import json
import runpy
import time
import traceback
from pathlib import Path
import unreal

ROOT = Path(unreal.Paths.project_dir()).resolve().parent
LEVEL = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
TESTS = globals().get("TESTS_OVERRIDE", [
    ("Test-PistolFireRise-PIE.py", "PistolFireRisePIE.json"),
    ("Test-RifleArmsLayer-PIE.py", "RifleArmsLayerPIE.json"),
    ("Test-WeaponMotion-PIE.py", "WeaponMotionPIE.json"),
    ("Test-PistolSwitch-PIE.py", "PistolSwitchPIE.json"),
    ("Capture-PistolPoses-PIE.py", "PistolPoseCapture.json"),
])
REPORT = {"passed": False, "stages": []}
STATE = {"index": int(globals().get("START_INDEX", 0)), "launched": False, "minimum_mtime": 0, "namespace": None}
START = time.monotonic()
unreal.EditorPythonScripting.set_keep_python_script_alive(True)


def tick(delta):
    try:
        if time.monotonic()-START > 420:
            raise TimeoutError("Weapon arms suite timed out")
        index = STATE["index"]
        if index >= len(TESTS):
            REPORT["passed"] = True
        elif not STATE["launched"]:
            if LEVEL.is_in_play_in_editor():
                return
            script, report = TESTS[index]
            STATE["minimum_mtime"] = time.time_ns()
            unreal.log("SDB_ARMS_SUITE_START: " + script)
            (ROOT / ".setup" / report).parent.mkdir(parents=True, exist_ok=True)
            STATE["namespace"] = runpy.run_path(str(ROOT / "Tools" / "Weapons" / script),
                init_globals={"REUSE_CURRENT_LEVEL": globals().get("REUSE_CURRENT_LEVEL", False),
                    "REPORT_PATH_OVERRIDE": str(ROOT / ".setup" / report)})
            STATE["launched"] = True
            return
        else:
            script, report = TESTS[index]
            path = ROOT / ".setup" / report
            if not path.exists() or path.stat().st_mtime_ns < STATE["minimum_mtime"] or LEVEL.is_in_play_in_editor():
                return
            result = json.loads(path.read_text(encoding="utf-8"))
            REPORT["stages"].append({"script": script, "passed": result["passed"], "checks": len(result.get("checks", []))})
            if not result["passed"]:
                raise AssertionError(script + ": " + result.get("error", "failed"))
            STATE["index"] += 1
            STATE["launched"] = False
            return
    except Exception:
        REPORT["error"] = traceback.format_exc()
        unreal.log_error(REPORT["error"])
    unreal.unregister_slate_post_tick_callback(HANDLE)
    (ROOT / ".setup" / globals().get("REPORT_NAME", "WeaponArmsSuitePIE.json")).write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    unreal.log("SDB_ARMS_SUITE_DONE: " + str(REPORT["passed"]))


if LEVEL.is_in_play_in_editor():
    raise RuntimeError("Stop PIE before running the weapon arms suite")
HANDLE = unreal.register_slate_post_tick_callback(tick)
