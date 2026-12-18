"""Verify the saved pistol enemy's weapon, approach, single shots, reload and cover."""

import json
from pathlib import Path
import time
import traceback

import unreal as u


MAP = "/Game/Maps/L_SDB_CombatArena"
LEVEL = u.get_editor_subsystem(u.LevelEditorSubsystem)
EDITOR = u.get_editor_subsystem(u.UnrealEditorSubsystem)
V = u.Vector
REPORT = {"passed": False}
OUTPUT = Path(u.Paths.project_dir()).resolve().parent / ".setup" / "PistolEnemyPIE.json"


def until(condition, message, timeout=10):
    deadline = time.monotonic() + timeout
    while not condition():
        if time.monotonic() >= deadline:
            raise AssertionError(message)
        yield


def wait_game(world, seconds):
    end = u.GameplayStatics.get_time_seconds(world) + seconds
    yield from until(lambda: u.GameplayStatics.get_time_seconds(world) >= end, "PIE stopped advancing")


def run():
    yield from until(lambda: EDITOR.get_game_world(), "PIE did not start")
    world = EDITOR.get_game_world()
    groups = "ViewDistance AntiAliasing Shadow GlobalIllumination Reflection PostProcess Texture Effects Foliage Shading Landscape"
    REPORT["groups"] = {n: u.SystemLibrary.get_console_variable_int_value("sg." + n + "Quality") for n in groups.split()}
    pc = u.GameplayStatics.get_player_controller(world, 0)
    player = pc.get_controlled_pawn()
    enemies = [(pawn, brain) for pawn in u.GameplayStatics.get_all_actors_of_class(world, u.Pawn)
               if (brain := pawn.get_component_by_class(u.SDBEnemyComponent))]
    pistol, brain = next(entry for entry in enemies if entry[1].is_pistol_enemy())
    rifles = [enemy for _, enemy in enemies if enemy.is_rifle_enemy()]
    assert len(enemies) == 4 and len(rifles) == 3
    marker = next(a for a in u.GameplayStatics.get_all_actors_of_class(world, u.TargetPoint)
                  if a.actor_has_tag("SDB.PistolEnemyStart"))
    assert (pistol.get_actor_location() - marker.get_actor_location()).length() < 80
    REPORT["spawned_from_marker"] = True

    # Isolate this encounter from the three rifle enemies.
    for rifle_brain in rifles:
        rifle_brain.set_component_tick_enabled(False)
    weapon = pistol.get_controller().get_component_by_class(u.SDBWeaponComponent)
    assert weapon
    assert player.set_actor_location(V(1760, 980, 94), False, True)
    health = player.get_component_by_class(u.SDBHealthComponent)
    yield from until(lambda: weapon.weapon_state == u.SDBWeaponState.READY, "The enemy did not draw its pistol")
    yield from until(lambda: brain.get_enemy_state() not in (u.SDBEnemyState.TAKING_COVER, u.SDBEnemyState.IN_COVER),
                     "The pistol enemy did not leave its opening cover")
    definition = weapon.get_definition()
    player_definition = next(asset for asset in pc.get_component_by_class(u.SDBWeaponComponent).weapon_definitions
                             if asset.weapon_type == u.SDBWeaponType.PISTOL)
    assert definition != player_definition and definition.weapon_type == u.SDBWeaponType.PISTOL
    assert definition.weapon_mesh == player_definition.weapon_mesh
    assert definition.reload_animation == player_definition.reload_animation
    assert weapon.get_ammo() == 8 and weapon.get_reserve_ammo() == 24
    live_pistol = next(actor for actor in u.GameplayStatics.get_all_actors_of_class(world, u.SDBWeaponActor)
                       if actor.get_owner() == pistol)
    assert live_pistol.get_editor_property("root_component").get_attach_socket_name() == u.Name("hand_r")
    REPORT["pistol_equipped"] = True

    origin = pistol.get_actor_location()
    approach_position = V(665, -1040, 94)
    def has_path():
        recast = u.GameplayStatics.get_actor_of_class(world, u.RecastNavMesh)
        if not recast:
            return False
        path = u.NavigationSystemV1.find_path_to_location_synchronously(
            world, origin - V(0, 0, 90), approach_position - V(0, 0, 90), recast)
        return path is not None and path.is_valid() and not path.is_partial()

    yield from until(has_path, "No navigation path from the saved pistol marker", 8)
    assert player.set_actor_location(approach_position, False, True)

    def shots():
        return weapon.shots_fired

    yield from until(lambda: brain.get_enemy_state() == u.SDBEnemyState.PURSUING,
                     "The pistol enemy did not approach from outside pistol range")
    assert shots() == 0
    character_mesh = live_pistol.get_editor_property("root_component").get_attach_parent()
    overlay = character_mesh.get_post_process_instance()
    timeline = []
    last = None
    deadline = time.monotonic() + 14
    while shots() == 0:
        to_target = weapon.get_aim_target_world() - live_pistol.get_actor_location()
        sample = (str(brain.get_enemy_state()), round((pistol.get_actor_location() - player.get_actor_location()).length() / 25) * 25,
                  round(brain.aim_error_radius, 1), overlay.is_fire_pose_ready(),
                  round(to_target.normal().dot(live_pistol.get_actor_forward_vector()), 2))
        if sample != last:
            timeline.append(sample)
            last = sample
        if time.monotonic() >= deadline:
            REPORT["aim_samples"] = timeline[-30:]
            raise AssertionError("The pistol enemy did not fire in range")
        yield
    assert shots() == 1
    shot_distance = (pistol.get_actor_location() - player.get_actor_location()).length()
    assert shot_distance <= 775 and weapon.get_ammo() == 7
    assert (pistol.get_actor_location() - origin).length() > 100
    REPORT["first_shot_distance_cm"] = round(shot_distance, 1)
    yield from wait_game(world, .5)
    assert shots() == 1, "The pistol enemy fired a burst"
    yield from until(lambda: health.get_health() < 200, "None of the pistol rounds damaged the exposed player")
    assert (200 - health.get_health()) % 10 == 0
    REPORT["single_shots"] = True
    player.set_editor_property("can_be_damaged", False)

    u.SystemLibrary.execute_console_command(world, "Summon /Script/Engine.CameraActor", pc)
    camera = u.GameplayStatics.get_actor_of_class(world, u.CameraActor)
    focus = pistol.get_actor_location() + V(0, 0, 25)
    view = focus + pistol.get_actor_forward_vector() * 210 + pistol.get_actor_right_vector() * 170 + V(0, 0, 50)
    camera.set_actor_location_and_rotation(view, u.MathLibrary.find_look_at_rotation(view, focus), False, True)
    pc.set_view_target_with_blend(camera, 0.0)
    yield from wait_game(world, .15)
    photo = OUTPUT.with_name("Pistol-Enemy.png")
    u.SystemLibrary.execute_console_command(world, f'HighResShot 960x540 filename="{photo.as_posix()}"', pc)

    yield from until(lambda: weapon.weapon_state == u.SDBWeaponState.RELOADING, "Empty pistol did not reload", 20)
    assert shots() == 8 and weapon.get_ammo() == 0
    yield from until(lambda: weapon.weapon_state == u.SDBWeaponState.READY, "Pistol reload did not finish")
    assert weapon.get_ammo() == 8 and weapon.get_reserve_ammo() == 16
    REPORT["reloaded"] = True

    midpoint = (pistol.get_actor_location() + player.get_actor_location()) * .5
    barrier = u.SDBWeaponEditorLibrary.spawn_weapon_test_obstacle(pc, midpoint)
    assert barrier
    barrier.set_actor_scale3d(V(.35, 3, 3))
    barrier.get_component_by_class(u.StaticMeshComponent).set_collision_enabled(u.CollisionEnabled.QUERY_ONLY)
    yield from until(lambda: brain.get_enemy_state() == u.SDBEnemyState.WATCHING_LAST_SEEN,
                     "The pistol enemy did not watch the last seen position")
    before = shots()
    # Regeneration can start ten seconds after the earlier hit, during this
    # check. Verify every frame so a later heal cannot mask a damage event.
    cover_health = [health.get_health()]
    REPORT["health_during_cover"] = cover_health
    player.set_editor_property("can_be_damaged", True)

    def cover_complete():
        current = health.get_health()
        if current != cover_health[-1]:
            cover_health.append(current)
            assert current > cover_health[-2], "Player took damage behind the obstacle"
        return shots() == before + 2

    yield from until(cover_complete, "The pistol enemy did not fire two cover rounds", 3)
    assert weapon.is_aiming()
    REPORT["cover_shots"] = shots() - before
    player.set_editor_property("can_be_damaged", False)
    barrier.destroy_actor()
    yield from until(lambda: shots() > before + 2, "The pistol enemy did not resume after recovering sight")
    REPORT["cover_and_reacquire"] = True

    u.GameplayStatics.apply_damage(pistol, 200, pc, player, None)
    mesh = next(component for component in pistol.get_components_by_class(u.SkeletalMeshComponent)
                if component.get_name().startswith("SkeletalMesh") and component.get_anim_instance())
    assert brain.get_enemy_state() == u.SDBEnemyState.DEFEATED and mesh.is_simulating_physics("pelvis")
    REPORT["defeated_ragdoll"] = True
    REPORT["passed"] = True


def tick(_delta):
    try:
        next(scenario)
        return
    except StopIteration:
        u.log("SDB_PISTOL_ENEMY_PIE_PASSED")
    except Exception:
        REPORT["error"] = traceback.format_exc()
        u.log_error(REPORT["error"])
    u.unregister_slate_post_tick_callback(handle)
    OUTPUT.parent.mkdir(parents=True, exist_ok=True)
    OUTPUT.write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    if LEVEL.is_in_play_in_editor():
        LEVEL.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


world = EDITOR.get_editor_world()
assert not LEVEL.is_in_play_in_editor(), "Stop PIE before verifying the pistol enemy"
if not world or world.get_path_name().split(".", 1)[0] != MAP:
    assert not u.EditorLoadingAndSavingUtils.get_dirty_map_packages() and LEVEL.load_level(MAP)
u.EditorPythonScripting.set_keep_python_script_alive(True)
scenario = run()
handle = u.register_slate_post_tick_callback(tick)
LEVEL.editor_request_begin_play()
