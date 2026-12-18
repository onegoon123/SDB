"""Refit the existing entry curves and root track without changing the vehicle or seat placement."""

import json
import runpy
from pathlib import Path

import unreal as u


TOOLS = Path(__file__).resolve().parent
MEASURE = runpy.run_path(str(TOOLS / "Measure-VehicleBoarding.py"))
FIT_LIMB = runpy.run_path(str(TOOLS / "Setup-VehicleRiders.py"))["fit_limb"]
ASSETS = u.EditorAssetLibrary
ANIM = u.AnimationLibrary
MATH = u.MathLibrary
V = u.Vector
TAG = "SDBBoardingClearance"
# Door open/hold timings, two temporary root offsets in chassis space, and optional limb targets.
PROFILES = {
    "Sedan": {
        "driver": dict(door=(0.2, 0.35, 0.61, 0.83, 62), root=((0, 14, 18), (6, 0, 6)),
                          limbs={"leg_l": (7, -7, 7), "leg_r": (7, 0, 7)}),
        "passenger": dict(door=(0.2, 0.35, 0.61, 0.83, 62), root=((0, 0, 24), (12, 0, 6)),
                          limbs={"leg_r": (0, 0, 7), "leg_l": (0, 0, 7)}),
    },
    "SportSedan": {
        "driver": dict(door=(0.2, 0.35, 0.61, 0.83, 62), root=((0, -7, -6), (0, 0, 0))),
        "passenger": dict(door=(0.2, 0.35, 0.61, 0.83, 62), root=((0, 6, 0), (12, 0, 6))),
    },
    "Pickup": {
        "driver": dict(door=(0.2, 0.35, 0.61, 0.83, 62), root=((-6, -14, 24), (0, 0, 6)),
                          limbs={"leg_r": (14, 0, 0)}),
        "passenger": dict(door=(0.2, 0.35, 0.85, 0.99, 62), root=((0, 6, 12), (0, 14, 12))),
    },
    "CompactVan": {
        "driver": dict(door=(0.2, 0.35, 0.85, 0.99, 74), root=((0, -6, 12), (0, 0, 0)),
                          limbs={"leg_r": (14, 0, 0)}),
        "passenger": dict(door=(0.2, 0.35, 0.61, 0.83, 85), root=((-6, -14, 24), (0, 0, 0))),
    },
    "Coupe": {
        "driver": dict(door=(0.2, 0.35, 0.71, 0.93, 74), root=((-12, -6, 12), (6, -6, 0))),
        "passenger": dict(door=(0.2, 0.35, 0.85, 0.99, 74), root=((-6, -6, 24), (-6, 0, 0))),
    },
    "SportsCar": {
        "driver": dict(door=(0.2, 0.35, 0.85, 0.99, 74), root=((-24, -6, 6), (-6, 14, 0)),
                          limbs={"leg_r": (-14, -7, 14)}),
        "passenger": dict(door=(0.165, 0.315, 0.69, 0.91, 74), root=((-24, 0, 0), (0, 6, 6)),
                          limbs={"leg_l": (0, 0, 7), "leg_r": (0, -7, 7)}),
    },
    "Hatchback": {
        "driver": dict(door=(0.2, 0.35, 0.71, 0.93, 85), root=((-24, -6, 6), (-12, 0, 0)),
                          limbs={"leg_l": (0, 0, 7), "leg_r": (14, 7, 0)}),
        "passenger": dict(door=(0.2, 0.35, 0.71, 0.93, 85), root=((-24, 14, 6), (-12, -6, 0)),
                          limbs={"leg_r": (7, -7, 14), "leg_l": (-7, 0, 7)}),
    },
    "TractorTruck": {
        "driver": dict(door=(0.2, 0.35, 0.71, 0.93, 91), root=((-12, -14, 18), (-24, -14, -24)),
                          limbs={"leg_r": (-14, 0, 7), "arm_r": (-14, 0, 0)}),
        "passenger": dict(door=(0.165, 0.315, 0.69, 0.91, 91), root=((-12, 0, 24), (-24, 6, 0)),
                          limbs={"leg_l": (-14, 0, -14), "leg_r": (7, 0, 0)}),
    },
    "DeliveryVan": {
        "driver": dict(door=(0.165, 0.315, 0.77, 0.99, 85), root=((0, -14, 24), (0, 0, 0)),
                          limbs={"leg_r": (-14, 0, 0)}),
        "passenger": dict(door=(0.2, 0.35, 0.61, 0.83, 91), root=((-18, 0, 18), (-6, 0, 24)),
                          limbs={"leg_l": (-14, 0, 7)}),
    },
    "CityBus": {
        "driver": dict(door=(0.165, 0.385, 0.85, 0.99, 62), root=((6, -6, 24), (0, -14, 6))),
        "passenger": dict(door=(0.165, 0.385, 0.85, 0.99, 62), root=((-36, -6, 18), (12, -14, 24)),
                          limbs={"leg_l": (-14, 0, 0), "leg_r": (-7, 0, 0)}),
    },
    "HeavyTruck": {
        "driver": dict(door=(0.2, 0.35, 0.61, 0.83, 74), root=((-12, -14, 12), (-24, -14, 12)),
                          limbs={"leg_l": (-14, 0, 0), "leg_r": (-7, 0, 0)}),
        "passenger": dict(door=(0.2, 0.35, 0.61, 0.83, 74), root=((-24, 0, 24), (-12, 0, 24)),
                          limbs={"leg_l": (-14, 0, -14), "leg_r": (-7, 0, 0)}),
    },
    "PoliceSedan": {
        "driver": dict(door=(0.2, 0.35, 0.61, 0.83, 62), root=((0, -14, 0), (0, 0, -6))),
        "passenger": dict(door=(0.2, 0.35, 0.61, 0.83, 62), root=((0, 0, 0), (0, 0, 6))),
    },
    "Taxi": {
        "driver": dict(door=(0.2, 0.35, 0.61, 0.83, 62), root=((0, -14, 0), (0, 0, -6))),
        "passenger": dict(door=(0.2, 0.35, 0.61, 0.83, 62), root=((0, 0, 0), (0, 0, 6))),
    },
}
LIMBS = {
    **{f"arm_{side}": (f"clavicle_{side}", f"upperarm_{side}", f"lowerarm_{side}", f"hand_{side}")
       for side in ("l", "r")},
    **{f"leg_{side}": ("pelvis", f"thigh_{side}", f"calf_{side}", f"foot_{side}")
       for side in ("l", "r")},
}


