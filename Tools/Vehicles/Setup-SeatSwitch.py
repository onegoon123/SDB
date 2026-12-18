"""Retarget only the right-to-left transfer. Leave the tuned boarding clips intact."""
from pathlib import Path
import runpy
import unreal

setup = runpy.run_path(str(Path(__file__).with_name("Setup-Vehicle.py")))
clip = setup["seat_clips"]({"passenger_to_driver": "SeatSwitching/AS_Switch_Passenger_To_Driver"})
unreal.log("SDB_SEAT_SWITCH_READY " + clip["passenger_to_driver"].get_path_name())
