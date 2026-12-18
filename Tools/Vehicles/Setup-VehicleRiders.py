"""Fit the GASP seat animations to the City Sample sedan and import the driver bail-out."""
import math
from pathlib import Path
import runpy

import unreal as u

SETUP = runpy.run_path(str(Path(__file__).with_name("Setup-Vehicle.py")))
ASSET = SETUP["ASSET"]
ANIM = u.AnimationLibrary
MATH = u.MathLibrary
V = u.Vector
TAG = "SDBSedanRiderFit"
VERSION = "1"

# Time through the clip, forward/outward/up correction in cm, foot and hand alignment weights.
# Keep the standing pose at the interaction point, clear the B-pillar, then raise onto the seat cushion.
SITTING = (24, -3, 31, 1, 1)
STANDING = (0, 5, 0, 0, 0)
POSE_KEYS = {
    "enter": (
        (0, *STANDING), (0.29, *STANDING), (0.42, 23, 4, 0, 0, 0),
        (0.50, 32, 3, 3, 0, 0), (0.59, 30, -2, 18, 0.70, 0),
        (0.69, 24, -3, 31, 1, 0), (0.84, *SITTING), (1, *SITTING),
    ),
    "idle": ((0, *SITTING), (1, *SITTING)),
    "exit": (
        (0, *SITTING), (0.12, *SITTING), (0.25, 30, -2, 22, 0.8, 0),
        (0.34, 33, 3, 12, 0.4, 0), (0.43, 29, 5, 2, 0, 0),
        (0.62, 9, 5, 0, 0, 0), (0.83, *STANDING), (1, *STANDING),
    ),
    "jump": (
        (0, *SITTING), (0.055, 24, -3, 28, 0.7, 0),
        (0.105, 23, 4, 15, 0, 0), (0.20, 12, 23, 9, 0, 0),
        (0.29, 12, 23, 0, 0, 0), (1, 12, 23, 0, 0, 0),
    ),
}


def smoothstep(value):
    value = min(1.0, max(0.0, value))
    return value * value * (3 - 2 * value)


def corrections(keys, alpha):
    for start, end in zip(keys, keys[1:]):
        if alpha <= end[0]:
            blend = smoothstep((alpha - start[0]) / (end[0] - start[0]))
            return [a + (b - a) * blend for a, b in zip(start[1:], end[1:])]
    return keys[-1][1:]


def fit_limb(pose, component, names, target_offset):
    parent, upper, lower, end = (component(n) for n in names)
    upper_to_lower = lower.translation - upper.translation
    lower_to_end = end.translation - lower.translation
    upper_length, lower_length = upper_to_lower.length(), lower_to_end.length()
    reach = end.translation + target_offset - upper.translation
    direction = reach.normal()
    distance = min(max(reach.length(), abs(upper_length - lower_length) + 0.05),
                   upper_length + lower_length - 0.05)
    bend = (upper_to_lower - direction * upper_to_lower.dot(direction)).normal()
    along = (upper_length * upper_length - lower_length * lower_length + distance * distance) / (2 * distance)
    height = math.sqrt(max(0, upper_length * upper_length - along * along))
    new_upper = direction * along + bend * height
    new_lower = direction * distance - new_upper

    old_upper = upper.rotation
    upper.rotation = upper_to_lower.find_quat_between_vectors(new_upper) * upper.rotation
    lower.rotation = lower_to_end.find_quat_between_vectors(new_lower) * lower.rotation
    local = u.AnimPoseSpaces.LOCAL
    upper_local, lower_local, end_local = (u.AnimPoseExtensions.get_bone_pose(pose, n, local) for n in names[1:])
    upper_local.rotation = parent.rotation.inversed() * upper.rotation
    lower_local.rotation = upper.rotation.inversed() * lower.rotation
    end_local.rotation = lower.rotation.inversed() * end.rotation
    return upper_local, lower_local, end_local


