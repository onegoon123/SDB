"""Dedicated rendered PIE, using real controller inputs on the integration map."""
from pathlib import Path
import json
import runpy
import time
import traceback
import unreal as u

root = Path(u.Paths.project_dir()).resolve().parent
out = root / ".setup/Fight"
out.mkdir(parents=True, exist_ok=True)
ed = u.get_editor_subsystem(u.UnrealEditorSubsystem)
le = u.get_editor_subsystem(u.LevelEditorSubsystem)
g = u.GameplayStatics
V = u.Vector
high = runpy.run_path(str(root/"Tools/World/HanbitCity/P75/Quality.py"))["high"]
rendered = "-nullrhi" not in u.SystemLibrary.get_command_line().lower()
report = {"passed": False, "rendered": rendered, "checks": [], "captures": []}
assert "-renderoffscreen" in u.SystemLibrary.get_command_line().lower()
assert not ed.get_game_world() and ed.get_editor_world().get_package().get_name() == "/Game/Maps/L_SDB_Integration"


def check(condition, message):
    if not condition:
        raise AssertionError(message)
    report["checks"].append(message)


def run():
    report["editor"] = high(ed.get_editor_world())
    runpy.run_path(str(root/"Tools/Core/Check-Editor.py"))
    check(True, "Saved editor references")
    rig = u.load_asset("/Game/Characters/Mannequins/Meshes/SK_Mannequin")
    for name in ("Jab", "Cross", "Hook", "Kick", "Guard", "Idle", "Dodge", "Hit",
                 "Straight", "Uppercut", "LeftHook", "FrontKick", "Sweep", "LeftRoundhouse", "RightRoundhouse"):
        seq = u.load_asset("/Game/Combat/Unarmed/AS_Fight_" + name)
        check(seq and seq.get_editor_property("skeleton") == rig and seq.get_play_length() > .2, name+" on project rig")
    le.editor_request_begin_play()
    while not ed.get_game_world():
        yield
    world = ed.get_game_world()
    report["game"] = high(world)
    pc = g.get_player_controller(world, 0)
    pawn = pc.get_controlled_pawn()
    fight = pc.get_editor_property("fight")
    M = u.SDBFightMove
    state = u.SDBEnemyState
    weapons = pc.get_editor_property("weapons")
    check(fight and fight.get_owner() == pawn, "New module bound to possessed pawn")
    health = pawn.get_component_by_class(u.SDBHealthComponent)
    enemies = [(p, brain) for p in g.get_all_actors_of_class(world, u.Pawn)
               if (brain := p.get_component_by_class(u.SDBEnemyComponent))]
    for _, brain in enemies:
        brain.set_component_tick_enabled(False)
    (enemy, brain), = [(p, b) for p, b in enemies if not b.is_armed_enemy()]
    hp = enemy.get_component_by_class(u.SDBHealthComponent)
    mesh = next(m for m in pawn.get_components_by_class(u.SkeletalMeshComponent)
                if m.get_name().startswith("SkeletalMesh") and m.get_anim_instance())

    def now():
        return g.get_time_seconds(world)

    def until(predicate, message, seconds=3):
        limit = now()+seconds
        while not predicate():
            assert now() < limit, (message, move(), brain.get_enemy_state(), health.get_health(), hp.get_health())
            yield

    def wait(duration):
        target = now()+duration
        yield from until(lambda: now() >= target, "wait", duration+2)

    def move():
        return fight.get_editor_property("move")

    def key(name, down):
        u.SDBWeaponEditorLibrary.send_test_key(pc, name, down)

    def tap(name):
        key(name, True)
        yield
        key(name, False)
        yield

    mouse, pad = "LeftMouseButton", "Gamepad_FaceButton_Left"
    space, bottom = "SpaceBar", "Gamepad_FaceButton_Bottom"
    mover = pawn.get_component_by_class(u.CharacterMoverComponent)

    def grounded(duration, expected):
        end = now() + duration
        while now() < end:
            assert mover.is_on_ground() and move() == expected, (move(), mover.get_movement_mode_name())
            yield

    def normal_jump(button):
        z = pawn.get_actor_location().z
        key(button, True)
        yield from until(lambda: not mover.is_on_ground() and pawn.get_actor_location().z > z + 12, button+" jump")
        key(button, False)
        yield from until(mover.is_on_ground, "landing")
        check(move() == M.NONE, button+" fresh press jumps after lockout")
        yield from wait(.25)

    def hold(name, duration=.32):
        key(name, True)
        end = time.monotonic() + duration
        while time.monotonic() < end:
            yield
        key(name, False)
        yield

    def cmd(text):
        u.SystemLibrary.execute_console_command(world, text, pc)

    def shot(name):
        path = out / (name+".png")
        if rendered:
            cmd(("Shot ShowUI" if name == "CounterPrompt" else "Shot")+" -nosuffix filename="+path.as_posix())
            report["captures"].append(name)
        report.setdefault("samples", {})[name] = [now(), str(move()), health.get_health(), hp.get_health()]
        report.setdefault("sockets", {})[name] = {
            bone: (mesh.get_socket_location(bone)-pawn.get_actor_location()).to_tuple()
            for bone in ("hand_l", "hand_r", "foot_l", "foot_r", "head")
        }
        yield

    yield from wait(2.)
    home = enemy.get_actor_location()
    report["location"] = home.to_tuple()
    pc.set_control_rotation(u.Rotator(yaw=0))
    assert pawn.set_actor_location(home-V(310, 0, 0), False, True)
    yield from wait(.45)
    for jump, other, guard in [(space, bottom, "RightMouseButton"), (bottom, space, "Gamepad_LeftTrigger")]:
        # The jump event comes first, but guard is pressed in the same input batch.
        key(jump, True)
        key(guard, True)
        yield
        check(move() == M.DODGE and mover.is_on_ground(), jump+" simultaneous guard dodges")
        yield from until(lambda: move() == M.GUARD, "guard resumes")
        key(guard, False)
        yield from until(lambda: move() == M.IDLE, "idle stance")
        yield from until(lambda: move() == M.NONE, "end of stance")
        check(mover.is_on_ground(), jump+" held through combat exit without repeating")
        yield from grounded(.15, M.NONE)
        yield from tap(other)
        yield from grounded(.60, M.NONE)
        check(True, other+" tap blocked during post-fight lock")
        key(other, True)
        yield from grounded(.50, M.NONE)
        # Even a duplicate down event must not become a jump after the lock expires.
        key(jump, True)
        key(other, True)
        yield from grounded(.2, M.NONE)
        key(jump, False)
        key(other, False)
        yield from grounded(.2, M.NONE)
        check(True, jump+" and "+other+" require release after lock")
        yield from normal_jump(jump)
    key(mouse, True)
    key(space, True)
    yield
    key(mouse, False)
    key(space, False)
    yield
    check(move() == M.DODGE and mover.is_on_ground(), "Simultaneous attack and Space dodge without jumping")
    yield from wait(.75)
    key(mouse, True)
    yield from wait(.08)
    check(move() == M.IDLE, "No premature punch before release")
    key(mouse, False)
    yield
    check(move() == M.JAB, "Mouse tap starts jab")
    yield from wait(.54)
    check(hp.get_health() == 100, "Out-of-range swing misses")
    yield from tap("Gamepad_RightShoulder")
    check(move() == M.DODGE, "RB evades")
    yield from wait(.72)
    key("Gamepad_LeftTrigger", True)
    yield from wait(.3)
    check(move() == M.GUARD, "LT guards")
    key("Gamepad_LeftTrigger", False)
    yield from wait(.2)
    yield from tap(pad)
    check(move() == M.JAB, "Gamepad X tap punches")
    yield from wait(.55)
    key(pad, True)
    yield from until(lambda: move() == M.KICK, "Gamepad kick without release")
    yield from wait(1.1)
    check(move() == M.IDLE, "Holding X does not repeat")
    key(pad, False)
    yield from wait(.15)
    check(move() == M.IDLE, "Releasing X after kick does not punch")
    yield from tap("Gamepad_RightTrigger")
    yield from tap("R")
    check(move() == M.IDLE, "RT and R no longer attack unarmed")
    check(weapons.get_editor_property("shots_fired") == 0, "No shot fired")
    cmd("DisableAllScreenMessages")
    cmd("summon /Script/Engine.CameraActor")
    yield
    cam = g.get_all_actors_of_class(world, u.CameraActor)[0]
    camera = cam.get_component_by_class(u.CameraComponent)
    camera.set_editor_property("constrain_aspect_ratio", False)
    camera.set_field_of_view(53)
    origin = home - V(410, 0, 0)
    eye = origin + V(115, -410, 48)
    cam.set_actor_location_and_rotation(eye, u.MathLibrary.find_look_at_rotation(eye, origin+V(30,0,0)), False, True)
    pc.set_view_target_with_blend(cam, 0.)
    # Validate both input paths. Capture both limbs near extension on the keyboard pass.
    variants = [
        ("W", 0, 1, "Straight", M.STRAIGHT, .30, "FrontKick", M.FRONT_KICK, .40),
        ("S", 0, -1, "Uppercut", M.UPPERCUT, .37, "Sweep", M.SWEEP, .30),
        ("A", -1, 0, "LeftHook", M.LEFT_HOOK, .345, "LeftRoundhouse", M.LEFT_ROUNDHOUSE, .36),
        ("D", 1, 0, "RightHook", M.HOOK, .345, "RightRoundhouse", M.RIGHT_ROUNDHOUSE, .36),
    ]

    def stick(x, y):
        for axis, amount in (("Gamepad_LeftX", x), ("Gamepad_LeftY", y)):
            u.SDBWeaponEditorLibrary.send_test_axis(pc, axis, u.Vector2D(amount, 0))

    for jump in (space, bottom):
        for direction, x, y, *_ in variants:
            assert pawn.set_actor_location(origin, False, True)
            pc.set_control_rotation(u.Rotator(yaw=0))
            yield from wait(.16)
            start = pawn.get_actor_location()
            if jump == space:
                key(direction, True)
            else:
                stick(x, y)
            key(jump, True)
            yield
            key(jump, False)
            if jump == space:
                key(direction, False)
            else:
                stick(0, 0)
            yield from grounded(.34, M.DODGE)
            delta = pawn.get_actor_location()-start
            report.setdefault("steps", {})[jump+" "+direction] = delta.to_tuple()
            check(42 < delta.x*y + delta.y*x < 90 and abs(delta.x*x-delta.y*y) < 15,
                  jump+" step "+direction+" "+str(delta))
            yield from until(lambda: move() == M.IDLE, "Dodge recovery")

    for button in (mouse, pad):
        for direction, x, y, punch, p, pt, kick, k, kt in variants:
            for name, expected, contact in ((punch, p, pt), (kick, k, kt)):
                assert pawn.set_actor_location(origin, False, True)
                pc.set_control_rotation(u.Rotator(yaw=0))
                yield from wait(.18)
                if button == mouse:
                    key(direction, True)
                else:
                    stick(x, y)
                key(button, True)
                yield
                if expected == k:
                    end = time.monotonic() + .8
                    while move() in (M.NONE, M.IDLE) and time.monotonic() < end:
                        if button == pad:
                            stick(x, y)
                        yield
                key(button, False)
                if button == mouse:
                    key(direction, False)
                else:
                    stick(0, 0)
                yield
                check(move() == expected, f"{button} {direction} {name}, got {move()}")
                if button == mouse:
                    yield from wait(contact - (.035 if expected == k else .01))
                    yield from shot(name)
                yield from until(lambda: move() in (M.IDLE, M.NONE), name+" recovery")
    check(hp.get_health() == 100, "Directional attacks respect range")
    eye, aim = home+V(-85, -400, 52), home+V(-55, 0, 0)
    cam.set_actor_location_and_rotation(eye, u.MathLibrary.find_look_at_rotation(eye, aim), False, True)
    pc.set_view_target_with_blend(cam, 0.)
    assert pawn.set_actor_location(home-V(100, 0, 0), False, True)
    yield from wait(.45)
    wall = g.get_all_actors_of_class(world, u.SDBWeaponTarget)[0]
    wall.set_actor_scale3d(V(.06, 2, 2))
    wall.set_actor_location_and_rotation(home-V(50, 0, 0), u.Rotator(), False, True)
    yield from hold(mouse)
    check(move() == M.KICK, "Mouse hold kicks")
    yield from wait(.95)
    check(hp.get_health() == 100, "Solid wall blocks a kick in range")
    before_wall = pawn.get_actor_location()
    key("W", True)
    yield from tap(space)
    key("W", False)
    yield from grounded(.40, M.DODGE)
    check(pawn.get_actor_location().x-before_wall.x < 40, "Forward dodge cannot pass through the wall")
    yield from until(lambda: move() == M.IDLE, "Dodge after wall")
    wall.destroy_actor()
    assert pawn.set_actor_location(home-V(100, 0, 0), False, True)
    yield from until(lambda: move() == M.NONE, "exit after wall kick")
    yield from wait(1.1)
    brain.set_component_tick_enabled(True)
    yield from until(lambda: brain.get_enemy_state() == state.WINDUP, "First melee threat")
    check(move() == M.IDLE, "First melee windup enters stance")
    yield from wait(.32)
    yield from tap(bottom)
    check(move() == M.DODGE, "Gamepad A dodges the first melee attack")
    yield from until(lambda: brain.get_enemy_state() == state.RECOVERING, "First attack evaded")
    check(mover.is_on_ground() and health.get_health() == 200, "First dodge avoids contact without jumping")
    check(fight.can_counter(), "Successful dodge opens a counter")
    yield from wait(.68)
    check(not fight.can_counter(), "Unused counter expires")
    report["facing"] = enemy.get_actor_forward_vector().to_tuple()
    yield from tap(mouse)
    check(brain.get_enemy_state() == state.GUARDING, "Enemy guards a frontal jab")
    yield from wait(.25)
    check(hp.get_health() == 96, "Enemy guard reduces 20 to 4")
    yield from shot("EnemyGuard")
    key("RightMouseButton", True)
    yield from until(lambda: move() == M.GUARD, "Guard after dodge")
    check(move() == M.GUARD, "Mouse guards")
    yield from shot("Guard")
    yield from until(lambda: brain.get_enemy_state() == state.WINDUP, "Enemy windup")
    yield from wait(.47)
    yield from shot("Enemy")
    yield from until(lambda: brain.get_enemy_state() == state.RECOVERING, "Guarded contact")
    check(health.get_health() == 200, "Frontal guard blocks the full hit")
    check(not fight.can_counter(), "Held guard does not grant a counter")
    key("RightMouseButton", False)
    yield from until(lambda: brain.get_enemy_state() == state.WINDUP, "Second windup")
    yield from wait(.33)
    yield from tap(space)
    check(move() == M.DODGE, "Space starts dodge")
    yield from wait(.18)
    yield from shot("Dodge")
    yield from until(lambda: brain.get_enemy_state() == state.RECOVERING, "Evaded attack")
    report["afterDodge"] = [now(), str(move()), health.get_health()]
    check(health.get_health() == 200, "Timed dodge avoids contact")
    yield from wait(.68)
    assert pawn.set_actor_location(home-V(146, 0, 0), False, True)
    yield from wait(.1)
    yield from tap(mouse)
    yield from until(lambda: brain.get_enemy_state() == state.COUNTERING, "Short jab whiff punished")
    check(hp.get_health() == 96, "Short jab misses within enemy range")
    yield from until(lambda: health.get_health() < 200, "Enemy whiff punish contact")
    check(health.get_health() == 174, "Enemy counter deals 26 once")
    assert pawn.set_actor_location(home-V(100, 0, 0), False, True)
    yield from until(lambda: brain.get_enemy_state() == state.WINDUP, "Third windup")
    yield from until(lambda: health.get_health() < 174, "Direct hit")
    check(health.get_health() == 154 and move() == M.HIT, "Unguarded hit reacts and loses 20")
    yield from until(lambda: brain.get_enemy_state() == state.WINDUP, "Timed block windup")
    yield from wait(.45)
    key("RightMouseButton", True)
    yield from until(lambda: brain.get_enemy_state() == state.RECOVERING, "Timed block")
    check(health.get_health() == 154 and fight.can_counter(), "Perfect guard negates damage and opens counter")
    key("RightMouseButton", False)
    yield from shot("CounterPrompt")
    # Reduce the time lost to saving PNGs in the short combo input windows.
    g.set_global_time_dilation(world, .25)
    yield from until(lambda: brain.get_enemy_state() == state.WINDUP, "Fourth windup")
    yield from tap("LeftMouseButton")
    check(move() == M.JAB and hp.get_health() == 96, "No damage on press")
    yield from wait(.16)
    yield from shot("Jab")
    yield from until(lambda: hp.get_health() < 96, "Jab contact")
    check(hp.get_health() == 76 and brain.get_enemy_state() == state.RECOVERING, "Jab interrupts windup")
    yield from tap("LeftMouseButton")
    yield from until(lambda: move() == M.CROSS, "Buffered cross")
    yield from wait(.205)
    yield from shot("Cross")
    yield from tap(pad)
    yield from until(lambda: move() == M.HOOK, "Buffered hook")
    check(hp.get_health() == 52, "Cross dealt 24 once")
    yield from wait(.34)
    yield from shot("Hook")
    yield from hold(mouse)
    yield from until(lambda: move() == M.KICK, "Kick after combo")
    check(hp.get_health() == 20, "Hook dealt 32 once")
    report["beforeKick"] = [now(), str(brain.get_enemy_state()), enemy.get_actor_forward_vector().to_tuple(),
                            (enemy.get_actor_location()-pawn.get_actor_location()).to_tuple()]
    check(brain.get_enemy_state() == state.EVADING, "Enemy evades slow finisher")
    yield from wait(.21)
    yield from shot("EnemyStep")
    yield from wait(.14)
    yield from shot("Kick")
    yield from until(lambda: brain.get_enemy_state() == state.COUNTERING, "Enemy dodge counter")
    check(hp.get_health() == 20 and abs((enemy.get_actor_location()-home).y) > 20, "Sidestep avoids kick")
    g.set_global_time_dilation(world, 1.)
    yield from until(lambda: health.get_health() < 154, "Punish slow finisher")
    check(health.get_health() == 128, "Enemy punishes the evaded kick")
    yield from until(lambda: brain.get_enemy_state() == state.WINDUP, "Counter opportunity")
    yield from wait(.30)
    key("S", True)
    yield from tap(space)
    key("S", False)
    yield from until(fight.can_counter, "Dodge grants counter")
    yield from tap(pad)
    yield from until(lambda: move() == M.COUNTER, "Counter buffered during dodge")
    check(not fight.can_counter(), "Counter consumed once")
    before_counter = pawn.get_actor_location()
    yield from wait(.21)
    check(pawn.get_actor_location().x > before_counter.x + 20, "Counter closes the gap after backstep")
    yield from shot("Counter")
    yield from until(lambda: not hp.is_alive(), "Counter finisher")
    check(brain.get_enemy_state() == state.DEFEATED, "Counter defeats enemy")
    yield from wait(.9)
    pc.set_view_target_with_blend(pawn, 0.)
    yield from wait(2.2)
    check(move() == M.NONE, "Normal locomotion restored")
    key(mouse, True)
    yield
    yield from tap("One")
    key(mouse, False)
    yield from until(lambda: weapons.get_editor_property("weapon_state") == u.SDBWeaponState.READY, "Equipped")
    check(move() == M.NONE and weapons.get_editor_property("shots_fired") == 0, "Equip cancels pending attack")
    yield from tap("LeftMouseButton")
    yield from until(lambda: weapons.get_editor_property("shots_fired") == 1, "Armed input")
    check(move() == M.NONE, "Armed input stays separate")
    yield from wait(.65)
    yield from tap(pad)
    yield from until(lambda: weapons.get_editor_property("weapon_state") == u.SDBWeaponState.RELOADING, "Armed X reload")
    check(move() == M.NONE, "Armed X reloads without punching")
    for sample, bone in [("Jab", "hand_r"), ("Cross", "hand_l"), ("Hook", "hand_r"), ("Kick", "foot_r")]:
        check(report["sockets"][sample][bone][0] > 45, sample+" extends "+bone+" forward")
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
    (out/("Duel.json" if rendered else "DuelLogic.json")).write_text(json.dumps(report, indent=2), encoding="utf8")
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
