"""Rendered cover encounters, also used by Test-RifleCover-PIE.py."""
import json
from pathlib import Path
import time
import traceback

import unreal as u


G = u.GameplayStatics
V = u.Vector
E = u.SDBEnemyState
LEVEL = u.get_editor_subsystem(u.LevelEditorSubsystem)
EDITOR = u.get_editor_subsystem(u.UnrealEditorSubsystem)
MAP = "/Game/Maps/L_SDB_CombatArena"
OUT = Path(u.Paths.project_dir()).resolve().parent / ".setup"
RIFLE = globals().get("TEST_RIFLE_COVER", False)
report = dict(passed=False, weapon="Rifle" if RIFLE else "Pistol")


def until(predicate, message):
    end = time.monotonic() + 25
    while not predicate():
        if time.monotonic() > end:
            raise AssertionError(message)
        yield


def run():
    yield from until(EDITOR.get_game_world, "PIE did not start")
    world = EDITOR.get_game_world()
    pc = G.get_player_controller(world, 0)
    player = pc.get_controlled_pawn()
    player.set_editor_property("can_be_damaged", False)
    groups = "ViewDistance AntiAliasing Shadow GlobalIllumination Reflection PostProcess Texture Effects Foliage Shading Landscape"
    report["groups"] = {n: u.SystemLibrary.get_console_variable_int_value("sg." + n + "Quality") for n in groups.split()}
    assert set(report["groups"].values()) == {2}
    enemies = [(a, b) for a in G.get_all_actors_of_class(world, u.Pawn)
               if (b := a.get_component_by_class(u.SDBEnemyComponent))]
    rifles = [entry for entry in enemies if entry[1].is_rifle_enemy()]
    pistol = next(entry for entry in enemies if entry[1].is_pistol_enemy())
    # A first-tick cover move can already be running when the editor callback
    # starts. Let those moves finish with the player out of sight.
    assert player.set_actor_location(V(1810, 1080, 94), False, True)
    yield from until(lambda: all(p.get_controller().get_component_by_class(u.SDBWeaponComponent).weapon_state
                               == u.SDBWeaponState.READY for p, _ in enemies), "NPCs did not equip")
    yield from until(lambda: all(b.get_enemy_state() not in (E.TAKING_COVER, E.IN_COVER)
                                 for _, b in enemies), "Opening cover did not clear")
    for i, (p, b) in enumerate(enemies):
        b.set_component_tick_enabled(False)
        assert p.set_actor_location(V(1000 + 180 * i, -1000, 94), False, True)
    u.SystemLibrary.execute_console_command(world, "Summon /Script/Engine.CameraActor", pc)
    camera = G.get_actor_of_class(world, u.CameraActor)
    pc.set_view_target_with_blend(camera, 0.)
    now = lambda: G.get_time_seconds(world)

    def wait(seconds):
        end = now() + seconds
        yield from until(lambda: now() > end, "Stopped advancing")

    def shot(name):
        prefix = "RifleCover" if RIFLE else "Cover"
        path = OUT / f"{prefix}-{name}.png"
        u.SystemLibrary.execute_console_command(world, f'HighResShot 960x540 filename="{path.as_posix()}"', pc)

    def encounter(name, start, target, view):
        # Fresh rifle per encounter so the six-round magazine is full at entry.
        pawn, brain = rifles.pop() if RIFLE else pistol
        weapon = pawn.get_controller().get_component_by_class(u.SDBWeaponComponent)
        gun = next(a for a in G.get_all_actors_of_class(world, u.SDBWeaponActor) if a.get_owner() == pawn)
        mesh = gun.get_editor_property("root_component").get_attach_parent()
        overlay = mesh.get_post_process_instance()
        if RIFLE:
            assert weapon.get_ammo() == 6 and overlay.get_cover_weight() == 0
        assert pawn.set_actor_location(start, False, True)
        assert player.set_actor_location(target, False, True)
        brain.set_component_tick_enabled(True)
        camera.set_actor_location_and_rotation(view, u.MathLibrary.find_look_at_rotation(view, start + (target-start)*.16), False, True)
        t0 = now()
        samples = report[name] = []
        entered = fired = None
        prev = weapon.shots_fired
        cover_shots = report[name + "_cover_shots"] = []
        last = -1
        while now() - t0 < 11.:
            elapsed = now() - t0
            pos = pawn.get_actor_location()
            head = mesh.get_socket_location("head")
            state = brain.get_enemy_state()
            if elapsed > last + .15 or weapon.shots_fired != prev:
                samples.append([round(elapsed, 2), str(state).split(".")[-1].split(":")[0],
                                round(pos.x), round(pos.y), round(head.x), round(head.y), round(head.z),
                                round(overlay.get_cover_weight(), 2), brain.is_low_cover(), weapon.shots_fired])
                last = elapsed
            if state == E.IN_COVER and elapsed > .15 and entered is None:
                entered = now()
                focus = pos + V(0, 0, 15)
                camera.set_actor_location_and_rotation(view, u.MathLibrary.find_look_at_rotation(view, focus), False, True)
            if state == E.IN_COVER and overlay.is_fire_pose_ready():
                forward = (weapon.get_aim_target_world() - gun.get_actor_location()).normal()
                report.setdefault(name + "_ready", []).append([round(elapsed, 2), weapon.get_ammo(),
                    round(forward.dot(gun.get_actor_forward_vector()), 3), round(mesh.get_socket_rotation("root").yaw, 2)])
            if entered and state == E.IN_COVER and not report.get(name + "_hidden") and now() - entered > .34:
                report[name + "_hidden"] = head.to_tuple()
                shot(name + "-hidden")
            if weapon.shots_fired != prev:
                if state == E.IN_COVER:
                    cover_shots.append(round(elapsed, 3))
                if state == E.IN_COVER and fired is None:
                    fired = now()
                    report[name + "_shot"] = dict(low=brain.is_low_cover(), weight=overlay.get_cover_weight(),
                                                   head=head.to_tuple(), movement=(pos-start).length())
                    shot(name + "-aim")
                prev = weapon.shots_fired
            if fired and now() > fired + ((4.2 if RIFLE else 3.2) if name == "sedan" else 1.45):
                break
            yield
        if not fired:
            shot(name + "-failed")
            yield from wait(.25)
        if RIFLE and name == "sedan" and len(cover_shots) == 6:
            yield from until(lambda: weapon.weapon_state == u.SDBWeaponState.RELOADING, "Missing rifle reload")
            yield from wait(.45)
            assert brain.get_enemy_state() == E.IN_COVER and overlay.get_cover_weight() > .99
            assert mesh.get_socket_location("head").z < report["sedan_shot"]["head"][2] - 35
            shot("sedan-reload")
            yield from until(lambda: weapon.weapon_state == u.SDBWeaponState.READY, "Rifle reload stuck")
            report["reload"] = [weapon.get_ammo(), weapon.get_reserve_ammo()]
            yield from until(lambda: weapon.shots_fired > prev, "No shot after reload")
            assert brain.get_enemy_state() == E.IN_COVER and overlay.get_cover_weight() > .99
            report["resumed_after_reload"] = True
        if RIFLE and name != "low":
            brain.set_component_tick_enabled(False)
        return brain, overlay

    yield from wait(.5)
    yield from encounter("wall", V(350, 185, 94), V(950, 185, 94), V(765, 192, 136))
    barrier = u.SDBWeaponEditorLibrary.spawn_weapon_test_obstacle(pc, V(-1400, -640, 53))
    barrier.set_actor_scale3d(V(2.7, .45, 1.06))
    barrier.get_component_by_class(u.StaticMeshComponent).set_collision_profile_name("BlockAll")
    brain, overlay = yield from encounter("low", V(-1400, -850, 94), V(-1400, -210, 94), V(-1660, -610, 175))
    barrier.destroy_actor()
    yield from wait(.5)
    report["released"] = overlay.get_cover_weight() == 0
    if RIFLE:
        brain.set_component_tick_enabled(False)
    sedan = next(a for a in G.get_all_actors_of_class(world, u.SDBDrivableVehicle)
                 if a.get_actor_label() == "Arena sedan B")
    center = sedan.get_actor_location()
    yield from encounter("sedan", V(center.x - 305, center.y + 268, 94),
                         V(center.x + 335, center.y + 268, 94), V(center.x + 55, center.y + 454, 188))
    for name in ("wall", "low", "sedan"):
        assert name + "_shot" in report, name
        assert report[name + "_shot"]["weight"] > .99
        assert all((V(x, y, 0) - V(hx, hy, 0)).length() < 65
                   for _, _, x, y, hx, hy, *_ in report[name]), "Pose escaped the capsule"
    assert not report["wall_shot"]["low"] and report["wall_shot"]["movement"] > 40
    assert report["low_shot"]["low"] and report["low_shot"]["head"][2] - report["low_hidden"][2] > 35
    assert report["released"]
    assert len([r for r in report["sedan_ready"] if r[2] > .98]) > 1
    assert len({r[-1] for r in report["sedan"] if r[1] == "IN_COVER"}) >= 3
    if RIFLE:
        for name in ("wall", "low", "sedan"):
            times = report[name + "_cover_shots"]
            assert len(times) == (6 if name == "sedan" else 3), (name, times)
            assert times[2] - times[0] < 1.1
        assert times[3] - times[2] > 1.8 and times[5] - times[3] < 1.1
        assert report["reload"] == [6, 12]
    report["passed"] = True


def tick(_dt):
    try:
        next(scenario)
        return
    except StopIteration:
        pass
    except Exception:
        report["error"] = traceback.format_exc()
        u.log_error(report["error"])
    u.unregister_slate_post_tick_callback(handle)
    (OUT / (report["weapon"] + "CoverPIE.json")).write_text(json.dumps(report, indent=2), encoding="utf-8")
    if LEVEL.is_in_play_in_editor():
        LEVEL.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


assert not LEVEL.is_in_play_in_editor()
if EDITOR.get_editor_world().get_package().get_name() != MAP:
    assert not u.EditorLoadingAndSavingUtils.get_dirty_map_packages() and LEVEL.load_level(MAP)
u.EditorPythonScripting.set_keep_python_script_alive(True)
scenario = run()
handle = u.register_slate_post_tick_callback(tick)
LEVEL.editor_request_begin_play()