def ease(alpha, start, end):
    t = max(0.0, min(1.0, (alpha - start) / (end - start)))
    return t * t * (3 - 2 * t)


def door_angle(original, alpha, profile):
    opening, opened, closing, closed, degrees = profile
    wider = degrees * ease(alpha, opening, opened) * (1.0 - ease(alpha, closing, closed))
    return max(original, wider)


def root_offset(alpha, positions, correction):
    across, settling = correction
    first = ease(alpha, 0.29, 0.52) * (1.0 - ease(alpha, 0.60, 0.81))
    second = ease(alpha, 0.48, 0.66) * (1.0 - ease(alpha, 0.75, 0.91))
    shift = V(*across) * first + V(*settling) * second
    # Leave an already grounded foot at least as high as it was in the source clip.
    lowest_foot = min(positions[name].z for name in ("foot_l", "foot_r", "ball_l", "ball_r"))
    return V(shift.x, shift.y, max(shift.z, min(0.0, 1.5 - lowest_foot)))


def limb_offset(name, alpha, positions, correction):
    weight = ease(alpha, 0.32, 0.53) * (1.0 - ease(alpha, 0.73, 0.90))
    if name.startswith("leg"):
        foot = positions[LIMBS[name][-1]]
        weight *= ease(foot.z, 7.0, 21.0)
    return V(*correction) * weight


def replace_door_keys(clip, curve, times, values):
    # Entry curves and bone tracks can have different sample rates. Replace the
    # whole curve so original keys cannot close the door between fitted keys.
    ANIM.remove_curve(clip, curve, False)
    ANIM.add_curve(clip, curve, u.RawCurveTrackTypes.RCT_FLOAT, False)
    ANIM.add_float_curve_keys(clip, curve, times, values)


