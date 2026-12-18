"""Run in the interactive Editor with -ExecutePythonScript; test edits stay in PIE."""

import json
import time
import traceback
from pathlib import Path

import unreal


MAP = "/Game/Maps/L_SDB_Integration"
LEVEL = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
EDITOR = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
REPORT = {"passed": False, "checks": []}
OUTPUT = Path(unreal.Paths.project_dir()).resolve().parent / ".setup" / "EnemyPIE.json"
STATE = unreal.SDBEnemyState


def check(condition, message):
    if not condition:
        raise AssertionError(message)
    REPORT["checks"].append(message)
    unreal.log("SDB_ENEMY_TEST: " + message)


def until(condition, timeout, message):
    deadline = time.monotonic() + timeout
    while not condition():
        if time.monotonic() >= deadline:
            raise TimeoutError(message)
        yield


def wait(seconds):
    deadline = time.monotonic() + seconds
    yield from until(lambda: time.monotonic() >= deadline, seconds + 1, "Wait timed out")


def pawns_with_enemies(world):
    return [pawn for pawn in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.Pawn)
            if (enemy := pawn.get_component_by_class(unreal.SDBEnemyComponent)) and not enemy.is_rifle_enemy()]


def run():
    start, = [actor for actor in unreal.GameplayStatics.get_all_actors_of_class(EDITOR.get_editor_world(), unreal.TargetPoint)
              if actor.actor_has_tag("SDB.EnemyStart")]
    yield from until(lambda: unreal.NavigationSystemV1.project_point_to_navigation(EDITOR.get_editor_world(),
        start.get_actor_location(), None, None, unreal.Vector(100, 100, 300)) is not None, 60,
        "NavMesh does not cover the saved enemy start")
    LEVEL.editor_request_begin_play()
    yield from until(lambda: EDITOR.get_game_world() is not None, 30, "PIE world did not start")
    world = EDITOR.get_game_world()
    pc = unreal.GameplayStatics.get_player_controller(world, 0)
    yield from until(lambda: pc.get_controlled_pawn() and len(pawns_with_enemies(world)) == 1,
                     10, "Expected a player and one melee enemy")
    player = pc.get_controlled_pawn()
    enemy, = pawns_with_enemies(world)
    behavior = enemy.get_component_by_class(unreal.SDBEnemyComponent)
    enemy_health = enemy.get_component_by_class(unreal.SDBHealthComponent)
    health = player.get_component_by_class(unreal.SDBHealthComponent)
    home = enemy.get_actor_location()
    camera = pc.get_editor_property("player_camera_manager")
    weapons = pc.get_editor_property("weapons")

    def key(name, pressed):
        unreal.SDBWeaponEditorLibrary.send_test_key(pc, name, pressed)

    def tap(name):
        key(name, True)
        yield
        key(name, False)
        yield

    def move_player(point):
        if not player.set_actor_location(point, False, True):
            raise AssertionError("Could not position the test Pawn")
        yield from wait(0.16)
        if (point - player.get_actor_location()).length() > 130:
            raise AssertionError("GASP did not retain the test position")

    def aim_at_enemy():
        aim_point = enemy.get_actor_location() + unreal.Vector(0, 0, 12)
        rotation = unreal.MathLibrary.find_look_at_rotation(camera.get_camera_location(), aim_point)
        pc.set_control_rotation(rotation)

    check(isinstance(enemy.get_controller(), unreal.AIController) and enemy != player,
          "Saved enemy marker spawns a separate AI-controlled GASP Pawn")
    check(health.get_health() == 200 and enemy_health.get_health() == 100, "Player and enemy start with independent health")
    check(behavior.get_enemy_state() == STATE.IDLE, "Enemy waits while the player is outside detection range")

    wall = unreal.GameplayStatics.get_all_actors_of_class(world, unreal.SDBWeaponTarget)[0]
    wall.set_actor_scale3d(unreal.Vector(0.7, 3.0, 3.0))
    wall.set_actor_location(home + unreal.Vector(-400, 0, 40), False, True)
    yield from move_player(home + unreal.Vector(-800, 0, 0))
    yield from wait(0.5)
    check(behavior.get_enemy_state() == STATE.IDLE and (home - enemy.get_actor_location()).length() < 80,
          "Wall blocks enemy detection")
    wall.destroy_actor()
    yield from until(lambda: behavior.get_enemy_state() == STATE.PURSUING and (enemy.get_actor_location() - home).length() > 150,
                     8, "Enemy did not chase the visible player")
    check(True, "Enemy detects a visible player and moves along the NavMesh")

    yield from until(lambda: behavior.get_enemy_state() == STATE.WINDUP, 8, "Enemy did not telegraph its attack")
    yield from move_player(home + unreal.Vector(-1300, 0, 0))
    yield from until(lambda: behavior.get_enemy_state() == STATE.RECOVERING, 2, "Attack did not enter recovery")
    check(health.get_health() == 200, "Leaving attack range during the windup avoids damage")
    yield from until(lambda: health.get_health() < 200, 10, "Enemy did not damage the active player")
    check(health.get_health() == 180, "One close attack removes exactly 20 HP")

    yield from move_player(home + unreal.Vector(-3800, 0, 0))
    yield from until(lambda: behavior.get_enemy_state() == STATE.IDLE and (enemy.get_actor_location() - home).length() <= 120,
                     10, "Enemy did not return to its start after losing the active target")
    check(True, "Enemy returns to its start after losing the target")

    yield from move_player(home + unreal.Vector(-1700, 0, 0))
    yield from tap("Two")
    yield from until(lambda: weapons.get_editor_property("weapon_state") == unreal.SDBWeaponState.READY, 6, "Rifle did not draw")
    key("RightMouseButton", True)
    for _ in range(8):
        aim_at_enemy()
        yield from wait(0.04)
    key("LeftMouseButton", True)
    yield from until(lambda: enemy_health.get_health() < 100, 3, "Real rifle fire did not register a hit on the enemy")
    check(True, "Existing rifle input and hitscan damage the live enemy")
    deadline = time.monotonic() + 5
    while enemy_health.is_alive() and time.monotonic() < deadline:
        aim_at_enemy()
        yield
    key("LeftMouseButton", False)
    key("RightMouseButton", False)
    capsule = enemy.get_component_by_class(unreal.CapsuleComponent)
    check(behavior.get_enemy_state() == STATE.DEFEATED
          and capsule.get_collision_response_to_channel(unreal.CollisionChannel.ECC_VISIBILITY) == unreal.CollisionResponseType.ECR_IGNORE
          and capsule.get_collision_response_to_channel(unreal.CollisionChannel.ECC_PAWN) == unreal.CollisionResponseType.ECR_IGNORE,
          "Lethal gunfire stops the AI and the corpse no longer blocks shots or pawns")
    defeat_height = enemy.get_actor_location().z
    mesh = next(mesh for mesh in enemy.get_components_by_class(unreal.SkeletalMeshComponent)
                if mesh.get_name().startswith("SkeletalMesh") and mesh.get_anim_instance())
    yield from until(lambda: mesh.get_anim_instance().is_any_montage_playing(), .5,
                     "The enemy never started its directional death montage")
    yield from wait(1.0)
    check(abs(enemy.get_actor_location().z - defeat_height) < 40,
          "The corpse remains supported by the floor while the montage plays")
    yield from until(lambda: not pawns_with_enemies(world), 4, "Defeated enemy was not removed")
    check(True, "Defeated enemy is removed from the map")

    unreal.GameplayStatics.apply_damage(player, 200, None, None, None)
    check(not health.is_alive(), "Player reaches zero HP on lethal damage")
    yield from until(lambda: EDITOR.get_game_world() and EDITOR.get_game_world() != world, 12,
                     "Defeat did not restart the map")
    restarted_world = EDITOR.get_game_world()
    yield from until(lambda: len(pawns_with_enemies(restarted_world)) == 1 and
                     unreal.GameplayStatics.get_player_pawn(restarted_world, 0) is not None,
                     10, "Restart did not restore the encounter")
    new_player = unreal.GameplayStatics.get_player_pawn(restarted_world, 0)
    check(new_player.get_component_by_class(unreal.SDBHealthComponent).get_health() == 200,
          "Single-player restart restores the enemy and player health")
    REPORT["passed"] = True


def tick(_delta):
    try:
        if time.monotonic() - started_at > 180:
            raise TimeoutError("PIE test exceeded 180 seconds")
        next(test)
        return
    except StopIteration:
        unreal.log("SDB_ENEMY_PIE_PASSED")
    except Exception:
        REPORT["error"] = traceback.format_exc()
        unreal.log_error(REPORT["error"])
    unreal.unregister_slate_post_tick_callback(handle)
    OUTPUT.parent.mkdir(parents=True, exist_ok=True)
    OUTPUT.write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    if LEVEL.is_in_play_in_editor():
        LEVEL.editor_request_end_play()
    unreal.EditorPythonScripting.set_keep_python_script_alive(False)


if LEVEL.is_in_play_in_editor() or not LEVEL.load_level(MAP):
    raise RuntimeError("Open the integration map outside PIE before running the test")
unreal.EditorPythonScripting.set_keep_python_script_alive(True)
started_at = time.monotonic()
test = run()
handle = unreal.register_slate_post_tick_callback(tick)
