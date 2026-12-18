"""Rendered L_SDB_Integration PIE. -SDBFitBaseline archives the uncorrected run."""
import json
import math
from pathlib import Path
import runpy
import time
import traceback
import unreal as u

ed = u.get_editor_subsystem(u.UnrealEditorSubsystem)
level = u.get_editor_subsystem(u.LevelEditorSubsystem)
root = Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir())).resolve().parent
baseline = "-sdbfitbaseline" in u.SystemLibrary.get_command_line().lower()
out = root / ".setup" / ("BodyBefore" if baseline else "BodyAfter") / "PIE"
out.mkdir(parents=True, exist_ok=True)
report = {"passed": False}
g, V = u.GameplayStatics, u.Vector
bones = ["root", "pelvis", "spine_05", "head"] + [
    bone+"_"+side for side in "lr" for bone in
    ("upperarm", "lowerarm", "hand", "index_02", "thigh", "calf", "foot", "ball")]
clips = {
    "idle": "Idle/M_Relaxed_Stand_Idle_Loop",
    "walk": "Walk/M_Relaxed_Walk_Loop_F",
    "run": "Run/M_Relaxed_Run_Loop_F",
    "aim": "/Game/Weapons/Pistol/Animations/SDB_MM_Pistol_Idle_ADS",
    "drive": None,
}


def frames(n):
    for _ in range(n):
        yield


