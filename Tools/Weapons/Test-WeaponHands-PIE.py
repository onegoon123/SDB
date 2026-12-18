"""Inspect attached models and both hands in CombatArena PIE, without saving the level."""
import json
import math
from pathlib import Path
import time
import traceback
import unreal as u

G = u.GameplayStatics
M = u.MathLibrary
EDITOR = u.get_editor_subsystem(u.UnrealEditorSubsystem)
LEVEL = u.get_editor_subsystem(u.LevelEditorSubsystem)
OUT = Path(u.Paths.project_dir()).resolve().parent / ".setup" / "WeaponHands"
OUT.mkdir(exist_ok=True, parents=True)
REPORT = {"passed": False, "samples": {}}
FINGERS = ("thumb", "index", "middle", "ring", "pinky")


def xyz(v):
    return [round(c, 3) for c in (v.x, v.y, v.z)]


def run():
    perf = u.get_default_object(u.load_class(None, "/Script/UnrealEd.EditorPerformanceSettings"))
    setting = "bThrottleCPUWhenNotForeground"
    previous = perf.get_editor_property(setting)
    try:
        perf.set_editor_property(setting, False)
        yield from play()
    finally:
        perf.set_editor_property(setting, previous)


def play():
    while not (world := EDITOR.get_game_world()) or G.get_time_seconds(world) < 1:
        yield
    groups = "ViewDistance AntiAliasing Shadow GlobalIllumination Reflection PostProcess Texture Effects Foliage Shading Landscape"
    REPORT["groups"] = {n: u.SystemLibrary.get_console_variable_int_value("sg." + n + "Quality") for n in groups.split()}
    assert set(REPORT["groups"].values()) == {2}
    pc = G.get_player_controller(world, 0)
    pawn = pc.get_controlled_pawn()
    combat = pc.get_component_by_class(u.SDBWeaponComponent)
    assert combat and combat.get_owner() == pc
    for other in G.get_all_actors_of_class(world, u.Pawn):
        if enemy := other.get_component_by_class(u.SDBEnemyComponent):
            enemy.set_component_tick_enabled(False)
            other.get_controller().stop_movement()
    mesh = next(m for m in pawn.get_components_by_class(u.SkeletalMeshComponent) if m.get_name().startswith("SkeletalMesh"))
    names = ["hand_r", "hand_l"] + [f"{f}_0{i}_{s}" for s in "rl" for f in FINGERS for i in (1, 2, 3)]
    assert all(mesh.get_bone_index(n) >= 0 for n in names)

    def key(name, down):
        u.SDBWeaponEditorLibrary.send_test_key(pc, name, down)

    def wait(seconds):
        end = G.get_time_seconds(world) + seconds
        while G.get_time_seconds(world) < end:
            yield

    child = next(c for c in pawn.get_components_by_class(u.ChildActorComponent) if c.get_name() == "KHAppearance")
    body = next(c for c in child.get_editor_property("child_actor").get_components_by_class(u.SkeletalMeshComponent)
                if c.get_name() == "Body")
    REPORT["meshes"] = {m.get_name(): m.get_editor_property("skeletal_mesh_asset").get_path_name()
                        for m in (mesh, body)}
    assert body.is_visible() and all(body.get_bone_index(n) >= 0 for n in names)
    cameras = list(G.get_all_actors_of_class(world, u.SceneCapture2D))
    lights = list(G.get_all_actors_of_class(world, u.PointLight))
    u.SystemLibrary.execute_console_command(world, "summon /Script/Engine.SceneCapture2D", pc)
    u.SystemLibrary.execute_console_command(world, "summon /Script/Engine.PointLight", pc)
    yield
    cam, = [a for a in G.get_all_actors_of_class(world, u.SceneCapture2D) if a not in cameras]
    fill, = [a for a in G.get_all_actors_of_class(world, u.PointLight) if a not in lights]
    light = fill.get_component_by_class(u.PointLightComponent)
    light.set_mobility(u.ComponentMobility.MOVABLE)
    light.set_intensity(3200)
    light.set_cast_shadows(False)
    view = cam.get_component_by_class(u.SceneCaptureComponent2D)
    rt = u.RenderingLibrary.create_render_target2d(world, 640, 480, u.TextureRenderTargetFormat.RTF_RGBA8)
    for prop, value in dict(capture_every_frame=False, capture_on_movement=False, texture_target=rt,
                            capture_source=u.SceneCaptureSource.SCS_FINAL_COLOR_LDR).items():
        view.set_editor_property(prop, value)

    def sample(label, render=False):
        gun, = [a for a in G.get_all_actors_of_class(world, u.SDBWeaponActor) if a.get_owner() == pawn]
        model = gun.get_component_by_class(u.SkeletalMeshComponent)
        frame = gun.get_actor_transform()
        point = model.get_socket_location("b_gun_trigger")
        pos = {n: xyz(M.inverse_transform_location(frame, mesh.get_socket_location(n))) for n in names}
        item = dict(state=str(combat.weapon_state), bones=pos, anchor=xyz(M.inverse_transform_location(frame, point)),
                    cm=xyz(model.get_editor_property("skeletal_mesh_asset").get_imported_bounds().box_extent * 2),
                    scale=xyz(model.get_world_scale()), weight=mesh.get_post_process_instance().get_upper_body_weight(),
                    index_cm=round((mesh.get_socket_location("index_03_r") - point).length(), 3))
        REPORT["samples"][name + "-" + label] = item
        item["visible"] = {n: xyz(M.inverse_transform_location(frame, body.get_socket_location(n))) for n in names}
        for side in "rl":
            q = M.make_relative_transform(body.get_socket_transform("hand_" + side), frame).rotation
            item[side] = [round(v, 5) for v in (q.x, q.y, q.z, q.w)]
        if not render:
            return
        def capture(tag, center, offset, angle):
            loc = center + M.transform_direction(frame, u.Vector(*offset))
            fill.set_actor_location(loc, False, True)
            cam.set_actor_location_and_rotation(loc, M.find_look_at_rotation(loc, center), False, True)
            view.set_editor_property("fov_angle", angle)
            view.capture_scene()
            u.RenderingLibrary.export_render_target(world, rt, str(OUT), f"{name}-{label}-{tag}.png")
        center = point + M.transform_direction(frame, u.Vector(-3, 0, -1))
        capture("right", center, (28, 51, -16), 28)
        capture("front", center, (54, -24, -19), 28)
        if slot:
            capture("left", mesh.get_socket_location("middle_01_l"), (29, -52, -15), 32)
        capture("full", center + gun.get_actor_forward_vector() * (15 if slot else 0), (36, 145, 6), 55)

    for slot, name in enumerate(("Pistol", "Rifle", "Shotgun")):
        combat.equip_weapon(slot)
        duration = combat.get_definition().get_editor_property("equip_animation").get_play_length()
        yield from wait(duration * .61)
        sample("draw", True)
        while combat.weapon_state != u.SDBWeaponState.READY or combat.selected_index != slot:
            yield
        yield from wait(.7)
        sample("idle", True)
        key("W", True)
        yield from wait(.51)
        sample("walk", True)
        key("W", False)
        key("RightMouseButton", True)
        yield from wait(.64)
        sample("aim", True)
        yield from wait(.2)
        G.set_global_time_dilation(world, .3)
        yield
        shots = combat.shots_fired
        combat.start_fire()
        while combat.shots_fired == shots:
            yield
        combat.stop_fire()
        yield from wait(.05)
        sample("fire", True)
        G.set_global_time_dilation(world, 1.)
        key("RightMouseButton", False)
        yield from wait(1.1)
        sample("lowered")
        combat.reload()
        yield from wait(.42)
        assert combat.weapon_state == u.SDBWeaponState.RELOADING
        sample("reload", True)
        while combat.weapon_state != u.SDBWeaponState.READY:
            yield
        yield from wait(.6)
        sample("returned")
        combat.holster_weapon()
        yield from wait(duration * .38)
        sample("stow", True)
        while combat.weapon_state != u.SDBWeaponState.HOLSTERED:
            yield
        yield from wait(.35)
        assert not any(a.get_owner() == pawn for a in G.get_all_actors_of_class(world, u.SDBWeaponActor))
        samples = {k.split("-")[1]: v for k, v in REPORT["samples"].items() if k.startswith(name + "-")}
        idle = samples["idle"]
        for label, item in samples.items():
            assert item["scale"] == [1, 1, 1] and item["index_cm"] < 4, (name, label)
            for f in ("middle", "ring", "pinky"):
                tip = f + "_03_r"
                assert math.dist(idle["visible"][tip], item["visible"][tip]) < 1.5, (name, label, tip)
        assert math.dist(samples["fire"]["visible"]["index_03_r"], samples["aim"]["visible"]["index_03_r"]) > .15
        assert math.dist(samples["reload"]["visible"]["hand_l"], samples["aim"]["visible"]["hand_l"]) > 4
        if not slot:
            for pose in ("idle", "walk", "lowered", "returned"):
                assert samples[pose]["weight"] < .01
                for f in FINGERS:
                    tip = f + "_03_r"
                    assert math.dist(samples[pose]["bones"][tip], samples["aim"]["bones"][tip]) < .5, (pose, tip)
        else:
            for pose in ("walk", "aim", "fire", "lowered", "returned"):
                assert math.dist(idle["visible"]["middle_03_l"], samples[pose]["visible"]["middle_03_l"]) < 2, (name, pose)
    REPORT["passed"] = True


def tick(_dt):
    try:
        if time.monotonic() > deadline:
            raise TimeoutError("Hand inspection timed out")
        next(scenario)
        return
    except StopIteration:
        pass
    except Exception:
        REPORT["error"] = traceback.format_exc()
        u.log_error(REPORT["error"])
    scenario.close()
    u.unregister_slate_post_tick_callback(handle)
    (OUT / "report.json").write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    if LEVEL.is_in_play_in_editor():
        LEVEL.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


assert not LEVEL.is_in_play_in_editor()
assert EDITOR.get_editor_world().get_name() == "L_SDB_CombatArena"
deadline = time.monotonic() + 90
u.EditorPythonScripting.set_keep_python_script_alive(True)
scenario = run()
handle = u.register_slate_post_tick_callback(tick)
LEVEL.editor_request_begin_play()
