"""Import the matched carjacking performances without rewriting the fleet's tuned seat clips."""
from pathlib import Path
import runpy
import math
import unreal as u

setup = runpy.run_path(str(Path(__file__).with_name("Setup-Vehicle.py")))
lib = u.AnimationLibrary
for side, suffix, bone in (("Driver", "", "FDoor_L"), ("Passenger", "_Passenger", "FDoor_R")):
    base = "Jack_Vehicle/AS_Jack_Vehicle" + suffix
    clips = setup["seat_clips"]({"jack_" + role: base + "_" + role for role in ("Attacker", "Victim")})
    vehicle = setup["required"](setup["PACK"] + "/Animations/" + base + "_Sedan")
    attacker = clips["jack_Attacker"]
    length = attacker.get_play_length()
    if any(abs(a.get_play_length() - length) > .01 for a in (clips["jack_Victim"], vehicle)):
        raise RuntimeError("Mismatched carjacking performances")
    curve = "SDB_" + side + "DoorDegrees"
    if not lib.does_curve_exist(attacker, curve, u.RawCurveTrackTypes.RCT_FLOAT):
        samples = round(60 * length)
        angles = []
        closed = lib.get_bone_pose_for_time(vehicle, bone, 0, False).rotation
        for i in range(samples + 1):
            q = lib.get_bone_pose_for_time(vehicle, bone, vehicle.get_play_length() * i / samples, False).rotation
            dot = abs(closed.x*q.x + closed.y*q.y + closed.z*q.z + closed.w*q.w)
            angles.append(math.degrees(2 * math.acos(min(1, dot))))
        assert max(angles) > 30, angles
        assert max(angles[0], angles[-1]) < .5, side
        attacker.modify()
        lib.add_curve(attacker, curve, u.RawCurveTrackTypes.RCT_FLOAT)
        lib.add_float_curve_keys(attacker, curve, [length*i/samples for i in range(samples+1)], angles)
        setup["save"](attacker)

# During right-side takeovers the only occupant starts behind the wheel.
setup["seat_clips"]({"jack_cross": "SeatSwitching/AS_Switch_Driver_To_Passenger"})
u.log("SDB_CARJACK_READY")
