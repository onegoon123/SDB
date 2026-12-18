"""Exercise ordinary rifle AI against the saved combat arena in PIE."""

import json
from pathlib import Path
import runpy
import time
import traceback
import unreal as u


ROOT = Path(u.Paths.project_dir()).resolve().parent
arena = runpy.run_path(str(Path(__file__).with_name("Setup-CombatArena.py")))
MAP = arena["MAP"]
V = u.Vector
LEVEL = u.get_editor_subsystem(u.LevelEditorSubsystem)
EDITOR = u.get_editor_subsystem(u.UnrealEditorSubsystem)
STATE = u.SDBEnemyState
WEAPON = u.SDBWeaponState
REPORT = {"passed": False, "checks": []}
STARTED = time.monotonic()


def wait_until(condition, message, timeout=12):
    end = time.monotonic() + timeout
    while not condition():
        if time.monotonic() >= end:
            raise AssertionError(message)
        yield


def wait_game_seconds(world, seconds):
    end = u.GameplayStatics.get_time_seconds(world) + seconds
    while u.GameplayStatics.get_time_seconds(world) < end:
        yield


def verify_saved(world):
    assert world.get_world_settings().get_editor_property("default_game_mode") == u.EditorAssetLibrary.load_blueprint_class(
        "/Game/Core/BP_SDBGameMode")
    starts = u.GameplayStatics.get_all_actors_of_class(world, u.TargetPoint)
    assert len([m for m in starts if m.actor_has_tag(arena["RIFLE_START"])]) == len(arena["RIFLES"])
    assert len([m for m in starts if m.actor_has_tag(arena["PISTOL_START"])]) == 1
    assert len(u.GameplayStatics.get_all_actors_of_class(world, u.SDBDrivableVehicle)) == len(arena["VEHICLE_COVER"])
    assert len(u.GameplayStatics.get_all_actors_of_class(world, u.PlayerStart)) == 1
    assert len(u.GameplayStatics.get_all_actors_of_class(world, u.NavMeshBoundsVolume)) == 1


def editor_nav_ready(world):
    start = u.GameplayStatics.get_actor_of_class(world, u.PlayerStart)
    recast = u.GameplayStatics.get_actor_of_class(world, u.RecastNavMesh)
    nav = next((system for system in u.ObjectIterator(u.NavigationSystemV1) if system.get_outer() == world), None)
    return nav and recast and nav.call_method(
        "K2_ProjectPointToNavigation", (start, start.get_actor_location(), recast, None, V(40, 40, 150))) is not None


