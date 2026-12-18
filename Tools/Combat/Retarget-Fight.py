"""Offline, Python 3.12 + ufbx 0.0.5, numpy, scipy. Pass directory containing the Mixamo FBXs."""
import json
from pathlib import Path
import sys
import numpy as np
from scipy.spatial.transform import Rotation as Rot
import ufbx

work = Path(__file__).resolve().parents[2] / ".setup/Fight"
source = Path(sys.argv[1])
basis = np.eye(3)[[0, 2, 1]]  # Mixamo +Z forward, Y up to mannequin +Y forward, Z up


def sample(path):
    scene = ufbx.load_file(str(path))
    nodes = list(scene.nodes)
    anim = scene.anim
    times = np.linspace(anim.time_begin, anim.time_end, round((anim.time_end - anim.time_begin)*30)+1)
    world, pos, delta = {}, {}, {}
    for node in nodes:
        name = node.name.split(":")[-1]
        keys = [node.evaluate_transform(anim, t) for t in times]
        parent = node.parent.name.split(":")[-1] if node.parent else None
        local = Rot.from_quat([k.rotation for k in keys])
        offset = np.array([k.translation for k in keys])
        if parent is None:
            world[name], pos[name] = local, offset
        else:
            world[name] = world[parent] * local
            pos[name] = pos[parent] + world[parent].apply(offset)
        rest = Rot.from_matrix(np.array(node.node_to_world[:3]).T)
        delta[name] = Rot.from_matrix(basis @ (world[name] * rest.inv()).as_matrix() @ basis)
    return delta, {k: v @ basis for k, v in pos.items()}


clips = {
    "Jab": ("Punching", 3, 23), "Cross": ("Punching (1)", 7, 29),
    "Hook": ("Hook Punch", 15, 54), "Kick": ("Kicking (3)", 4, 39),
    "Guard": ("Block", 51, 60), "Dodge": ("Dodging", 0, 21),
    "Hit": ("Receive Punch To The Face", 0, 32), "Idle": ("Bouncing Fight Idle", 0, 89),
    "Straight": ("Cross Punch", 17, 49), "Uppercut": ("Uppercut Jab", 7, 36),
    "LeftHook": ("Hook Punch", 15, 54, True),
    "FrontKick": ("Kicking", 15, 54), "Sweep": ("Leg Sweep (1)", 12, 44),
    "RightRoundhouse": ("Roundhouse Kick (1)", 12, 59),
    "LeftRoundhouse": ("Roundhouse Kick (1)", 12, 59, True),
}


def unit(v):
    return v / np.linalg.norm(v)


def frame(x, y):
    z = unit(np.cross(x, y))
    return Rot.from_matrix(np.column_stack((unit(x), np.cross(z, unit(x)), z)))


def retarget(file, begin, end, mirror=False):
    d, positions = sample(source / (file+".fbx"))
    if mirror:
        # Reflect the motion before fitting the asymmetric mannequin reference bones.
        reflect = np.diag([-1, 1, 1])

        def opposite(name):
            if name.startswith("Left"):
                return "Right" + name[4:]
            if name.startswith("Right"):
                return "Left" + name[5:]
            return name

        d = {opposite(k): Rot.from_matrix(reflect @ r.as_matrix() @ reflect) for k, r in d.items()}
        positions["Hips"] = positions["Hips"] @ reflect
    ref = json.loads((work/"rig.json").read_text())
    p = {k: np.array(v[0]) for k, v in ref.items()}
    q = {k: Rot.from_quat(v[1]) for k, v in ref.items()}
    changes = {"root": Rot.identity()}
    offsets = {"root": np.zeros_like(positions["Hips"])}
    tracks = {}

    def bind(bone, parent, key, adjustment=Rot.identity()):
        change = d[key] * adjustment
        changes[bone] = change
        offsets[bone] = offsets[parent] + changes[parent].apply(p[bone] - p[parent])
        local = (changes[parent] * q[parent]).inv() * change * q[bone]
        tracks[bone] = local.as_quat()[begin:end+1].tolist()

    bind("pelvis", "root", "Hips")
    parent = "pelvis"
    for i, key in enumerate(["Spine", "Spine", "Spine1", "Spine2", "Spine2"], 1):
        name = f"spine_0{i}"
        bind(name, parent, key)
        parent = name
    bind("neck_01", parent, "Neck")
    bind("neck_02", "neck_01", "Neck")
    bind("head", "neck_02", "Head")
    ground = []
    for side, suffix, sign in [("Left", "_l", 1), ("Right", "_r", -1)]:
        def bone(name):
            return name+suffix

        def vector(start, end):
            return p[bone(end)] - p[bone(start)]

        # Straighten the mannequin's bent A-pose before applying world-space motion.
        t_pose = frame([sign, 0, 0], [0, 1, 0])
        upper = vector("upperarm", "lowerarm")
        lower = vector("lowerarm", "hand")
        hand = t_pose * frame(vector("hand", "middle_01"), vector("pinky_01", "index_01")).inv()
        bind(bone("clavicle"), "spine_05", side+"Shoulder")
        bind(bone("upperarm"), bone("clavicle"), side+"Arm", t_pose * frame(upper, lower).inv())
        bind(bone("lowerarm"), bone("upperarm"), side+"ForeArm", t_pose * frame(lower, -upper).inv())
        bind(bone("hand"), bone("lowerarm"), side+"Hand", hand)
        for finger in ["index", "middle", "ring", "pinky", "thumb"]:
            parent = bone("hand")
            for i in range(1, 4):
                name = bone(f"{finger}_0{i}")
                # The four metacarpals stay in reference pose under the hand.
                if i == 1 and finger != "thumb":
                    parent = bone(finger+"_metacarpal")
                    changes[parent] = changes[bone("hand")]
                    offsets[parent] = offsets[bone("hand")] + changes[parent].apply(p[parent]-p[bone("hand")])
                adjust = hand
                if finger != "thumb":
                    ray = q[name].apply([sign, 0, 0])
                    adjust = t_pose * frame(ray, vector("pinky_01", "index_01")).inv()
                bind(name, parent, side+"Hand"+finger.title()+str(i), adjust)
                parent = name
        bind(bone("thigh"), "pelvis", side+"UpLeg")
        bind(bone("calf"), bone("thigh"), side+"Leg")
        bind(bone("foot"), bone("calf"), side+"Foot")
        bind(bone("ball"), bone("foot"), side+"ToeBase")
        for joint in ["foot", "ball"]:
            ground.append(offsets[bone(joint)][:, 2] - p[bone(joint)][2])
    # Keep the support foot planted vertically. Horizontal travel belongs to Mover.
    pelvis = positions["Hips"].copy()
    pelvis[:, :2] -= pelvis[begin, :2].copy()
    pelvis[:, :2] = np.clip(pelvis[:, :2], -18, 18)
    pelvis[:, 2] = p["pelvis"][2] - np.min(ground, axis=0)
    return {"tracks": tracks, "pelvis": pelvis[begin:end+1].tolist()}


if __name__ == "__main__":
    # Optional clip names limit the subsequent editor bake to those assets.
    result = {name: retarget(*clips[name]) for name in (sys.argv[2:] or clips)}
    (work / "tracks.json").write_text(json.dumps(result))
