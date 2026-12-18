"""Dedicated Hanbit editor session only. Exercise the actual three spawn paths in PIE."""

import json
import time
import traceback
from pathlib import Path

import unreal as u

ed = u.get_editor_subsystem(u.UnrealEditorSubsystem)
level = u.get_editor_subsystem(u.LevelEditorSubsystem)
g, V = u.GameplayStatics, u.Vector
root = Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir())).resolve().parent
out = root / ".setup/PoliceLooks"
out.mkdir(exist_ok=True, parents=True)
report = {"passed": False, "checks": []}


def save():
    (out / "result.json").write_text(json.dumps(report, indent=2), encoding="utf-8")


def check(ok, label):
    if not ok:
        raise AssertionError(label)
    u.log("PATROL " + label)
    report["checks"].append(label)
    save()


def until(fn, name, timeout=85):
    end = time.monotonic() + timeout
    while not fn():
        if time.monotonic() > end:
            raise TimeoutError(name)
        yield


def run():
    level.editor_request_begin_play()
    yield from until(ed.get_game_world, "world")
    world = ed.get_game_world()
    now = lambda: g.get_time_seconds(world)
    yield from until(lambda: now() > 5 and g.get_player_pawn(world, 0), "pawn", 150)
    pc = g.get_player_controller(world, 0)
    player = pc.get_controlled_pawn()
    wanted = pc.get_component_by_class(u.SDBWantedComponent)

    def wait(n):
        end = now() + n
        yield from until(lambda: now() > end, "clock")

    def cmd(s):
        u.SystemLibrary.execute_console_command(world, s, pc)

    groups = [
        "ViewDistance",
        "AntiAliasing",
        "Shadow",
        "GlobalIllumination",
        "Reflection",
        "PostProcess",
        "Texture",
        "Effects",
        "Foliage",
        "Shading",
        "Landscape",
    ]
    for key in groups:
        cmd("sg." + key + "Quality 2")
    for s in ("r.ScreenPercentage 75", "r.AntiAliasingMethod 4", "r.VSync 0", "t.MaxFPS 0"):
        cmd(s)
    report["high"] = [u.SystemLibrary.get_console_variable_int_value("sg." + key + "Quality") for key in groups]
    check(report["high"] == [2] * 11, "High")

    def npc(p):
        return p.get_component_by_class(u.SDBNPCComponent)

    def roster(role):
        return [
            p
            for p in g.get_all_actors_of_class(world, u.Pawn)
            if npc(p) and npc(p).get_editor_property("group") == role
        ]

    def ready(p):
        return npc(p).get_editor_property("appearance_ready")

    def describe(p):
        rig = p.get_component_by_class(u.PoseableMeshComponent)
        assert rig and not rig.is_visible(), p.get_name()
        errors = {}
        for bone in ("head", "neck_01", "spine_05", "calf_l", "lowerarm_l", "lowerarm_r", "hand_l", "hand_r"):
            i = rig.get_bone_index(bone)
            assert i >= 0
            fitted = rig.get_ref_pose_transform(i).translation.length()
            length = (rig.get_socket_location(bone) - rig.get_socket_location(rig.get_parent_bone(bone))).length()
            errors[bone] = abs(fitted - length)
        assert max(errors.values()) < 0.03, (p.get_name(), errors)
        meshes = []
        for c in p.get_components_by_class(u.SkeletalMeshComponent):
            sk = c.get_skeletal_mesh_asset()
            if sk and "/Mannequin" in sk.get_path_name() and "/MetaHumans/" not in sk.get_path_name():
                assert not c.is_visible(), p.get_name()
            if not sk or "/MetaHumans/" not in sk.get_path_name():
                continue
            assert c.is_visible(), p.get_name()
            meshes.append(
                [
                    sk.get_path_name(),
                    [m.get_name() for m in c.get_materials() if m]
                    + [str(s) for s in c.get_material_slot_names()],
                ]
            )
        return {"pawn": p.get_name(), "parts": meshes, "bone_length_error_cm": errors}

    def examine(label, people):
        entries = [describe(p) for p in people]
        report[label] = entries
        save()
        ids = []
        for info in entries:
            parts = info["parts"]
            # Body geometry is merged onto three garments. Buzz cut uses a scalp texture.
            assert len(parts) >= 5 and sum("body_shader_shader" in mats for _, mats in parts) >= 3, info["pawn"]
            assert any("Eyebrows" in m for _, mats in parts for m in mats), info["pawn"]
            face = [
                path
                for path, mats in parts
                if any("MI_Face" in mat or "head_lod" in mat.lower() for mat in mats)
            ]
            assert face and "/Residents/" in face[0], info["pawn"]
            ids.append(face[0])
            shirts = [path for path, mats in parts if "M_PatrolShirt" in mats]
            assert len(shirts) == int(label == "police")
            uniforms = [path for path, _ in parts if "MHCOL_Patrol_" in path]
            if label == "police":
                body = face[0].split("MHCOL_NPC_")[1][:2]
                assert len(uniforms) >= 3 and all("MHCOL_Patrol_" + body in path for path in uniforms)
            else:
                assert not uniforms
        report[label + "_ids"] = ids
        check(len(set(ids)) >= 2, label + " distinct faces and correct outfits")

    cmd("Summon /Script/Engine.CameraActor")
    cam = g.get_actor_of_class(world, u.CameraActor)

    def picture(p, label, back=False):
        if not cam:
            return
        pc.set_view_target_with_blend(cam, 0)
        for _ in range(16):
            if not u.SystemLibrary.is_valid(p):
                pc.set_view_target_with_blend(player, 0)
                return
            target = p.get_actor_location() + V(0, 0, 40)
            eye = target + p.get_actor_forward_vector() * (-122 if back else 122) + V(0, 0, 5)
            cam.set_actor_location_and_rotation(
                eye, u.MathLibrary.find_look_at_rotation(eye, target), False, True
            )
            yield
        dest = out / (label + str(time.time_ns()) + ".png")
        cmd("Shot -nosuffix filename=" + dest.as_posix())
        yield from until(dest.exists, "screenshot", 16)
        report[label + "_image"] = str(dest)
        pc.set_view_target_with_blend(player, 0)
        save()

    player.set_actor_location(V(-2125, -1140, 130), False, True)
    civilians = lambda: roster(u.SDBNPCGroup.CIVILIAN)
    yield from until(lambda: len(civilians()) >= 18, "street population", 120)
    yield from wait(3)
    check(all(ready(p) for p in civilians()), "all active civilians ready")
    report["drivers"] = sum(bool(p.get_attach_parent_actor()) for p in civilians())
    check(0 < report["drivers"] < len(civilians()), "drivers and walkers")
    examine("civilian", civilians())
    yield from wait(3)
    wanted.report_crime(u.SDBCrime.PUBLIC_GUNFIRE)
    officers = lambda: roster(u.SDBNPCGroup.POLICE)
    yield from until(lambda: len(officers()) >= 2, "two officers")
    # Slow only this isolated test while the editor streams the wardrobe and lines up the camera.
    g.set_global_time_dilation(world, 0.05)
    yield from until(lambda: len(officers()) >= 2 and all(ready(p) for p in officers()), "police", 160)
    crew = officers()[:2]
    report["initially_seated"] = [bool(p.get_attach_parent_actor()) for p in crew]
    examine("police", crew)
    g.set_global_time_dilation(world, 1.0)
    yield from until(lambda: all(not p.get_attach_parent_actor() for p in crew), "exit", 85)
    g.set_global_time_dilation(world, 0.02)
    check(all(ready(p) for p in crew), "officers on foot")
    examine("police", crew)
    yield from picture(crew[0], "front")
    yield from picture(crew[1], "back", True)
    g.set_global_time_dilation(world, 1.0)
    wanted.clear_wanted()
    yield from wait(1)
    data = json.loads((root / "Game/Content/Missions/Geumhwa/Mission.json").read_text(encoding="utf-8-sig"))
    frame = u.Transform(location=V(*data["club"]["origin"]), rotation=u.Rotator(yaw=data["club"]["yaw"]))
    for _ in range(2):
        player.set_actor_location(u.MathLibrary.transform_location(frame, V(-550, 1250, 108)), False, True)
        yield from wait(2)
        wp = u.get_world_subsystem(world, u.WorldPartitionSubsystem)
        yield from until(wp.is_all_streaming_completed, "streaming")
    members = lambda: roster(u.SDBNPCGroup.GANG)
    yield from until(lambda: len(members()) >= 2 and all(ready(p) for p in members()), "gang", 135)
    examine("gang", members()[:2])
    yield from picture(members()[0], "gang")
    report["passed"] = True
    check(True, "PIE PASS")


def tick(dt):
    try:
        next(scenario)
        return
    except StopIteration:
        pass
    except Exception:  # noqa: BLE001 - report any editor callback failure before closing test PIE
        report["error"] = traceback.format_exc()
        u.log_error(report["error"])
    save()
    u.unregister_slate_post_tick_callback(handle)
    if level.is_in_play_in_editor():
        level.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


assert (
    not level.is_in_play_in_editor()
    and ed.get_editor_world().get_package().get_name() == "/Game/Maps/L_SDB_HanbitOpenWorld"
)
u.EditorPythonScripting.set_keep_python_script_alive(True)
scenario = run()
handle = u.register_slate_post_tick_callback(tick)
