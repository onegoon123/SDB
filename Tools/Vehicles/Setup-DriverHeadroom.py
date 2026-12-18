"""Bake driver headroom into the project clips after the door and sill pass. Run in the editor outside PIE."""
import math
from pathlib import Path
import runpy

import unreal as u

RIDERS = runpy.run_path(str(Path(__file__).with_name("Setup-VehicleRiders.py")))
V = u.Vector
M = u.MathLibrary
A = u.AnimPoseExtensions
TAG = "SDBDriverHeadroom"
# Vertical displacement in cm. Entry peaks cover the header and the subsequent
# bounce over the seat. Keep the seated correction through idle and the exit cut.
#                 crossing, settle, seated, exit duck
PROFILE = {
    "Sedan":       (26, 24,  4,  9),
    "SportSedan":  (15, 17,  7, 17),
    "Pickup":      (23, 30,  6, 10),
    "CompactVan":  (10, 16,  2,  7),
    "Coupe":       ( 8,  9,  0,  0),
    "SportsCar":   (34, 26, 16, 28),
    "Hatchback":   (27, 27, 17, 26),
    "PoliceSedan": (15, 17, 11, 21),
    "Taxi":        (15, 17, 11, 21),
    "CityBus":     (16,  9,  0,  0),
    "DeliveryVan": ( 0,  0,  0,  0),
}
LEGS = [("pelvis", "thigh_"+s, "calf_"+s, "foot_"+s) for s in "lr"]
ARMS = [("clavicle_"+s, "upperarm_"+s, "lowerarm_"+s, "hand_"+s) for s in "lr"]


# Shift forward off the headrests, and clear the sloping windscreen posts
# while rising from the low cars. Both values are in chassis centimetres.
SEATED_X = {"SportSedan": 10, "PoliceSedan": 10, "Taxi": 10}
EXIT_X = {"Hatchback": -24, "SportsCar": -21}


def adjustment(phase, t, profile):
    cross, settle, seat, out = profile
    if phase == "enter":
        return RIDERS["corrections"]([
            (0, 0, 0, 0), (.345, 0, 0, 0), (.535, cross, 1, 0),
            (.665, settle, 1, 0), (.76, (settle+seat)/2, .6, .45),
            (.88, seat, 0, 1), (1, seat, 0, 1)], t)
    if phase == "exit":
        return RIDERS["corrections"]([
            (0, seat, 0, 1), (.075, seat, 0, 1), (.205, out, .8, 0),
            (.30, out, .8, 0), (.46, 0, 0, 0), (1, 0, 0, 0)], t)
    return seat, 0, 1


# Chassis offsets for narrow openings and seat backs, keyed by normalized time.
CAB_OFFSETS = {
    ("CityBus", "enter"): [(0, 0, 0), (.30, 0, 0), (.49, -62, 0), (.69, -62, 0), (.88, 0, 0), (1, 0, 0)],
    ("CityBus", "exit"): [(0, 0, 0), (.12, 0, 0), (.30, -62, 0), (.43, -62, 0), (.64, 0, 0), (1, 0, 0)],
}
for vehicle, advance in (("Pickup", 7), ("DeliveryVan", 8)):
    CAB_OFFSETS[vehicle, "enter"] = [(0, 0, 0), (.45, 0, 0), (.64, advance, 0), (1, advance, 0)]
    CAB_OFFSETS[vehicle, "drive"] = [(0, advance, 0), (1, advance, 0)]
    CAB_OFFSETS[vehicle, "exit"] = [(0, advance, 0), (.19, advance, 0), (.35, 0, 0), (1, 0, 0)]


