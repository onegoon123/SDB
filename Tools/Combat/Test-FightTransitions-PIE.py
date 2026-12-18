"""Measure handoff motion on a grounded player in the current level, without saving assets."""
from pathlib import Path
import json
import math
import runpy
import time
import traceback
import unreal as u

root = Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir())).resolve().parent
out = root / ".setup/Fight"
out.mkdir(exist_ok=True, parents=True)
label = globals().get("take", "Transitions")
ed = u.get_editor_subsystem(u.UnrealEditorSubsystem)
le = u.get_editor_subsystem(u.LevelEditorSubsystem)
g = u.GameplayStatics
assert not ed.get_game_world()
quality = runpy.run_path(str(root/"Tools/World/HanbitCity/P75/Quality.py"))
report = {"passed": False, "frames": [], "map": ed.get_editor_world().get_name()}
world = None
deadline = time.monotonic()+200


def run():
    global world
    le.editor_request_begin_play()
    while not ed.get_game_world():
        yield
    world = ed.get_game_world()
    while not (pc := g.get_player_controller(world, 0)) or not pc.get_controlled_pawn():
        yield
    pawn = pc.get_controlled_pawn()
    fight = pc.get_editor_property("fight")
    mover = pawn.get_component_by_class(u.CharacterMoverComponent)
    while g.get_time_seconds(world) < 2 or pc.is_move_input_ignored() or not mover.is_on_ground():
        yield
    settings = {k: u.SystemLibrary.get_console_variable_float_value(k) for k in quality["GROUPS"]}
    report["quality"] = settings
    assert quality["preset"](settings) == "High"
    mesh = next(m for m in pawn.get_components_by_class(u.SkeletalMeshComponent)
                if m.get_name().startswith("SkeletalMesh") and m.get_anim_instance())
    M = u.SDBFightMove
    bones = ["hand_l", "hand_r", "foot_l", "foot_r", "head", "pelvis"]
    report["bones"] = bones

    def key(name, down):
        u.SDBWeaponEditorLibrary.send_test_key(pc, name, down)

    def sample():
        origin = pawn.get_actor_location()
        report["frames"].append([g.get_time_seconds(world), fight.get_editor_property("move").name,
                                 *[(mesh.get_socket_location(b) - origin).to_tuple() for b in bones]])

    def wait(duration):
        end = g.get_time_seconds(world)+duration
        while g.get_time_seconds(world) < end:
            yield
            sample()

    def expect(move):
        end = g.get_time_seconds(world)+1.25
        while fight.get_editor_property("move") != move:
            assert g.get_time_seconds(world) < end, (move, fight.get_editor_property("move"))
            yield
            sample()

    def punch():
        key("LeftMouseButton", True)
        key("LeftMouseButton", False)
        yield
        sample()

    def shot(suffix):
        path = (out/(label+suffix+".png")).as_posix()
        u.SystemLibrary.execute_console_command(world, "Shot -nosuffix filename="+path, pc)

    yield from wait(.55)
    if pc.get_editor_property("weapons").get_editor_property("weapon_state") != u.SDBWeaponState.HOLSTERED:
        key("Q", True)
        yield
        key("Q", False)
        yield from wait(1.3)
    # In an unfocused editor Slate can run at 3 Hz. Sample near 60 Hz of game time.
    rate = min(.5, 1./(60.*max(.001, g.get_world_delta_seconds(world))))
    report["rate"] = rate
    g.set_global_time_dilation(world, rate)
    key("RightMouseButton", True)
    yield from expect(M.GUARD)
    yield from wait(.45)
    key("RightMouseButton", False)
    yield from wait(.36)
    yield from punch()
    yield from expect(M.JAB)
    yield from wait(.23)
    yield from punch()
    yield from expect(M.CROSS)
    shot("Cross")
    yield from wait(.25)
    yield from punch()
    yield from expect(M.HOOK)
    yield from wait(.44)
    key("LeftMouseButton", True)
    yield from expect(M.KICK)
    key("LeftMouseButton", False)
    shot("Kick")
    yield from expect(M.IDLE)
    yield from wait(.35)
    key("RightMouseButton", True)
    yield from expect(M.GUARD)
    yield from wait(.32)
    key("SpaceBar", True)
    yield from expect(M.DODGE)
    key("SpaceBar", False)
    yield from wait(.30)
    yield from punch()
    key("RightMouseButton", False)
    yield from expect(M.JAB)
    yield from expect(M.IDLE)
    yield from wait(.3)
    # Include both sides of a change: pose evaluation and gameplay can differ by one tick.
    frames = report["frames"]
    peaks = {}
    for i in range(2, len(frames)-2):
        a, b = frames[i-1][1], frames[i][1]
        if a == b:
            continue
        peaks[a+"-"+b] = max(math.dist(frames[j-1][hand], frames[j][hand])
                             for j in range(i-1, i+3) for hand in (2, 3))
    report["peakHandDeltaCm"] = peaks
    for pair in ("GUARD-IDLE", "JAB-CROSS", "CROSS-HOOK", "HOOK-KICK", "KICK-IDLE", "GUARD-DODGE", "DODGE-JAB"):
        assert pair in peaks, pair
    report["passed"] = True


test = run()


def tick(dt):
    try:
        assert time.monotonic() < deadline
        if world is not None and ed.get_game_world() != world:
            raise RuntimeError("Test PIE stopped")
        next(test)
        return
    except StopIteration:
        pass
    except Exception:
        report["error"] = traceback.format_exc()
    u.unregister_slate_post_tick_callback(handle)
    (out/(label+".json")).write_text(json.dumps(report), encoding="utf8")
    if world and ed.get_game_world() == world:
        le.editor_request_end_play()


handle = u.register_slate_post_tick_callback(tick)