def run(editor_world):
    yield from wait_until(lambda: editor_nav_ready(editor_world), "The arena navmesh is unavailable", 20)
    assert hasattr(STATE, "WATCHING_LAST_SEEN") and hasattr(STATE, "SEARCHING"), "PIE loaded the previous enemy module"
    LEVEL.editor_request_begin_play()
    yield from wait_until(lambda: EDITOR.get_game_world() is not None, "PIE did not start")
    world = EDITOR.get_game_world()
    pc = u.GameplayStatics.get_player_controller(world, 0)
    player = pc.get_controlled_pawn()
    actors = u.GameplayStatics.get_all_actors_of_class(world, u.Pawn)
    enemies = [(pawn, brain, pawn.get_controller().get_component_by_class(u.SDBWeaponComponent))
               for pawn in actors if (brain := pawn.get_component_by_class(u.SDBEnemyComponent))
               and brain.is_rifle_enemy()]
    assert len(enemies) == len(arena["RIFLES"]) and all(rifle for _, _, rifle in enemies)
    pistol_enemies = [brain for pawn in actors if (brain := pawn.get_component_by_class(u.SDBEnemyComponent))
                     and brain.is_pistol_enemy()]
    assert len(pistol_enemies) == 1, "The saved pistol marker did not spawn its enemy"
    # Isolate the rifle encounter for its existing state-machine checks.
    pistol_enemies[0].set_component_tick_enabled(False)
    REPORT["rifle_enemies"] = len(enemies)
    home = {pawn.get_name(): pawn.get_actor_location() for pawn, _, _ in enemies}
    player.set_editor_property("can_be_damaged", False)
    out_of_range = V(1810, 1080, 94)
    assert player.set_actor_location(out_of_range, False, True)
    yield from wait_until(lambda: all(rifle.get_editor_property("weapon_state") == WEAPON.READY
                                     for _, _, rifle in enemies), "The NPCs did not finish drawing their rifles", 8)
    yield from wait_until(lambda: all(b.get_enemy_state() not in (STATE.TAKING_COVER, STATE.IN_COVER)
                                      for _, b, _ in enemies), "Opening cover did not clear")
    assert all(rifle.get_editor_property("shots_fired") == 0 for _, _, rifle in enemies)
    REPORT["checks"].append("Equipped without firing while the test player stayed out of range")

    # Use the open perimeter for this direct-fire regression. Test-ArenaCover-PIE
    # exercises all four saved starts together in the central area.
    pawn, brain, rifle = min(enemies, key=lambda e: e[0].get_actor_location().y)
    for other_pawn, other_brain, _ in enemies:
        if other_pawn != pawn:
            other_brain.set_component_tick_enabled(False)
    assert pawn.set_actor_location(V(-810, -1000, 94), False, True)
    origin = pawn.get_actor_location()
    assert player.set_actor_location(V(680, -1000, 94), False, True)
    yield from wait_until(lambda: any(brain.get_enemy_state() == STATE.WINDUP for _, brain, _ in enemies),
                          "No NPC approached and aimed")
    assert (pawn.get_actor_location() - origin).length() > 50
    REPORT["tested_enemy"] = pawn.get_name()
    REPORT["checks"].append("Approached on the navmesh and aimed")

    def shots():
        return rifle.get_editor_property("shots_fired")

    def weapon_state():
        return rifle.get_editor_property("weapon_state")

    assert shots() == 0 and rifle.is_aiming()
    aim_before_loss = rifle.get_aim_target_world()
    position_before_loss = pawn.get_actor_location()
    midpoint = (pawn.get_actor_location() + player.get_actor_location()) * .5
    obstacle = u.SDBWeaponEditorLibrary.spawn_weapon_test_obstacle(pc, midpoint)
    assert obstacle, "Could not create the temporary sight blocker"
    obstacle.set_actor_scale3d(V(1.2, 1.2, 1.8))
    obstacle.get_component_by_class(u.StaticMeshComponent).set_collision_enabled(u.CollisionEnabled.QUERY_ONLY)
    yield from wait_until(lambda: brain.get_enemy_state() == STATE.WATCHING_LAST_SEEN,
                          "The rifle NPC did not switch to the last seen point")
    assert rifle.is_aiming() and (rifle.get_aim_target_world() - aim_before_loss).length() < 25
    assert (pawn.get_actor_location() - position_before_loss).length() < 35
    health = player.get_component_by_class(u.SDBHealthComponent)
    health_before = health.get_health()
    player.set_editor_property("can_be_damaged", True)

    # Frame the muzzle and the front of the cover so the world-space streak is visible.
    u.SystemLibrary.execute_console_command(world, "Summon /Script/Engine.CameraActor", pc)
    camera = u.GameplayStatics.get_actor_of_class(world, u.CameraActor)
    direction = (midpoint - position_before_loss).normal()
    side = V(-direction.y, direction.x, 0)
    focus = (position_before_loss + midpoint) * .5 + V(0, 0, 30)
    view = focus + side * 420 + V(0, 0, 190)
    camera.set_actor_location_and_rotation(view, u.MathLibrary.find_look_at_rotation(view, focus), False, True)
    pc.set_view_target_with_blend(camera, 0)

    yield from wait_until(lambda: shots() > 0, "The rifle NPC did not shoot at the last seen point", 3)
    tracers = [mesh for mesh in u.ObjectIterator(u.StaticMeshComponent)
               if mesh.get_name().startswith("SDBEnemyBulletTracer") and mesh.get_outer() == world]
    assert tracers, "A cover round was fired without a visible enemy tracer component"
    for mesh in tracers:
        tip = mesh.get_world_location() + mesh.get_forward_vector() * (mesh.get_world_transform().scale3d.x * 50)
        assert (tip - midpoint).dot(direction) <= 5, "The tracer continued past the cover"
    capture = ROOT / ".setup/Enemy-CoverTracer.png"
    u.SystemLibrary.execute_console_command(world, f'HighResShot 960x540 filename="{capture.as_posix()}"', pc)
    yield from wait_until(lambda: shots() == 3, "The rifle NPC did not finish its three cover rounds", 3)
    yield from wait_game_seconds(world, 1.4)
    assert shots() == 3 and health.get_health() == health_before
    assert brain.get_enemy_state() == STATE.WATCHING_LAST_SEEN and rifle.is_aiming()
    REPORT["cover_shots"] = shots()
    REPORT["cover_tracers"] = len(tracers)
    REPORT["checks"].append("Fired visible tracers into full cover, then held aim without dealing damage")

    player.set_editor_property("can_be_damaged", False)
    pc.set_view_target_with_blend(player, 0)
    obstacle.destroy_actor()
    yield from wait_until(lambda: shots() > 3, "The rifle NPC did not resume direct fire")
    assert brain.get_enemy_state() not in (STATE.WATCHING_LAST_SEEN, STATE.INVESTIGATING, STATE.SEARCHING)
    assert not pawn.get_component_by_class(u.CharacterMoverComponent).is_crouching()
    REPORT["checks"].append("Reacquired the player and resumed aimed fire before the watch elapsed")

    yield from wait_until(lambda: weapon_state() == WEAPON.RELOADING, "The empty rifle did not reload", 18)
    assert shots() == 6 and rifle.get_ammo() == 0
    yield from wait_until(lambda: weapon_state() == WEAPON.READY, "The reload did not finish", 8)
    assert rifle.get_ammo() == 6 and rifle.get_reserve_ammo() == 12
    REPORT["checks"].append("Reloaded after firing six rounds without a crouch routine")

    last_shots = shots()
    enemy_at_loss = pawn.get_actor_location()
    last_seen = player.get_actor_location()
    corners = [V(x, y, 94) for x in (-1820, 1820) for y in (-1060, 1060)]
    retreat = max(corners, key=lambda point: min((point - enemy_at_loss).length(), (point - last_seen).length()))
    assert min((retreat - enemy_at_loss).length(), (retreat - last_seen).length()) > 1800
    REPORT["retreat_cm"] = retreat.to_tuple()
    assert player.set_actor_location(retreat, False, True)
    yield from wait_until(lambda: brain.get_enemy_state() == STATE.WATCHING_LAST_SEEN, "The NPC did not start its watch")
    watch_started = u.GameplayStatics.get_time_seconds(world)
    watch_origin = pawn.get_actor_location()
    watch_target = rifle.get_aim_target_world()
    assert (watch_target - last_seen).length() < 100, "The last exposed aim point was away from the player"
    while brain.get_enemy_state() == STATE.WATCHING_LAST_SEEN and u.GameplayStatics.get_time_seconds(world) - watch_started < 16:
        assert rifle.is_aiming(), "The NPC lowered its rifle during the watch"
        assert shots() == last_shots, f"The NPC fired after the player retreated out of range: {last_shots} -> {shots()}"
        assert (rifle.get_aim_target_world() - watch_target).length() < 15, "The NPC aimed away from the last seen position"
        assert (pawn.get_actor_location() - watch_origin).length() < 35, "The NPC moved during the watch"
        yield
    duration = u.GameplayStatics.get_time_seconds(world) - watch_started
    assert 4.85 <= duration <= 15.35 and brain.get_enemy_state() == STATE.INVESTIGATING, f"Unexpected watch duration or exit: {duration}"
    REPORT["watch_seconds"] = round(duration, 2)
    REPORT["checks"].append("Stayed in place and aimed for five to fifteen seconds")
    yield from wait_until(lambda: brain.get_enemy_state() == STATE.SEARCHING, "The NPC did not investigate the last seen location", 16)
    search_origin = pawn.get_actor_location()
    REPORT["investigation_error_cm"] = round((search_origin - last_seen).length(), 1)
    assert REPORT["investigation_error_cm"] < 140, "The NPC began searching away from the last seen position"
    yield from wait_until(lambda: (pawn.get_actor_location() - search_origin).length() >= 100
                          and brain.get_enemy_state() == STATE.SEARCHING, "The NPC did not sweep the nearby area", 10)
    REPORT["checks"].append("Reached the last seen location and moved through its surroundings")
    yield from wait_until(lambda: brain.get_enemy_state() == STATE.RETURNING, "The NPC did not finish its search", 22)
    yield from wait_until(lambda: brain.get_enemy_state() == STATE.IDLE, "The NPC did not return to its start", 18)
    assert shots() == last_shots and (pawn.get_actor_location() - home[pawn.get_name()]).length() < 120
    REPORT["checks"].append("Returned after searching without firing at the hidden player")
    REPORT["passed"] = True


def tick(_delta):
    try:
        if time.monotonic() - STARTED > 105:
            raise TimeoutError("Combat arena PIE timed out")
        next(scenario)
        return
    except StopIteration:
        u.log("SDB_COMBAT_ARENA_PIE_FINISHED")
    except Exception:
        REPORT["error"] = traceback.format_exc()
        u.log_error(REPORT["error"])
    u.unregister_slate_post_tick_callback(handle)
    directory = ROOT / ".setup"
    directory.mkdir(exist_ok=True)
    (directory / "CombatArenaPIE.json").write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    if LEVEL.is_in_play_in_editor():
        LEVEL.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


if LEVEL.is_in_play_in_editor():
    raise RuntimeError("Stop PIE before verifying the combat arena")
world = EDITOR.get_editor_world()
if not world or world.get_path_name().split(".", 1)[0] != MAP:
    if u.EditorLoadingAndSavingUtils.get_dirty_map_packages() or not LEVEL.load_level(MAP):
        raise RuntimeError(f"Could not open {MAP}")
world = EDITOR.get_editor_world()
verify_saved(world)
u.EditorPythonScripting.set_keep_python_script_alive(True)
scenario = run(world)
handle = u.register_slate_post_tick_callback(tick)