def run():
    assert not ed.get_game_world() and ed.get_editor_world().get_package().get_name() == "/Game/Maps/L_SDB_Integration"
    high = runpy.run_path(str(root / "Tools/World/HanbitCity/P75/Quality.py"))["high"]
    high(ed.get_editor_world())
    runpy.run_path(str(root/"Tools/Core/Check-Editor.py"))
    u.SystemLibrary.execute_console_command(ed.get_editor_world(), "LevelEditor.ToggleImmersive")
    until = time.monotonic()+2
    while time.monotonic() < until:
        yield
    level.editor_request_begin_play()
    while not (game := ed.get_game_world()) or g.get_time_seconds(game) < 1:
        yield
    report["quality"] = high(game)
    pc = g.get_player_controller(game, 0)
    cmd = lambda s: u.SystemLibrary.execute_console_command(game, s, pc)
    cmd("DisableAllScreenMessages")
    cmd("summon /Script/Engine.CameraActor")
    yield
    camera = g.get_actor_of_class(game, u.CameraActor)
    center = V(-2250, -870, 95)
    eye = center+V(0, 560, 33)
    camera.set_actor_location_and_rotation(eye, u.MathLibrary.find_look_at_rotation(eye,center), False, True)
    pc.set_view_target_with_blend(camera, 0.)
    def sample(c):
        origin = c.get_owner().get_actor_location()
        return {b: [round(i,4) for i in (c.get_socket_location(b)-origin).to_tuple()] for b in bones}

    def lineup(variant, animations, prefix=""):
        cmd("sdb.Test.NPCBodies "+variant)
        yield from frames(6)
        actors = sorted(g.get_all_actors_with_tag(game, "SDB.Test.Body"), key=lambda a: a.get_actor_location().x)
        assert len(actors) == 8
        group = {}
        for a in actors:
            src = a.root_component
            fit = a.get_component_by_class(u.PoseableMeshComponent)
            assert fit
            mesh = next(c.get_skeletal_mesh_asset() for c in a.get_components_by_class(u.SkeletalMeshComponent)
                        if c.get_skeletal_mesh_asset() and "MHCOL_NPC_" in c.get_skeletal_mesh_asset().get_path_name())
            name = mesh.get_path_name().split("MHCOL_NPC_")[1][:2]
            group[name] = (src, fit)
        assert len(group) == 8
        u.log("FIT_TEST loaded "+str(list(group)))

        for label, path in animations.items():
            key = prefix+label
            cmd("sdb.Test.NPCBodies "+label)
            if path:
                asset = u.load_asset(path if path.startswith("/") else "/Game/Characters/UEFN_Mannequin/Animations/"+path)
                assert asset
                for src, fit in group.values():
                    src.play_animation(asset, True)
                    src.set_play_rate(0.)
            yield from frames(15)
            samples = []
            count = 16 if label in ("walk","run") else 1
            for i in range(count):
                if path:
                    for src, fit in group.values():
                        src.set_position(asset.get_play_length()*i/count, False)
                yield from frames(4)
                poses = {k: [sample(src), sample(fit)] for k,(src,fit) in group.items()}
                samples.append(poses)
                if i == (3 if count>1 else 0):
                    yield from frames(10)
                    cmd("Shot -nosuffix filename="+(out/(key+".png")).as_posix())
                    yield from frames(5)
            (out/(key+".json")).write_text(json.dumps(samples))
            u.log("FIT_TEST "+key)
            report[key] = len(samples)
            if label == "idle" and not baseline:
                # Reuse each source rig's actual idle clip. Allow the full .28 s raise to settle.
                cmd("sdb.Test.NPCBodies raise")
                until = g.get_time_seconds(game) + .43
                while g.get_time_seconds(game) < until:
                    yield
                yield from frames(3)
                poses = {k: [sample(src), sample(fit)] for k,(src,fit) in group.items()}
                check = prefix+"raise"
                (out/(check+".json")).write_text(json.dumps(poses))
                cmd("Shot -nosuffix filename="+(out/(check+".png")).as_posix())
                yield from frames(5)
                worst = 0.
                for shape, pair in poses.items():
                    for body in pair:
                        for side in "lr":
                            elbow, wrist, finger = [body[k+"_"+side] for k in ("lowerarm","hand","index_02")]
                            fore = [w-e for w,e in zip(wrist,elbow)]
                            palm = [f-w for f,w in zip(finger,wrist)]
                            cosine = sum(a*b for a,b in zip(fore,palm))/(math.hypot(*fore)*math.hypot(*palm))
                            angle = math.degrees(math.acos(max(-1., min(1., cosine))))
                            worst = max(worst, angle)
                            assert wrist[2] > body["head"][2]-6 and palm[2] > 0 and angle < 55, (check,shape,side,angle,body)
                report[check+"_max_bend_deg"] = round(worst,2)

    yield from lineup("create", clips)
    path = "/Game/Vehicles/CarInteractAnimVol1/Demo/Characters/Mannequins/Animations/"
    for rig, name in (("Manny", "MM"), ("Quinn", "MF")):
        base = path+rig+"/"+name+"_"
        yield from lineup(rig.lower(), {"idle": base+"Idle", "walk": base+"Walk_Fwd",
                                        "run": base+"Run_Fwd"}, rig+"_")
    measure = runpy.run_path(str(root/"Tools/Characters/Measure-NPCFit.py"))["metrics"]
    for prefix in ("","Manny_","Quinn_"):
        rows = measure(out, prefix)
        if not baseline:
            for name, row in rows.items():
                assert row["length_drift"] < .03, (prefix, name, row)
                assert row["walk_xy"] < 2. and row["run_xy"] < 2., (prefix,name,row)
                if not prefix:
                    assert not row["crossed"] and row["grip"] < .5 and row["wheel"] < 1., (name,row)
    report["passed"] = True


def tick(dt):
    try:
        assert time.monotonic() < deadline, "timeout"
        next(scenario)
        return
    except StopIteration:
        pass
    except Exception:
        report["error"] = traceback.format_exc()
        u.log_error(report["error"])
    (out/"Result.json").write_text(json.dumps(report, indent=2))
    u.unregister_slate_post_tick_callback(handle)
    if level.is_in_play_in_editor():
        level.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


deadline = time.monotonic()+390
scenario = run()
u.EditorPythonScripting.set_keep_python_script_alive(True)
handle = u.register_slate_post_tick_callback(tick)
