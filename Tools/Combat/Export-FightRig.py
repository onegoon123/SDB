"""Export the project's reference pose for offline FBX retargeting."""
import json
from pathlib import Path
import unreal as u

folder = Path(u.Paths.project_saved_dir()).resolve().parents[1] / ".setup/Fight"
folder.mkdir(parents=True, exist_ok=True)
skeleton = u.load_asset("/Game/Characters/Mannequins/Meshes/SK_Mannequin")
pose = u.AnimPoseExtensions.get_reference_pose(skeleton)
rig = {}
for bone in skeleton.get_reference_pose().get_bone_names():
    t = u.AnimPoseExtensions.get_ref_bone_pose(pose, bone, u.AnimPoseSpaces.WORLD)
    p, q = t.translation, t.rotation
    rig[str(bone)] = [[p.x, p.y, p.z], [q.x, q.y, q.z, q.w]]
(folder / "rig.json").write_text(json.dumps(rig))
