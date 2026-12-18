"""Exercise the saved rifle enemy in interactive PIE via live game input."""

import json
import time
import traceback
from pathlib import Path

import unreal


MAP = "/Game/Maps/L_SDB_Integration"
LEVEL = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
EDITOR = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
STATE = unreal.SDBEnemyState
WEAPON = unreal.SDBWeaponState
REPORT = {"passed": False, "checks": []}
OUTPUT = Path(unreal.Paths.project_dir()).resolve().parent / ".setup" / "RifleEnemyPIE.json"


def check(condition, message):
    if not condition:
        raise AssertionError(message)
    REPORT["checks"].append(message)
    unreal.log(f"SDB_RIFLE_ENEMY_TEST: {message}")


def until(condition, timeout, message):
    deadline = time.monotonic() + timeout
    while not condition():
        if time.monotonic() >= deadline:
            raise TimeoutError(message)
        yield


def wait(seconds):
    deadline = time.monotonic() + seconds
    yield from until(lambda: time.monotonic() >= deadline, seconds + 1, "Wait timed out")


def enemies(world):
    return [(pawn, component) for pawn in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.Pawn)
            if (component := pawn.get_component_by_class(unreal.SDBEnemyComponent))]


def run():
    edit_world = EDITOR.get_editor_world()
    start, = [actor for actor in unreal.GameplayStatics.get_all_actors_of_class(edit_world, unreal.TargetPoint)
              if actor.actor_has_tag("SDB.RifleEnemyStart")]
    yield from until(lambda: unreal.NavigationSystemV1.project_point_to_navigation(edit_world,
        start.get_actor_location(), None, None, unreal.Vector(100, 100, 300)) is not None, 60,
        "NavMesh does not cover the saved rifle enemy start")
    LEVEL.editor_request_begin_play()
    yield from until(lambda: EDITOR.get_game_world() is not None, 30, "PIE world did not start")
    world = EDITOR.get_game_world()
    pc = unreal.GameplayStatics.get_player_controller(world, 0)
    yield from until(lambda: pc.get_controlled_pawn() and len(enemies(world)) == 2, 10,
                     "Expected a player and both enemy types")
    player = pc.get_controlled_pawn()
    enemy, brain = next((pawn, component) for pawn, component in enemies(world) if component.is_rifle_enemy())
    melee, _ = next((pawn, component) for pawn, component in enemies(world) if not component.is_rifle_enemy())
    rifle = enemy.get_controller().get_component_by_class(unreal.SDBWeaponComponent)
    player_weapons = pc.get_editor_property("weapons")
    health = player.get_component_by_class(unreal.SDBHealthComponent)
    home = enemy.get_actor_location()

    def key(name, pressed):
        unreal.SDBWeaponEditorLibrary.send_test_key(pc, name, pressed)

    def tap(name):
        key(name, True)
        yield
        key(name, False)
        yield

    def move_player(point):
        if not player.set_actor_location(point, False, True):
            raise AssertionError("Could not position the test player")
        yield from wait(0.16)
        if (point - player.get_actor_location()).length() > 130:
            raise AssertionError("GASP did not retain the test position")

    def shots():
        return rifle.get_editor_property("shots_fired")

    def weapon_state():
        return rifle.get_editor_property("weapon_state")

    def weapon_actors():
        return [weapon for weapon in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.SDBWeaponActor)
                if weapon.get_owner() == enemy]

    yield from until(lambda: weapon_state() == WEAPON.READY, 7, "Enemy rifle did not finish equipping")
    live_weapon, = weapon_actors()
    root = live_weapon.get_editor_property("root_component")
    mesh = root.get_attach_parent()
    check(isinstance(mesh.get_post_process_instance(), unreal.SDBWeaponOverlayAnimInstance) and
          root.get_attach_socket_name() == unreal.Name("hand_r"),
          "Rifle enemy equips the actual weapon on its hand with the GASP overlay")
    player_rifle = player_weapons.get_editor_property("weapon_definitions")[1]
    check(rifle.get_definition() != player_rifle and rifle.get_ammo() == 6 and
          player_rifle.get_editor_property("magazine_size") == 30,
          "Enemy rifle has separate ammo and tuning from the player asset")
    check(shots() == 0 and brain.get_enemy_state() == STATE.IDLE, "Rifle enemy waits outside detection range")

    yield from move_player(home + unreal.Vector(-1500, 0, 0))
    yield from until(lambda: brain.get_enemy_state() == STATE.PURSUING and
                     (enemy.get_actor_location() - home).length() > 100, 8,
                     "Rifle enemy did not close the distance before aiming")
    check(shots() == 0, "Rifle enemy approaches along the NavMesh before firing")
    yield from until(lambda: brain.get_enemy_state() == STATE.WINDUP and rifle.is_aiming(), 8,
                     "Rifle enemy did not raise its weapon")
    check(shots() == 0, "Aim windup gives the player time before the first shot")

    wall = unreal.GameplayStatics.get_all_actors_of_class(world, unreal.SDBWeaponTarget)[0]
    midpoint = (enemy.get_actor_location() + player.get_actor_location()) * 0.5
    wall.set_actor_scale3d(unreal.Vector(0.7, 3.0, 3.0))
    wall.set_actor_location(midpoint + unreal.Vector(0, 0, 35), False, True)
    yield from until(lambda: shots() == 3, 3, "The rifle enemy did not finish the cover burst")
    check(health.get_health() == 200 and rifle.get_ammo() == 3, "Cover blocks all three rounds aimed at the last seen point")
    wall.destroy_actor()

    yield from until(lambda: shots() == 6, 8, "Rifle enemy did not fire after regaining sight")
    check(76 <= health.get_health() <= 200 and rifle.get_ammo() == 0,
          "An exposed three-round burst consumes three rounds and applies only landed shots")
    yield from until(lambda: weapon_state() == WEAPON.RELOADING, 14, "Rifle enemy did not reload")
    check(shots() == 6 and rifle.get_ammo() == 0, "Rifle enemy empties its own magazine before reloading")
    yield from until(lambda: weapon_state() == WEAPON.READY, 7, "Rifle enemy reload did not finish")
    check(rifle.get_ammo() == 6 and rifle.get_reserve_ammo() == 12 and shots() == 6,
          "Reload returns the rifle to ready and transfers its reserve ammo")

    yield from move_player(home + unreal.Vector(-4000, 0, 0))
    yield from until(lambda: brain.get_enemy_state() == STATE.IDLE, 12, "Rifle enemy did not return to its start")
    yield from move_player(home + unreal.Vector(-2200, 0, 0))
    yield from tap("Two")
    yield from until(lambda: player_weapons.get_editor_property("weapon_state") == WEAPON.READY, 6,
                     "Player rifle did not draw")
    camera = pc.get_editor_property("player_camera_manager")
    key("RightMouseButton", True)
    for _ in range(8):
        aim = enemy.get_actor_location() + unreal.Vector(0, 0, 12)
        pc.set_control_rotation(unreal.MathLibrary.find_look_at_rotation(camera.get_camera_location(), aim))
        yield from wait(0.04)
    key("LeftMouseButton", True)
    deadline = time.monotonic() + 5
    while brain.get_enemy_state() != STATE.DEFEATED and time.monotonic() < deadline:
        aim = enemy.get_actor_location() + unreal.Vector(0, 0, 12)
        pc.set_control_rotation(unreal.MathLibrary.find_look_at_rotation(camera.get_camera_location(), aim))
        yield
    key("LeftMouseButton", False)
    key("RightMouseButton", False)
    check(brain.get_enemy_state() == STATE.DEFEATED and not weapon_actors() and shots() == 6,
          "Player weapon defeats and disarms the rifle enemy without a delayed shot")
    yield from until(lambda: len(enemies(world)) == 1, 4, "Defeated rifle enemy did not leave the encounter")
    check(enemies(world)[0][0] == melee, "The separate melee enemy remains active")
    REPORT["passed"] = True


def tick(_delta):
    try:
        if time.monotonic() - started_at > 180:
            raise TimeoutError("PIE test exceeded 180 seconds")
        next(test)
        return
    except StopIteration:
        unreal.log("SDB_RIFLE_ENEMY_PIE_PASSED")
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
