"""Focused draw/holster validation and regressions using the common PIE runner."""
import runpy
from pathlib import Path
runpy.run_path(str(Path(__file__).with_name("Test-WeaponArms-Suite-PIE.py")), init_globals={
    "TESTS_OVERRIDE": [
        ("Test-PistolHolster-PIE.py", "PistolHolsterPIE.json"),
        ("Test-PistolSwitch-PIE.py", "PistolSwitchPIE.json"),
        ("Test-Weapons-PIE.py", "WeaponsPIE.json"),
        ("Test-PistolFireRise-PIE.py", "PistolFireRisePIE.json"),
        ("Capture-PistolHolster-PIE.py", "PistolHolsterCapture.json"),
    ],
    "REPORT_NAME": "PistolHolsterSuitePIE.json",
})
