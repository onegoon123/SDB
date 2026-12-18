"""Dedicated integration PIE, -RenderOffscreen -UseFixedTimeStep -FPS=60."""
from pathlib import Path
import json
import runpy
import time
import traceback
import unreal as u

root = Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir())).resolve().parent
out = root / ".setup/Fight/Group"
out.mkdir(parents=True, exist_ok=True)
ed = u.get_editor_subsystem(u.UnrealEditorSubsystem)
le = u.get_editor_subsystem(u.LevelEditorSubsystem)
g, V = u.GameplayStatics, u.Vector
assert "-renderoffscreen" in u.SystemLibrary.get_command_line().lower()
assert not ed.get_game_world() and ed.get_editor_world().get_package().get_name() == "/Game/Maps/L_SDB_Integration"
high = runpy.run_path(str(root/"Tools/World/HanbitCity/P75/Quality.py"))["high"]
report = dict(passed=False, samples={}, strikes=[])


def run():
    high(ed.get_editor_world())
    runpy.run_path(str(root/"Tools/Core/Check-Editor.py"))
    le.editor_request_begin_play()
    while not ed.get_game_world():
        yield
    world = ed.get_game_world()
    report["quality"] = high(world)
    pc = g.get_player_controller(world, 0)
    player = pc.get_controlled_pawn()
    fight = pc.get_editor_property("fight")
    M, S = u.SDBFightMove, u.SDBEnemyState
    now = lambda: g.get_time_seconds(world)
    hp = lambda p: p.get_component_by_class(u.SDBHealthComponent).get_health()
    move = lambda: fight.get_editor_property("move")
    ai = lambda p: p.get_component_by_class(u.SDBEnemyComponent)
    enemies = lambda: [p for p in g.get_all_actors_of_class(world, u.Pawn) if ai(p)]
    existing = enemies()
    for p in existing:
        ai(p).set_component_tick_enabled(False)
    front, = [p for p in existing if not ai(p).is_armed_enemy()]
    group = []

    def cmd(s):
        u.SystemLibrary.execute_console_command(world, s, pc)

    def key(button, pressed):
        u.SDBWeaponEditorLibrary.send_test_key(pc, button, pressed)

    def tap(button):
        key(button, True)
        key(button, False)

    def sample(name):
        report["samples"][name] = dict(t=now(), move=move().name, hp=[hp(player), hp(front)]+list(map(hp, group)),
            yaw=player.get_actor_rotation().yaw, control=pc.get_control_rotation().yaw,
            headings=[p.get_actor_rotation().yaw for p in group],
            ai=[ai(p).get_enemy_state().name for p in group], left=fight.time_to_impact())

    def shot(name):
        sample(name)
        cmd("Shot ShowUI -nosuffix filename="+(out/(name+".png")).as_posix())

    def until(predicate, timeout=3):
        deadline = now()+timeout
        while not predicate():
            if now() >= deadline:
                sample("Timeout")
                raise AssertionError(report["samples"]["Timeout"])
            yield
            active = [p for p in group if ai(p).get_enemy_state() in (S.WINDUP, S.COUNTERING)]
            assert len(active) <= 1
            if active:
                attacker = active[0]
                strikes = report["strikes"]
                at = now()+fight.time_to_impact()
                if not strikes or abs(strikes[-1][1]-at) > .01:
                    assert fight.incoming_attacker() == attacker
                    strikes.append([group.index(attacker), at])

    def wait(seconds):
        end = now()+seconds
        yield from until(lambda: now() >= end)

    yield from wait(2)
    cmd("DisableAllScreenMessages")
    pc.set_control_rotation(u.Rotator(yaw=0))
    assert player.set_actor_location(front.get_actor_location()-V(110,0,0), False, True)
    yield from wait(.65)
    cmd("sdb.Fight.Group")
    group.extend(sorted([p for p in enemies() if p not in existing], key=lambda p:p.get_actor_location().x))
    assert len(group) == 3
    rear = group[0]
    for p in group:
        ai(p).set_component_tick_enabled(False)
    offsets = [V(-120,0,0), V(0,120,0), V(0,-120,0)]
    for p, offset in zip(group, offsets):
        origin = player.get_actor_location()
        assert p.set_actor_location_and_rotation(origin+offset,
            u.MathLibrary.find_look_at_rotation(origin+offset, origin), False, True)
    yield from wait(.4)
    ai(rear).set_component_tick_enabled(True)
    yield from until(lambda: fight.incoming_attacker() == rear)
    for p in group[1:]:
        ai(p).set_component_tick_enabled(True)
    yield from wait(.14)
    shot("Warn")
    yield from until(lambda: fight.time_to_impact() <= .235)
    tap("LeftMouseButton")
    yield from until(lambda: move() == M.JAB)
    shot("Jab")
    yield from until(lambda: fight.time_to_impact() <= .13)
    key("RightMouseButton", True)
    yield from until(lambda: move() == M.GUARD)
    key("RightMouseButton", False)
    yield from wait(.055)
    shot("Block")
    yield from until(fight.can_counter, .35)
    assert hp(player) == 200 and hp(front) == 100
    shot("Ready")
    yield from wait(.06)
    tap("LeftMouseButton")
    yield from until(lambda: move() == M.COUNTER)
    yield from wait(.21)
    shot("Counter")
    yield from wait(.11)
    sample("RearHit")
    assert hp(rear) == 56 and hp(front) == 100 and abs(pc.get_control_rotation().yaw) < 1
    yield from until(lambda: fight.incoming_attacker() in group[1:])
    side = fight.incoming_attacker()
    yield from wait(.09)
    shot("Side")
    yield from until(lambda: fight.time_to_impact() <= .13)
    key("Gamepad_LeftTrigger", True)
    yield from until(fight.can_counter, .35)
    key("Gamepad_LeftTrigger", False)
    yield from wait(.04)
    tap("Gamepad_FaceButton_Left")
    yield from until(lambda: move() == M.COUNTER)
    yield from wait(.24)
    shot("PadCounter")
    yield from wait(.07)
    sample("SideHit")
    assert hp(side) == 56 and hp(player) == 200
    other, = [p for p in group if p not in (rear, side)]
    yield from until(lambda: fight.incoming_attacker() == other)
    yield from until(lambda: fight.time_to_impact() <= .32)
    tap("LeftMouseButton")
    yield from until(lambda: move() == M.JAB)
    yield from wait(.04)
    key("SpaceBar", True)
    yield from until(lambda: move() == M.DODGE, .12)
    key("SpaceBar", False)
    yield from until(fight.can_counter)
    shot("Dodge")
    tap("LeftMouseButton")
    yield from until(lambda: move() == M.COUNTER)
    yield from wait(.32)
    sample("DodgeHit")
    assert hp(other) == 56 and hp(player) == 200 and hp(front) == 100
    yield from until(lambda: fight.incoming_attacker() == rear)
    key("RightMouseButton", True)
    yield from until(lambda: fight.incoming_attacker() != rear)
    sample("Early")
    assert hp(player) == 200 and not fight.can_counter()
    # Continuing to hold guard must not redirect it to the next side attack.
    yield from until(lambda: hp(player) < 200)
    key("RightMouseButton", False)
    sample("HeldGuard")
    assert hp(player) == 180 and move() == M.HIT
    hits = report["strikes"]
    assert len(hits) == 5 and all(b[1]-a[1] >= .949 for a,b in zip(hits,hits[1:]))
    assert all(abs(yaw-expected) < 20 for yaw,expected in zip(report["samples"]["RearHit"]["headings"], (0,-90,90)))
    # Interrupt the next windup with a normal punch, then guard against the new source.
    yield from until(lambda: fight.incoming_attacker() == other and move() != M.HIT)
    pc.set_control_rotation(u.MathLibrary.find_look_at_rotation(player.get_actor_location(), other.get_actor_location()))
    yield from wait(.10)
    tap("LeftMouseButton")
    yield from until(lambda: hp(other) < 56, .4)
    assert hp(other) == 36 and fight.incoming_attacker() != other
    yield from until(lambda: fight.incoming_attacker() == rear, .4)
    shot("Interrupted")
    yield from until(lambda: fight.time_to_impact() <= .13)
    tap("RightMouseButton")
    yield from until(fight.can_counter, .35)
    assert hp(player) == 180
    sample("NewGuard")
    report["passed"] = True


test = run()
deadline = time.monotonic()+240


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
    (out/"Fight.json").write_text(json.dumps(report, indent=2), encoding="utf8")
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
