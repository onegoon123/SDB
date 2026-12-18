"""Rendered one-on-one test on L_SDB_Integration. Run at fixed 60 Hz with -RenderOffscreen."""
from pathlib import Path
import json
import math
import runpy
import time
import traceback
import unreal as u

root = Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir())).resolve().parent
out = root / ".setup/Fight/DuelMotion"
out.mkdir(parents=True, exist_ok=True)
ed = u.get_editor_subsystem(u.UnrealEditorSubsystem)
le = u.get_editor_subsystem(u.LevelEditorSubsystem)
g, v = u.GameplayStatics, u.Vector
assert "-renderoffscreen" in u.SystemLibrary.get_command_line().lower()
assert not ed.get_game_world() and ed.get_editor_world().get_package().get_name() == "/Game/Maps/L_SDB_Integration"
high = runpy.run_path(str(root/"Tools/World/HanbitCity/P75/Quality.py"))["high"]
bones = ("hand_l", "hand_r", "foot_l", "foot_r", "head", "pelvis")
frames = []
report = dict(passed=False, bones=bones, frames=frames, shots={})


def run():
    report["editor"] = high(ed.get_editor_world())
    le.editor_request_begin_play()
    while not ed.get_game_world():
        yield
    world = ed.get_game_world()
    report["game"] = high(world)
    pc = g.get_player_controller(world, 0)
    pawn = pc.get_controlled_pawn()
    fight = pc.get_editor_property("fight")
    enemies = [(p, b) for p in g.get_all_actors_of_class(world, u.Pawn)
               if (b := p.get_component_by_class(u.SDBEnemyComponent))]
    for _, ai in enemies:
        ai.set_component_tick_enabled(False)
    (enemy, brain), = [(p, b) for p, b in enemies if not b.is_armed_enemy()]
    actors = (pawn, enemy)
    player_hp, enemy_hp = (p.get_component_by_class(u.SDBHealthComponent) for p in actors)
    meshes = [next(m for m in p.get_components_by_class(u.SkeletalMeshComponent)
                   if m.get_name().startswith("SkeletalMesh") and m.get_anim_instance()) for p in actors]
    M, S = u.SDBFightMove, u.SDBEnemyState
    move = lambda: fight.get_editor_property("move")
    state = brain.get_enemy_state
    now = lambda: g.get_time_seconds(world)

    def key(name, down):
        u.SDBWeaponEditorLibrary.send_test_key(pc, name, down)

    def tap(name):
        key(name, True)
        key(name, False)

    def record():
        other = enemy.get_component_by_class(u.SDBFightComponent)
        frame = dict(t=now(), player=move().name, ai=state().name,
                     enemy=other.get_editor_property("move").name if other else "NONE",
                     hp=[player_hp.get_health(), enemy_hp.get_health()])
        for name, actor, mesh in zip(("p", "e"), actors, meshes):
            origin = actor.get_actor_location()
            frame[name] = [(mesh.get_socket_location(b)-origin).to_tuple() for b in bones]
            frame[name+"Pos"] = origin.to_tuple()
        frames.append(frame)

    def until(predicate, seconds=3):
        limit = now()+seconds
        while not predicate():
            assert now() < limit, (move(), state(), player_hp.get_health(), enemy_hp.get_health())
            yield
            record()

    def wait(seconds):
        end = now()+seconds
        yield from until(lambda: now() >= end, seconds+1)

    def shot(label):
        report["shots"][label] = len(frames)
        u.SystemLibrary.execute_console_command(world, "Shot -nosuffix filename="+(out/(label+".png")).as_posix(), pc)

    yield from wait(2)
    home = enemy.get_actor_location()
    pc.set_control_rotation(u.Rotator(yaw=0))
    assert pawn.set_actor_location(home-v(100, 0, 0), False, True)
    u.SystemLibrary.execute_console_command(world, "DisableAllScreenMessages", pc)
    u.SystemLibrary.execute_console_command(world, "summon /Script/Engine.CameraActor", pc)
    yield
    cam = g.get_all_actors_of_class(world, u.CameraActor)[0]
    camera = cam.get_component_by_class(u.CameraComponent)
    camera.set_editor_property("constrain_aspect_ratio", False)
    camera.set_field_of_view(53)
    eye, aim = home+v(-85, -440, 52), home+v(-65, 0, 0)
    cam.set_actor_location_and_rotation(eye, u.MathLibrary.find_look_at_rotation(eye, aim), False, True)
    pc.set_view_target_with_blend(cam, 0.)
    yield from wait(.65)
    frames.clear()
    brain.set_component_tick_enabled(True)
    yield from until(lambda: state() == S.WINDUP)
    yield from wait(.32)
    key("SpaceBar", True)
    yield from until(lambda: move() == M.DODGE)
    key("SpaceBar", False)
    yield from until(fight.can_counter)
    yield from wait(.68)
    tap("LeftMouseButton")
    yield from until(lambda: state() == S.GUARDING)
    yield from wait(.23)
    assert enemy_hp.get_health() == 96
    shot("Guard")
    key("RightMouseButton", True)
    yield from wait(.38)
    shot("AfterGuard")
    yield from until(lambda: state() == S.WINDUP)
    yield from wait(.12)
    shot("ReturnHook")
    yield from until(lambda: state() == S.RECOVERING)
    assert player_hp.get_health() == 200 and move() == M.GUARD
    key("RightMouseButton", False)
    yield from wait(.69)
    key("LeftMouseButton", True)
    yield from until(lambda: move() == M.KICK)
    key("LeftMouseButton", False)
    assert state() == S.EVADING
    yield from wait(.25)
    shot("Evade")
    yield from until(lambda: state() == S.COUNTERING)
    shot("Turn")
    yield from wait(.12)
    shot("Punish")
    yield from wait(.11)
    shot("Contact")
    yield from until(lambda: player_hp.get_health() < 200)
    assert player_hp.get_health() == 174 and enemy_hp.get_health() == 96 and move() == M.HIT
    yield from wait(.12)
    shot("Hit")
    yield from until(lambda: state() == S.WINDUP)
    yield from wait(.44)
    key("RightMouseButton", True)
    yield from until(fight.can_counter)
    assert move() == M.GUARD
    shot("Parry")
    tap("LeftMouseButton")
    key("RightMouseButton", False)
    yield from until(lambda: move() == M.COUNTER)
    yield from wait(.22)
    shot("Riposte")
    yield from until(lambda: enemy_hp.get_health() == 52)
    yield from wait(.15)
    shot("Recoil")
    yield from wait(.36)
    shot("Reset")
    yield from until(lambda: state() == S.WINDUP)
    yield from wait(.30)
    key("S", True)
    key("SpaceBar", True)
    yield from until(lambda: move() == M.DODGE)
    key("SpaceBar", False)
    key("S", False)
    yield from until(fight.can_counter)
    shot("Backstep")
    # A new input device and a synchronous screenshot can stall the render
    # thread. Send an actual down/up pair on separate frames after capture.
    yield from wait(.05)
    key("Gamepad_FaceButton_Left", True)
    yield from wait(.01)
    key("Gamepad_FaceButton_Left", False)
    yield from until(lambda: move() == M.COUNTER)
    yield from wait(.21)
    shot("Lunge")
    yield from until(lambda: enemy_hp.get_health() == 8)
    assert player_hp.get_health() == 174
    # No more attacks. Observe the final return to normal locomotion.
    brain.set_component_tick_enabled(False)
    yield from wait(2.)
    shot("Disengaged")
    yield from wait(.1)
    peaks = {}
    for i in range(2, len(frames)-2):
        for actor, name in (("p", "player"), ("e", "enemy")):
            old, new = frames[i-1][name], frames[i][name]
            if old == new:
                continue
            label = name+" "+old+"-"+new
            peaks[label] = max(peaks.get(label, 0), max(math.dist(frames[j-1][actor][b], frames[j][actor][b])
                                for j in range(i-1, i+3) for b in (0, 1)))
    report["peakHandDeltaCm"] = peaks
    def peak(first, end, actor, indices):
        return max(math.dist(frames[j-1][actor][b], frames[j][actor][b])
                   for j in range(first, end) for b in indices)

    def onset(actor, move):
        return next(i for i, frame in enumerate(frames) if frame[actor] == move)

    guard = onset("enemy", "GUARD")
    hook = next(i for i in range(guard, len(frames)) if frames[i]["enemy"] == "HOOK")
    dodge, counter, hit = (onset("enemy", m) for m in ("DODGE", "COUNTER", "HIT"))
    report["motionCm"] = {
        "guardToHookHands": peak(guard+16, hook+2, "e", (0, 1)),
        "evadeEntryFeet": peak(dodge, dodge+6, "e", (2, 3)),
        "evadeToCounterHands": peak(counter, counter+16, "e", (0, 1)),
        "punishRecoveryHead": peak(counter+22, counter+40, "e", (4,)),
        "enemyRecoilHead": peak(hit, hit+12, "e", (4,)),
        "playerRecoilHead": peak(onset("player", "HIT"), onset("player", "HIT")+12, "p", (4,)),
    }
    for label in ("AfterGuard", "Hit", "Reset"):
        pose = frames[report["shots"][label]-1]["e"]
        assert max(pose[0][2], pose[1][2]) > 5, label+" dropped both hands"
    assert report["motionCm"]["evadeEntryFeet"] < 15
    assert report["motionCm"]["punishRecoveryHead"] < 12
    # Check the pelvis, too. A released guard can still have feet planted
    # at the old location even though the capsule completed its sidestep.
    assert math.hypot(*frames[-1]["e"][5][:2]) < 15
    assert max(frames[-1]["e"][0][2], frames[-1]["e"][1][2]) < 5
    report["passed"] = True


test = run()
deadline = time.monotonic()+180


def tick(dt):
    try:
        assert time.monotonic() < deadline
        next(test)
        return
    except StopIteration:
        pass
    except Exception:
        report["error"] = traceback.format_exc()
    u.unregister_slate_post_tick_callback(handle)
    (out/"Duel.json").write_text(json.dumps(report), encoding="utf8")
    if ed.get_game_world():
        le.editor_request_end_play()

    def after(delta):
        if ed.get_game_world():
            return
        u.unregister_slate_post_tick_callback(cleanup)
        utils = u.EditorLoadingAndSavingUtils
        if not (utils.get_dirty_map_packages() or utils.get_dirty_content_packages()):
            u.EditorPythonScripting.set_keep_python_script_alive(False)

    cleanup = u.register_slate_post_tick_callback(after)


u.EditorPythonScripting.set_keep_python_script_alive(True)
handle = u.register_slate_post_tick_callback(tick)
