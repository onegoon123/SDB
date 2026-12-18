"""Sample entry or exit poses against the rendered body, glass and doors."""

import json
import sys
from collections import Counter, defaultdict
from pathlib import Path

import unreal as u


MATH = u.MathLibrary
ANIM = u.AnimationLibrary
POSE = u.AnimPoseExtensions
V = u.Vector
CURVES = ("SDB_DriverDoorDegrees", "SDB_PassengerDoorDegrees")
SURFACES = ("SM_Frame", "SM_All_Trans", "DriverFrontDoor", "DriverFrontDoorGlass",
            "PassengerFrontDoor", "PassengerFrontDoorGlass")
SEGMENTS = (
    ("pelvis", "spine_03"), ("spine_03", "spine_05"), ("spine_05", "neck_01"), ("neck_01", "head"),
    *((a, b) for side in ("l", "r") for a, b in (
        ("spine_05", f"upperarm_{side}"), (f"upperarm_{side}", f"lowerarm_{side}"),
        (f"lowerarm_{side}", f"hand_{side}"), ("pelvis", f"thigh_{side}"),
        (f"thigh_{side}", f"calf_{side}"), (f"calf_{side}", f"foot_{side}"),
        (f"foot_{side}", f"ball_{side}"))),
)
BONE_NAMES = sorted({bone for segment in SEGMENTS for bone in segment})
TORSO = {"pelvis", "spine_03", "spine_05", "neck_01", "head"}


def relative(component, chassis):
    return MATH.make_relative_transform(component.get_world_transform(), chassis.get_world_transform())


class BoardingSurfaces:
    def __init__(self, actor):
        chassis = actor.get_component_by_class(u.SkeletalMeshComponent)
        parts = {part.get_name(): part for part in actor.get_components_by_class(u.StaticMeshComponent)}
        self.meshes = {}
        self.frames = {}
        self.glass_frames = {}
        for name in SURFACES:
            component = parts[name]
            mesh = u.new_object(u.DynamicMesh)
            lod = u.GeometryScriptMeshReadLOD(lod_type=u.GeometryScriptLODType.SOURCE_MODEL, lod_index=0)
            u.GeometryScript_AssetUtils.copy_mesh_from_static_mesh(
                component.get_editor_property("static_mesh"), mesh,
                u.GeometryScriptCopyMeshFromAssetOptions(), lod)
            if not mesh.get_triangle_count():
                raise RuntimeError(f"{actor.get_name()}: empty surface {name}")
            _, tree = mesh.build_bvh_for_mesh()
            self.meshes[name] = mesh, tree
            self.frames[name] = relative(component, chassis)
            if name.endswith("DoorGlass"):
                self.glass_frames[name] = relative(component, component.get_attach_parent())

    def posed_frames(self, angles):
        frames = dict(self.frames)
        for name, angle in zip(("DriverFrontDoor", "PassengerFrontDoor"), angles):
            hinge = u.Transform()
            hinge.translation = self.frames[name].translation
            hinge.scale3d = self.frames[name].scale3d
            hinge.rotation = u.Rotator(yaw=angle).quaternion()
            frames[name] = hinge
            glass = name + "Glass"
            frames[glass] = MATH.compose_transforms(self.glass_frames[glass], hinge)
        return frames

    def hits(self, previous, current, previous_frames, frames, names=SURFACES):
        for name in names:
            mesh, bvh = self.meshes[name]
            frame = frames[name]
            positions = {bone: MATH.inverse_transform_location(frame, point) for bone, point in current.items()}
            for start, finish in SEGMENTS:
                segment = f"{start}/{finish}"
                group = "torso" if start in TORSO and finish in TORSO else "limb"
                hit = segment_hit(mesh, bvh, positions[start], positions[finish])
                if hit is not None:
                    yield name, group, segment, MATH.transform_location(frame, hit)
            if previous is None:
                continue
            for bone in BONE_NAMES:
                before = MATH.inverse_transform_location(previous_frames[name], previous[bone])
                hit = segment_hit(mesh, bvh, before, positions[bone])
                if hit is not None:
                    yield name, "torso" if bone in TORSO else "limb", bone, MATH.transform_location(frame, hit)

    def release(self):
        for mesh, _ in self.meshes.values():
            mesh.reset()
        self.meshes.clear()


