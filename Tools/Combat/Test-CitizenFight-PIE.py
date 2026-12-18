"""Dedicated integration PIE, -RenderOffscreen -UseFixedTimeStep -FPS=60."""
from pathlib import Path
import json
import runpy
import time
import traceback
import unreal as u

root = Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir())).resolve().parent
tackle = "-sdbtackletest" in u.SystemLibrary.get_command_line().lower()
out = root / (".setup/Fight/Tackle" if tackle else ".setup/Fight/Citizen")
out.mkdir(parents=True, exist_ok=True)
ed = u.get_editor_subsystem(u.UnrealEditorSubsystem)
le = u.get_editor_subsystem(u.LevelEditorSubsystem)
g, V = u.GameplayStatics, u.Vector
assert "-renderoffscreen" in u.SystemLibrary.get_command_line().lower()
assert not ed.get_game_world() and ed.get_editor_world().get_package().get_name() == "/Game/Maps/L_SDB_Integration"
high = runpy.run_path(str(root/"Tools/World/HanbitCity/P75/Quality.py"))["high"]
report = dict(passed=False, samples={})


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
    for other in g.get_all_actors_of_class(world, u.Pawn):
        if ai := other.get_component_by_class(u.SDBEnemyComponent):
            ai.set_component_tick_enabled(False)
    now = lambda: g.get_time_seconds(world)
    hp = lambda p: p.get_component_by_class(u.SDBHealthComponent).get_health()
    state = lambda p: p.get_editor_property("state")
    move = lambda: fight.get_editor_property("move")
    S, M = u.SDBCitizenState, u.SDBFightMove

    def cmd(s):
        u.SystemLibrary.execute_console_command(world, s, pc)

    def key(button, pressed):
        u.SDBWeaponEditorLibrary.send_test_key(pc, button, pressed)

    def jab():
        key("LeftMouseButton", True)
        key("LeftMouseButton", False)

    def wait(seconds):
        end = now()+seconds
        while now() < end:
            yield

    def until(fn, timeout=2):
        end = now()+timeout
        while not fn():
            assert now() < end, (move(), hp(player), state(bold), hp(bold))
            yield

    yield from wait(2.)
    cmd("DisableAllScreenMessages")
    cmd("sdb.Test.CitizenFight")
    npc = lambda p: p.get_component_by_class(u.SDBNPCComponent)
    people = {npc(p).get_editor_property("disposition").name: p
              for p in g.get_all_actors_of_class(world, u.SDBTrafficCitizen)}
    bold = people["BOLD"]
    home = bold.get_actor_location()
    pc.set_control_rotation(u.Rotator(yaw=0))
    assert player.set_actor_location(home-V(150, 0, 0), False, True)
    cmd("summon /Script/Engine.CameraActor")
    yield
    camera = g.get_all_actors_of_class(world, u.CameraActor)[0]
    camera.get_component_by_class(u.CameraComponent).set_field_of_view(50.)
    eye = home+V(-96, 448, 38)
    camera.set_actor_location_and_rotation(eye, u.MathLibrary.find_look_at_rotation(eye, home-V(60,0,0)), False, True)
    pc.set_view_target_with_blend(camera, 0.)
    yield from wait(1.)

    def sample(label):
        report["samples"][label] = [round(now(), 3), move().name, hp(player),
                                    {k: [state(p).name, hp(p)] for k, p in people.items()}]
        mesh = next(m for m in bold.get_components_by_class(u.SkeletalMeshComponent)
                    if m.get_name().startswith("SkeletalMesh"))
        report.setdefault("sockets", {})[label] = {
            b: (mesh.get_socket_location(b)-bold.get_actor_location()).to_tuple()
            for b in ("hand_l", "hand_r", "head", "foot_l", "foot_r")
        }
        cmd("Shot -nosuffix filename="+(out/(label+".png")).as_posix())

    report["appearance"] = npc(bold).get_editor_property("appearance_ready")
    if tackle:
        pc.set_view_target_with_blend(player, 0.)
        player.set_actor_location(home-V(725,0,-20),False,True)
        pc.set_control_rotation(u.Rotator(yaw=0))
        yield from wait(.7)
        key("W",True)
        yield from wait(.22)
        key("LeftShift",True)
        try:
            yield from until(lambda:(bold.get_actor_location()-player.get_actor_location()).length()<237,4)
            report["speed"]=player.get_velocity().x
            jab()
        finally:
            key("LeftShift",False)
            key("W",False)
        pc.set_view_target_with_blend(camera,0.)
        yield from wait(.29)
        sample("Charge")
        yield from wait(.48)
        sample("Down")
        yield from wait(.23)
        before=hp(bold)
        jab()
        yield from wait(.33)
        sample("Kick")
        yield from wait(.50)
        after=hp(bold)
        yield from wait(1.5)
        sample("Up")
        yield from wait(.3)
        assert report["samples"]["Charge"][1]=="TACKLE",report["samples"]
        assert report["samples"]["Kick"][1].replace("_","")=="GROUNDKICK",report["samples"]
        assert 0<after<before<100
        report["passed"]=True
        return
    sample("Neutral")
    jab()
    yield from wait(.85)
    assert all(state(p) == S.WALKING and hp(p) == 100 for p in people.values())
    assert player.set_actor_location(home-V(100, 0, 0), False, True)
    yield from wait(.25)
    jab()
    yield from until(lambda: hp(bold) < 100)
    pc.get_editor_property("wanted").clear_wanted()
    sample("Struck")
    assert hp(bold) == 80 and state(bold) == S.FIGHTING
    key("RightMouseButton", True)
    yield from wait(.65)
    sample("Windup")
    yield from wait(.55)  # first swing has made contact, guard stays held
    sample("Guard")
    assert abs(hp(player)-200) < .01 and move() == M.GUARD
    key("RightMouseButton", False)
    yield from until(lambda: hp(player) < 200)
    sample("SecondPunch")
    assert abs(hp(player)-188) < .01 and move() == M.HIT
    assert bold.get_component_by_class(u.SDBFightComponent).get_editor_property("move") == M.LEFT_HOOK
    yield from wait(1.30)
    key("SpaceBar", True)
    yield from until(lambda: move() == M.DODGE)
    key("SpaceBar", False)
    yield from until(fight.can_counter)
    sample("Dodge")
    jab()
    yield from until(lambda: move() == M.COUNTER)
    yield from until(lambda: hp(bold) == 36)
    pc.get_editor_property("wanted").clear_wanted()
    sample("Counter")
    assert abs(hp(player)-188) < .01
    yield from wait(.45)
    jab()
    yield from until(lambda: hp(bold) == 16)
    sample("LowHealth")
    assert state(bold) in (S.STARTLED, S.FLEEING)
    for role, expected in (("NORMAL", S.DEFENDING), ("TIMID", S.STARTLED)):
        citizen = people[role]
        assert state(citizen) == S.WALKING
        assert player.set_actor_location(citizen.get_actor_location()-V(100,0,0), False, True)
        yield from wait(.92)
        jab()
        yield from until(lambda: hp(citizen) == 80)
        pc.get_editor_property("wanted").clear_wanted()
        sample(role)
        assert state(citizen) == expected
    yield from wait(.9)
    assert abs(hp(player)-188) < .01
    assert report["sockets"]["Guard"]["hand_r"][0] < -45
    assert report["sockets"]["SecondPunch"]["hand_l"][0] < -45
    # Keep the isolated encounter alive while sampling the body and the dropped weapon.
    wanted = pc.get_editor_property("wanted")
    wanted.clear_wanted()
    # Trace the actual civilian body, then watch it come to rest after a point hit.
    victim = people["TIMID"]
    body = next(m for m in victim.get_components_by_class(u.SkeletalMeshComponent)
                if m.get_name().startswith("SkeletalMesh"))
    head = body.get_socket_location("head")+V(0,0,4)
    axis = victim.get_actor_forward_vector()*65
    hit = u.SDBVehicleDamageComponent.trace_weapon(world, head-axis, head+axis, player, None)
    bone = hit.to_tuple()[11]
    health = victim.get_component_by_class(u.SDBHealthComponent)
    damage = health.get_bullet_damage(20, bone)
    report["headshot"] = [str(bone), damage]
    assert hit.to_tuple()[10] == body and str(bone) == "head" and damage == hp(victim)
    g.apply_point_damage(victim, damage, victim.get_actor_forward_vector(), hit, pc, player, None)
    assert not health.is_alive()
    wanted.clear_wanted()
    yield from wait(3.)
    resting = body.get_socket_location("pelvis")
    yield from wait(1.5)
    report["drift_cm"] = (resting-body.get_socket_location("pelvis")).length()
    report["resting"] = [resting.to_tuple(),body.get_socket_location("pelvis").to_tuple()]

    # Spend reserve ammunition and collect the integration enemy's dropped rifle.
    enemy = next(p for p in g.get_all_actors_of_class(world,u.Pawn)
                 if (brain := p.get_component_by_class(u.SDBEnemyComponent)) and brain.is_rifle_enemy())
    rifle = enemy.get_controller().get_component_by_class(u.SDBWeaponComponent)
    rifle.equip_weapon(0)
    weapons = pc.get_editor_property("weapons")
    pc.set_view_target_with_blend(player, 0.)
    pc.set_control_rotation(u.Rotator(yaw=140,pitch=42))
    yield from wait(1.)
    drop = next(a for a in g.get_all_actors_of_class(world,u.SDBWeaponActor) if a.get_owner()==enemy)
    weapons.equip_weapon(next(i for i,d in enumerate(weapons.weapon_definitions)
                              if d.weapon_type==rifle.get_definition().weapon_type))
    yield from wait(1.8)
    full = weapons.get_reserve_ammo()
    key("LeftMouseButton",True)
    yield from wait(.75)
    key("LeftMouseButton",False)
    yield from wait(.65)
    weapons.reload()
    yield from wait(3.)
    before = weapons.get_reserve_ammo()
    assert before < full
    # Stay inside corpse cleanup range but outside the pickup radius.
    assert enemy.set_actor_location(home+V(-600,0,0),False,True)
    assert player.set_actor_location(home+V(-1000,0,0),False,True)
    yield from wait(.65)
    report["drop_distance_cm"] = (player.get_actor_location()-drop.get_actor_location()).length()
    assert 150 < report["drop_distance_cm"] < 3500
    g.apply_damage(enemy, 500, pc, player, None)
    assert not hp(enemy) and u.SystemLibrary.is_valid(drop) and not drop.get_owner()
    yield from wait(1.6)
    assert u.SystemLibrary.is_valid(drop) and not drop.get_owner()
    player.set_actor_location(drop.get_actor_location()+V(0,0,105),False,True)
    yield from wait(.8)
    report["ammo"] = [full,before,weapons.get_reserve_ammo()]
    assert not u.SystemLibrary.is_valid(drop) and weapons.get_reserve_ammo() > before
    assert report["drift_cm"] < 4.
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