def fit_clip(clip, origin, shared, side, profile):
    fingerprint = json.dumps(profile, separators=(",", ":"))
    previous_fit = ASSETS.get_metadata_tag(clip, TAG)
    if previous_fit:
        if previous_fit != fingerprint:
            raise RuntimeError(f"{clip.get_name()}: clearance profile changed on a fitted clip.")
        return

    frames = clip.get_editor_property("data_model_interface").get_number_of_keys()
    duration = clip.get_play_length()
    curve = MEASURE["CURVES"][1 if shared or side == "passenger" else 0]
    samples = MEASURE["clip_frames"](clip, origin, shared, frames)
    root_keys = [] if any(axis for vector in profile["root"] for axis in vector) else None
    limb_profiles = profile.get("limbs", {})
    limb_keys = {bone: [] for name in limb_profiles for bone in LIMBS[name][1:]}
    pose_options = u.AnimPoseEvaluationOptions()
    door_keys = []
    for alpha, positions, angles in samples:
        if root_keys is not None:
            root = ANIM.get_bone_pose_for_time(clip, "root", alpha * duration, False)
            root.translation += MATH.inverse_transform_direction(origin, root_offset(alpha, positions, profile["root"]))
            root_keys.append(root)
        if limb_profiles:
            pose = u.AnimPoseExtensions.get_anim_pose_at_time(clip, alpha * duration, pose_options)

            def component(bone):
                return u.AnimPoseExtensions.get_bone_pose(pose, bone, u.AnimPoseSpaces.WORLD)

            for name, correction in limb_profiles.items():
                chain = LIMBS[name]
                shift = limb_offset(name, alpha, positions, correction)
                if shift.length() > 0.01:
                    keys = FIT_LIMB(pose, component, chain, MATH.inverse_transform_direction(origin, shift))
                else:
                    keys = [u.AnimPoseExtensions.get_bone_pose(pose, bone, u.AnimPoseSpaces.LOCAL) for bone in chain[1:]]
                for bone, key in zip(chain[1:], keys):
                    limb_keys[bone].append(key)
        existing = abs(angles[1 if shared or side == "passenger" else 0])
        door_keys.append(door_angle(existing, alpha, profile["door"]))

    clip.modify()
    controller = clip.get_editor_property("controller")
    controller.open_bracket("Clear the boarding door and sill", False)
    try:
        tracks = dict(limb_keys)
        if root_keys is not None:
            tracks["root"] = root_keys
        existing_tracks = set(map(str, ANIM.get_animation_track_names(clip)))
        for bone, keys in tracks.items():
            if bone not in existing_tracks:
                controller.add_bone_track(bone, False)
            if not controller.set_bone_track_keys(bone, [key.translation for key in keys],
                                                  [key.rotation for key in keys],
                                                  [key.scale3d for key in keys], False):
                raise RuntimeError(f"Could not update {bone} on {clip.get_name()}")
        replace_door_keys(clip, curve, [alpha * duration for alpha, _, _ in samples], door_keys)
    finally:
        controller.close_bracket(False)
    ASSETS.set_metadata_tag(clip, TAG, fingerprint)
    if not ASSETS.save_loaded_asset(clip, False):
        raise RuntimeError(f"Could not save {clip.get_name()}")


def apply_profiles(profiles=PROFILES):
    editor = u.get_editor_subsystem(u.UnrealEditorSubsystem)
    level = u.get_editor_subsystem(u.LevelEditorSubsystem)
    if level.is_in_play_in_editor():
        raise RuntimeError("Stop PIE before fitting boarding clips.")
    world = editor.get_editor_world()
    if not world or world.get_path_name().split(".", 1)[0] != "/Game/Maps/L_SDB_Integration":
        raise RuntimeError("Open the integration map before fitting boarding clips.")
    dirty = {package.get_name() for package in u.EditorLoadingAndSavingUtils.get_dirty_content_packages()}
    pending = []
    found = set()
    paths = set()
    for actor in u.GameplayStatics.get_all_actors_of_class(world, u.SDBDrivableVehicle):
        tag, = [str(tag) for tag in actor.tags if str(tag).startswith("SDB.Drivable")]
        name = tag.removeprefix("SDB.Drivable")
        if name not in profiles:
            continue
        if name in found:
            raise RuntimeError(f"More than one placed vehicle is tagged {tag}.")
        found.add(name)
        for side, clip_field, origin_field in (
                ("driver", "enter_animation", "driver_animation_origin"),
                ("passenger", "passenger_enter_animation", "passenger_animation_origin")):
            clip = actor.get_editor_property(clip_field)
            path = clip.get_path_name().split(".", 1)[0]
            if path in paths:
                raise RuntimeError(f"More than one seat uses {path}.")
            if path in dirty:
                raise RuntimeError(f"Save pending animation edits first: {clip.get_path_name()}")
            paths.add(path)
            profile = profiles[name][side]
            saved_fit = ASSETS.get_metadata_tag(clip, TAG)
            if saved_fit and saved_fit != json.dumps(profile, separators=(",", ":")):
                raise RuntimeError(f"{clip.get_name()}: clearance profile changed on a fitted clip.")
            pending.append((clip, actor.get_editor_property(origin_field), name == "CityBus", side,
                            profile))
    if found != set(profiles):
        raise RuntimeError(f"Missing placed vehicles: {sorted(set(profiles) - found)}")
    for args in pending:
        fit_clip(*args)
    u.log("SDB_BOARDING_CLEARANCE_SAVED")


if __name__ == "__main__":
    apply_profiles()