def segment_hit(mesh, tree, start, end):
    delta = end - start
    distance = delta.length()
    if distance < 0.3:
        return None
    options = u.GeometryScriptSpatialQueryOptions(max_distance=distance)
    _, hit, _ = mesh.find_nearest_ray_intersection_with_mesh(tree, start, delta, options)
    return hit.hit_position if hit.hit and hit.ray_parameter < distance else None


def clip_frames(clip, origin, shared_entrance, samples=61):
    options = u.AnimPoseEvaluationOptions()
    results = []
    for index in range(samples):
        alpha = index / (samples - 1)
        time = alpha * clip.get_play_length()
        pose = POSE.get_anim_pose_at_time(clip, time, options)
        positions = {name: MATH.transform_location(
            origin, POSE.get_bone_pose(pose, name, u.AnimPoseSpaces.WORLD).translation)
            for name in BONE_NAMES}
        a, b = [ANIM.get_float_value_at_time(clip, curve, time) if
                ANIM.does_curve_exist(clip, curve, u.RawCurveTrackTypes.RCT_FLOAT) else 0.0 for curve in CURVES]
        if shared_entrance:
            a = b = max(a, b)
        results.append((alpha, positions, (a, -b)))
    return results


def door_curve_peak(clip, curve):
    duration = clip.get_play_length()
    return max(ANIM.get_float_value_at_time(clip, curve, duration * index / 60) for index in range(61))


def measure_frames(surfaces, clip_samples):
    counts = Counter()
    details = defaultdict(dict)
    by_frame = []
    peak = 0.0
    previous = previous_frames = None
    for alpha, positions, angles in clip_samples:
        peak = max(peak, *map(abs, angles))
        frames = surfaces.posed_frames(angles)
        samples = []
        for name, group, bone, hit in surfaces.hits(previous, positions, previous_frames, frames):
            kind = "door" if "Door" in name else "body"
            category = f"{kind}_{group}"
            counts[category] += 1
            region = details[category].setdefault(bone, [0, alpha, alpha])
            region[0] += 1
            region[2] = alpha
            samples.append([name, group, bone, [round(v, 1) for v in (hit.x, hit.y, hit.z)]])
        if samples:
            by_frame.append([round(alpha, 3), round(max(map(abs, angles)), 1), samples])
        previous, previous_frames = positions, frames
    return {"peak_open_deg": round(peak, 2), "counts": dict(counts), "regions": details, "frames": by_frame}


def compare_clips():
    editor = u.get_editor_subsystem(u.UnrealEditorSubsystem)
    level = u.get_editor_subsystem(u.LevelEditorSubsystem)
    if level.is_in_play_in_editor():
        raise RuntimeError("Stop PIE before measuring the saved boarding clips.")
    world = editor.get_editor_world()
    actors = u.GameplayStatics.get_all_actors_of_class(world, u.SDBDrivableVehicle)
    requested = {arg.partition("=")[2] for arg in sys.argv if arg.startswith("--vehicle=")}
    phase = "exit" if "--exit" in sys.argv else "enter"
    name_prefix = "VehicleExitDoor" if phase == "exit" else "VehicleBoarding"
    suffix = "Baseline" if "--baseline" in sys.argv else "Clearance"
    output = Path(u.Paths.project_dir()).resolve().parent / ".setup" / f"{name_prefix}{suffix}.json"
    report = {}
    for actor in actors:
        tag, = [str(tag) for tag in actor.tags if str(tag).startswith("SDB.Drivable")]
        name = tag.removeprefix("SDB.Drivable")
        if requested and name not in requested:
            continue
        u.log(f"SDB_BOARDING_MEASURE: {name}")
        surfaces = BoardingSurfaces(actor)
        try:
            report[name] = {
                side: measure_frames(surfaces, clip_frames(
                    actor.get_editor_property(clip_field), actor.get_editor_property(origin_field), name == "CityBus"))
                for side, clip_field, origin_field in (
                    ("driver", f"{phase}_animation", "driver_animation_origin"),
                    ("passenger", f"passenger_{phase}_animation", "passenger_animation_origin"))
            }
        finally:
            surfaces.release()
        output.write_text(json.dumps(report, indent=2), encoding="utf-8")
    u.log(f"SDB_BOARDING_MEASURE_COMPLETE: {output}")


if __name__ == "__main__":
    compare_clips()