def tracks_for(clip, origin, phase, profile, offsets=None):
    name = clip.get_path_name().split("/")[3]
    count = clip.get_editor_property("data_model_interface").get_number_of_keys()
    options = u.AnimPoseEvaluationOptions()
    names = ["root"] + [b for chain in LEGS + ARMS for b in chain[1:]]
    if phase != "drive" and not offsets:
        names.extend(["neck_01", "head"])
    tracks = {b: [] for b in names}
    for i in range(count):
        t = i / (count - 1)
        pose = A.get_anim_pose_at_time(clip, clip.get_play_length() * t, options)

        def component(bone):
            return A.get_bone_pose(pose, bone, u.AnimPoseSpaces.WORLD)

        keys = {b: A.get_bone_pose(pose, b, u.AnimPoseSpaces.LOCAL) for b in names}
        drop, duck, grip = adjustment(phase, t, profile)
        dx = SEATED_X.get(name, 0) * grip
        if phase == "exit":
            dx += EXIT_X.get(name, 0) * RIDERS["corrections"]([
                (0, 0), (.105, 0), (.215, 1), (.30, 1), (.46, 0), (1, 0)], t)[0]
        if offsets:
            dx, drop = RIDERS["corrections"](offsets, t)
            duck = 0
        shift = M.inverse_transform_direction(origin, V(dx, 0, -drop))
        keys["root"].translation += shift
        # Bend knees rather than pushing the feet through the road or footwell.
        # Once the hands take the wheel, keep their existing targets as well.
        # The bus has a front entrance. Carry the feet through the opening with the torso.
        for chain in ([] if offsets and name == "CityBus" else LEGS + ARMS):
            offset = shift * (-1.0 if chain in LEGS else -grip)
            if offset.length() > .01:
                fit = RIDERS["fit_limb"](pose, component, chain, offset)
                keys.update(zip(chain[1:], fit))
        if duck > .001:
            across = component("upperarm_r").translation - component("upperarm_l").translation
            forward = V(across.y, -across.x, 0).normal()
            for bone, degrees in (("neck_01", 18), ("head", 12)):
                # Apply the nod about the character's lateral axis even as he turns.
                q = component(bone).rotation
                delta = V(0, 0, 1).find_quat_between_vectors(
                    (V(0, 0, 1) + forward * math.tan(math.radians(degrees * duck))).normal())
                keys[bone].rotation = keys[bone].rotation * (q.inversed() * delta * q)
        for bone in names:
            tracks[bone].append(keys[bone])
    return tracks


def write(clip, tracks):
    clip.modify()
    controller = clip.get_editor_property("controller")
    existing = set(map(str, u.AnimationLibrary.get_animation_track_names(clip)))
    controller.open_bracket("Fit driver below door header", False)
    try:
        for bone, keys in tracks.items():
            if bone not in existing:
                controller.add_bone_track(bone, False)
            if not controller.set_bone_track_keys(bone, [k.translation for k in keys],
                                                  [k.rotation for k in keys], [k.scale3d for k in keys], False):
                raise RuntimeError(f"{clip.get_name()} / {bone}")
    finally:
        controller.close_bracket(False)


def plan():
    editor = u.get_editor_subsystem(u.UnrealEditorSubsystem)
    if editor.get_game_world():
        raise RuntimeError("Run outside PIE")
    dirty = {p.get_name() for p in u.EditorLoadingAndSavingUtils.get_dirty_content_packages()}
    jobs = []
    for name, profile in PROFILE.items():
        cls = u.EditorAssetLibrary.load_blueprint_class(f"/Game/Vehicles/{name}/BP_SDB{name}")
        car = u.get_default_object(cls)
        for phase in ("enter", "drive", "exit"):
            initial = any(profile) and (phase == "enter" or profile[2] != 0)
            if not initial and (name, phase) not in CAB_OFFSETS:
                continue
            clip = car.get_editor_property(phase+"_animation")
            path = clip.get_path_name().split(".")[0]
            if not path.startswith("/Game/Vehicles/"+name+"/Animations/") or path in dirty:
                raise RuntimeError(path)
            version = str((1, profile, SEATED_X.get(name, 0), EXIT_X.get(name, 0)))
            previous = u.EditorAssetLibrary.get_metadata_tag(clip, TAG)
            offsets = CAB_OFFSETS.get((name, phase))
            final = str((version, offsets)) if offsets else version
            if previous == final:
                continue
            if previous and previous != version:
                raise RuntimeError("Restore the pre-headroom animation before refitting " + path)
            jobs.append((clip, car.get_editor_property("driver_animation_origin"), phase, profile,
                         final, initial and not previous, offsets))
    return jobs


def apply():
    pending = plan()
    for clip, origin, phase, profile, version, initial, offsets in pending:
        if initial:
            write(clip, tracks_for(clip, origin, phase, profile))
        if offsets:
            write(clip, tracks_for(clip, origin, phase, profile, offsets))
        u.EditorAssetLibrary.set_metadata_tag(clip, TAG, version)
        if not u.EditorAssetLibrary.save_loaded_asset(clip, False):
            raise RuntimeError(clip.get_path_name())
    u.log(f"SDB_DRIVER_HEADROOM_SAVED: {len(pending)}")


if __name__ == "__main__":
    apply()