def fit_clip(sequence, origin, kind, side):
    if ASSET.get_metadata_tag(sequence, TAG) == VERSION:
        return
    model = sequence.get_editor_property("data_model_interface")
    frames = model.get_number_of_keys()
    duration = sequence.get_play_length()
    controller = sequence.get_editor_property("controller")
    options = u.AnimPoseEvaluationOptions()
    tracks = {"root": []}
    legs = [("pelvis", f"thigh_{s}", f"calf_{s}", f"foot_{s}") for s in ("l", "r")]
    arms = []
    if side < 0:
        arms = [(f"clavicle_{s}", f"upperarm_{s}", f"lowerarm_{s}", f"hand_{s}") for s in ("l", "r")]
    for chain in legs + arms:
        tracks.update({name: [] for name in chain[1:]})

    for frame in range(frames):
        alpha = frame / (frames - 1)
        pose = u.AnimPoseExtensions.get_anim_pose_at_time(sequence, duration * alpha, options)

        def component(bone):
            return u.AnimPoseExtensions.get_bone_pose(pose, bone, u.AnimPoseSpaces.WORLD)

        dx, outward, dz, feet, hands = corrections(POSE_KEYS[kind], alpha)
        shift = V(dx, outward * side, dz)
        root = component("root")
        root.translation += MATH.inverse_transform_direction(origin, shift)
        tracks["root"].append(root)

        for chain in legs + arms:
            if chain in legs:
                foot = MATH.transform_location(origin, component(chain[-1]).translation)
                outside = smoothstep((foot.y * side - 65) / 45)
                # The support foot stays down until it crosses the sill.
                adjustment = V((6 - dx) * feet, 0, (5 - dz) * feet - dz * outside * (1 - feet))
            else:
                # Close the driver's grip onto the sedan's wheel after it leaves the door pull.
                adjustment = V(9, 0, -8) * hands
            if adjustment.length() > 0.01:
                locals_ = fit_limb(pose, component, chain, MATH.inverse_transform_direction(origin, adjustment))
            else:
                locals_ = [u.AnimPoseExtensions.get_bone_pose(pose, n, u.AnimPoseSpaces.LOCAL) for n in chain[1:]]
            for name, transform in zip(chain[1:], locals_):
                tracks[name].append(transform)

    original_tracks = set(map(str, ANIM.get_animation_track_names(sequence)))
    sequence.modify()
    controller.open_bracket("Fit rider to the SDB sedan", False)
    try:
        for name, keys in tracks.items():
            if name not in original_tracks:
                controller.add_bone_track(name, False)
            if not controller.set_bone_track_keys(name, [key.translation for key in keys],
                                                  [key.rotation for key in keys], [key.scale3d for key in keys], False):
                raise RuntimeError(f"Could not update {name} in {sequence.get_name()}")
    finally:
        controller.close_bracket(False)

    ASSET.set_metadata_tag(sequence, TAG, VERSION)
    SETUP["save"](sequence)


def add_jump_door_curve(sequence):
    source = SETUP["required"](SETUP["PACK"] + "/Animations/Jump/AS_Jump_from_the_Car_Sedan")
    bone, curve = "FDoor_L", "SDB_DriverDoorDegrees"
    curve_type = u.RawCurveTrackTypes.RCT_FLOAT
    if ANIM.does_curve_exist(sequence, curve, curve_type):
        return
    source_length = source.get_play_length()
    frames = round(source_length * 60)
    neutral = ANIM.get_bone_pose_for_time(source, bone, 0, False).rotation
    angles = []
    for frame in range(frames + 1):
        rotation = ANIM.get_bone_pose_for_time(source, bone, source_length * frame / frames, False).rotation
        dot = abs(neutral.x * rotation.x + neutral.y * rotation.y + neutral.z * rotation.z + neutral.w * rotation.w)
        angles.append(math.degrees(2 * math.acos(min(1, dot))))
    if max(angles) < 30:
        raise RuntimeError("The driver jump clip has no usable door motion")
    ANIM.add_curve(sequence, curve, curve_type)
    ANIM.add_float_curve_keys(sequence, curve, [sequence.get_play_length() * i / frames for i in range(frames + 1)], angles)
    SETUP["save"](sequence)


def setup_riders():
    level = u.get_editor_subsystem(u.LevelEditorSubsystem)
    if level.is_in_play_in_editor():
        raise RuntimeError("Stop PIE before fitting sedan animations")
    defaults = u.get_default_object(ASSET.load_blueprint_class(SETUP["VEHICLE"]))
    clips = SETUP["seat_clips"]()
    jump = SETUP["seat_clips"]({"jump_exit_animation": "Jump/AS_Jump_from_the_Car"})["jump_exit_animation"]
    driver = defaults.get_editor_property("driver_animation_origin")
    passenger = defaults.get_editor_property("passenger_animation_origin")
    for field, kind in (("enter_animation", "enter"), ("drive_animation", "idle"), ("exit_animation", "exit")):
        fit_clip(clips[field], driver, kind, -1)
    for field, kind in (("passenger_enter_animation", "enter"), ("passenger_idle_animation", "idle"),
                        ("passenger_exit_animation", "exit")):
        fit_clip(clips[field], passenger, kind, 1)
    fit_clip(jump, driver, "jump", -1)
    add_jump_door_curve(jump)
    u.log("SDB_VEHICLE_RIDERS_SAVED")


if __name__ == "__main__":
    setup_riders()
