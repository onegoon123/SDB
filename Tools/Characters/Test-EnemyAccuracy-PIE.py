"""Compare the live rifle aim error for standing, running, sliding and cover in PIE."""

import json
from pathlib import Path
import time
import traceback

import unreal as u


LEVEL = u.get_editor_subsystem(u.LevelEditorSubsystem)
EDITOR = u.get_editor_subsystem(u.UnrealEditorSubsystem)
MAP = "/Game/Maps/L_SDB_CombatArena"
V = u.Vector
REPORT = {"passed": False}
OUTPUT = Path(u.Paths.project_dir()).resolve().parent / ".setup" / "EnemyAccuracyPIE.json"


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
    pc = u.GameplayStatics.get_player_controller(world, 0)
    player = pc.get_controlled_pawn()
    health = player.get_component_by_class(u.SDBHealthComponent)
    mover = player.get_component_by_class(u.CharacterMoverComponent)
    enemies = [(pawn, brain) for pawn in u.GameplayStatics.get_all_actors_of_class(world, u.Pawn)
               if (brain := pawn.get_component_by_class(u.SDBEnemyComponent)) and brain.is_armed_enemy()]
    enemy, brain = next(entry for entry in enemies if entry[1].is_rifle_enemy())
    for _, other in enemies:
        if other != brain:
            other.set_component_tick_enabled(False)
    rifle = enemy.get_controller().get_component_by_class(u.SDBWeaponComponent)
    assert player.set_actor_location(V(1810, 1080, 94), False, True)
    yield from until(lambda: rifle.weapon_state == u.SDBWeaponState.READY and brain.get_enemy_state() not in
                     (u.SDBEnemyState.TAKING_COVER, u.SDBEnemyState.IN_COVER), "Opening cover did not clear")
    assert player.set_actor_location(V(-1480, -935, 94), False, True)
    assert enemy.set_actor_location(V(-680, -935, 94), False, True)

    def radius():
        return brain.get_editor_property("aim_error_radius")

    def shots():
        return rifle.get_editor_property("shots_fired")

    def key(name, pressed):
        u.SDBWeaponEditorLibrary.send_test_key(pc, name, pressed)

    yield from until(lambda: radius() > 0 and brain.get_enemy_state() == u.SDBEnemyState.WINDUP,
                     "The exposed stationary player was not targeted")
    exposed = radius()
    REPORT["standing_cm"] = round(exposed, 1)
    yield from until(lambda: health.get_health() < 200, "No open shot hit the player's physics bodies")
    REPORT["open_damage"] = 200 - health.get_health()
    player.set_editor_property("can_be_damaged", False)

    # A low obstacle near the player hides the pelvis while leaving the upper body exposed.
    mesh = next(component for component in player.get_components_by_class(u.SkeletalMeshComponent)
                if component.get_name().startswith("SkeletalMesh") and component.get_anim_instance())
    location = player.get_actor_location()
    toward_enemy = enemy.get_actor_location() - location
    cover_pos = location + V(toward_enemy.x, toward_enemy.y, 0).normal() * 90
    top = mesh.get_socket_location("pelvis").z + 16
    cover = u.SDBWeaponEditorLibrary.spawn_weapon_test_obstacle(pc, V(cover_pos.x, cover_pos.y, top / 2))
    assert cover
    cover.set_actor_scale3d(V(.24, 3, top / 100))
    cover.get_component_by_class(u.StaticMeshComponent).set_collision_enabled(u.CollisionEnabled.QUERY_ONLY)
    yield from until(lambda: radius() > exposed + 8, "Partial cover did not widen the rifle aim")
    REPORT["partial_cover_cm"] = round(radius(), 1)

    cover.set_actor_scale3d(V(.24, 3, 4.4))
    yield from until(lambda: brain.get_enemy_state() == u.SDBEnemyState.WATCHING_LAST_SEEN,
                     "The fully hidden player did not break contact")
    before = shots()
    health_before = health.get_health()
    player.set_editor_property("can_be_damaged", True)
    yield from until(lambda: shots() > before, "The rifle did not fire into the obstacle", 3)
    yield from wait_game(world, 1.05)
    assert radius() == 0 and health.get_health() == health_before, "Full cover did not block the rifle rounds"
    REPORT["blocked_cover_shots"] = shots() - before
    player.set_editor_property("can_be_damaged", False)
    cover.destroy_actor()

    yield from until(lambda: radius() > 0 and rifle.weapon_state == u.SDBWeaponState.READY,
                     "The rifle did not acquire the exposed player again")
    context = u.load_asset("/Game/Input/IMC_Sandbox")
    mappings = context.get_editor_property("default_key_mappings").get_editor_property("mappings")
    crouch_key = next(str(mapping.key.get_editor_property("key_name")) for mapping in mappings
                      if mapping.action.get_name() == "IA_Crouch"
                      and not str(mapping.key.get_editor_property("key_name")).startswith("Gamepad_"))
    assert mover.find_movement_mode_by_name("Sliding"), "The player is missing the sample's Sliding movement mode"
    REPORT["crouch_key"] = crouch_key
    pc.set_control_rotation(u.Rotator(roll=0, pitch=0, yaw=90))
    try:
        key("W", True)
        key("LeftShift", True)
        yield from until(lambda: mover.get_velocity().length() >= 450 and radius() > exposed + 15,
                         "Crossing at a run did not widen the rifle aim", 5)
        REPORT["running_cm"] = round(radius(), 1)
        REPORT["running_speed_cm_s"] = round(mover.get_velocity().length(), 1)

        key(crouch_key, True)
        observed_modes = {}
        slide_deadline = time.monotonic() + 3
        while True:
            mode = str(mover.get_movement_mode_name())
            state = f"{mode} (crouching={mover.is_crouching()})"
            observed_modes[state] = round(max(radius(), observed_modes.get(state, 0)), 1)
            if "slid" in mode.lower() and radius() > max(exposed + 33, REPORT["running_cm"] + 10):
                break
            assert time.monotonic() < slide_deadline, f"The slide did not add aim error: {observed_modes}"
            yield
        REPORT["sliding_cm"] = round(radius(), 1)
        REPORT["slide_movement_mode"] = str(mover.get_movement_mode_name())
    finally:
        for name in ("W", "LeftShift", crouch_key):
            key(name, False)
    REPORT["passed"] = True


def tick(_delta):
    try:
        next(scenario)
        return
    except StopIteration:
        u.log("SDB_ENEMY_ACCURACY_PIE_PASSED")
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
assert not LEVEL.is_in_play_in_editor(), "Stop PIE before running the accuracy check"
if not world or world.get_path_name().split(".", 1)[0] != MAP:
    assert not u.EditorLoadingAndSavingUtils.get_dirty_map_packages() and LEVEL.load_level(MAP)
u.EditorPythonScripting.set_keep_python_script_alive(True)
scenario = run()
handle = u.register_slate_post_tick_callback(tick)
LEVEL.editor_request_begin_play()
