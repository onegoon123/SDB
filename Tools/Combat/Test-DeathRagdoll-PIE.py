"""Verify death ragdolls, visible weapon drops and distance-based corpse cleanup."""

import json
from pathlib import Path
import time
import traceback
import unreal as u


ROOT = Path(u.Paths.project_dir()).resolve().parent
MAP = "/Game/Maps/L_SDB_CombatArena"
LEVEL = u.get_editor_subsystem(u.LevelEditorSubsystem)
EDITOR = u.get_editor_subsystem(u.UnrealEditorSubsystem)
V = u.Vector
REPORT = {"passed": False}
STARTED = time.monotonic()


def wait_until(condition, message, timeout=10):
    deadline = time.monotonic() + timeout
    while not condition():
        if time.monotonic() >= deadline:
            raise AssertionError(message)
        yield


def wait_game_seconds(world, seconds):
    end = u.GameplayStatics.get_time_seconds(world) + seconds
    while u.GameplayStatics.get_time_seconds(world) < end:
        yield


def skeletal_mesh(pawn):
    return next(mesh for mesh in pawn.get_components_by_class(u.SkeletalMeshComponent)
                if mesh.get_name().startswith("SkeletalMesh") and mesh.get_anim_instance())


def capture(world, controller, name):
    path = ROOT / f".setup/{name}.png"
    u.SystemLibrary.execute_console_command(world, f'HighResShot 960x540 filename="{path.as_posix()}"', controller)


def held_weapon(world, pawn):
    return next((weapon for weapon in u.GameplayStatics.get_all_actors_of_class(world, u.SDBWeaponActor)
                 if weapon.get_attach_parent_actor() == pawn and not weapon.get_editor_property("hidden")), None)


def angular_drive(mesh, name):
    joints = mesh.get_constraints_from_body(name, True, False, False)
    assert len(joints) == 1, f"Expected one parent constraint on {name}, found {len(joints)}"
    joint = joints[0]
    library = u.ConstraintInstanceBlueprintLibrary
    _, spring, damping, _ = library.get_angular_drive_params(joint)
    _, mode = library.get_angular_drive_mode(joint)
    if mode == u.AngularDriveMode.SLERP:
        _, enabled = library.get_orientation_drive_slerp(joint)
    else:
        _, twist, swing = library.get_orientation_drive_twist_and_swing(joint)
        enabled = twist or swing
    return spring, damping, enabled


def kill_and_verify(world, pawn, hit_bone, direction, label, controller):
    mesh = skeletal_mesh(pawn)
    health = pawn.get_component_by_class(u.SDBHealthComponent)
    capsule = pawn.get_component_by_class(u.CapsuleComponent)
    head_start = mesh.get_socket_location("head")
    pelvis_start = mesh.get_socket_location("pelvis")
    anim = mesh.get_anim_instance()
    assert anim and not anim.is_any_montage_playing()
    mover = pawn.get_component_by_class(u.CharacterMoverComponent)
    before_velocity = mover.get_velocity()
    weapon = held_weapon(world, pawn)
    assert weapon, f"{label} had no visible weapon before death"
    gun_mesh = weapon.get_component_by_class(u.SkeletalMeshComponent)
    gun_origin = gun_mesh.get_world_location()
    u.GameplayStatics.set_global_time_dilation(world, .4)
    impact = mesh.get_socket_location(hit_bone) - direction * 10
    hit = u.HitResult(impact_point=impact, bone_name=u.Name(hit_bone))
    u.GameplayStatics.apply_point_damage(pawn, health.get_health() + 10, direction, hit, None, None, None)
    death_time = u.GameplayStatics.get_time_seconds(world)
    assert not health.is_alive()
    assert u.SystemLibrary.is_valid(weapon) and not weapon.get_editor_property("hidden")
    assert weapon.get_attach_parent_actor() is None
    assert (gun_mesh.get_world_location() - gun_origin).length() < 2, f"{label} gun snapped when dropped"
    gun_collision = weapon.get_component_by_class(u.BoxComponent)
    assert gun_collision and gun_collision.is_simulating_physics(), f"{label} gun did not enter physics"
    assert gun_collision.get_collision_response_to_channel(u.CollisionChannel.ECC_PAWN) == u.CollisionResponseType.ECR_IGNORE
    assert mesh.is_simulating_physics("pelvis"), f"{label} did not enter ragdoll when lethal damage was applied"
    assert not anim.is_any_montage_playing(), f"{label} started a death montage"
    spring, damping, enabled = angular_drive(mesh, "spine_01")
    leg_spring, _, leg_enabled = angular_drive(mesh, "thigh_l")
    assert enabled and spring > 0 and damping > 0, f"{label} inactive torso drive: {spring}, {damping}, {enabled}"
    assert leg_enabled and 0 < leg_spring < spring, f"{label} did not give the legs a weaker drive"
    hit_spring, _, hit_enabled = angular_drive(mesh, hit_bone)
    assert hit_enabled and 0 < hit_spring < spring, f"{label} did not weaken the impact joint"
    handoff_delta = (mesh.get_socket_location("pelvis") - pelvis_start).length()
    assert handoff_delta < 45, f"{label} snapped away from its last pose"
    assert capsule.get_collision_enabled() == u.CollisionEnabled.NO_COLLISION
    for channel in (u.CollisionChannel.ECC_VISIBILITY, u.CollisionChannel.ECC_PAWN):
        assert mesh.get_collision_response_to_channel(channel) == u.CollisionResponseType.ECR_IGNORE

    hit_delta = 0.0
    relative_turn = 0.0
    carried_speed = 0.0
    sample_end = u.GameplayStatics.get_time_seconds(world) + .11
    while u.GameplayStatics.get_time_seconds(world) < sample_end:
        pelvis_velocity = mesh.get_physics_linear_velocity("pelvis")
        hit_velocity = mesh.get_physics_linear_velocity(hit_bone)
        hit_delta = max(hit_delta, (hit_velocity - pelvis_velocity).dot(direction))
        hit_turn = mesh.get_physics_angular_velocity_in_radians(hit_bone)
        pelvis_turn = mesh.get_physics_angular_velocity_in_radians("pelvis")
        relative_turn = max(relative_turn, (hit_turn - pelvis_turn).length())
        if before_velocity.length() > 300:
            carried_speed = max(carried_speed, pelvis_velocity.dot(before_velocity.normal()))
        yield
    if before_velocity.length() > 300:
        assert carried_speed > before_velocity.length() * .60, f"{label} lost running momentum: {carried_speed:.1f}"
        assert (mesh.get_socket_location("pelvis") - pelvis_start).dot(before_velocity.normal()) > 18

    yield from wait_game_seconds(world, max(0, .29 - (u.GameplayStatics.get_time_seconds(world) - death_time)))
    faded_spring, _, enabled = angular_drive(mesh, "spine_01")
    assert enabled and 0 < faded_spring < spring, f"{label} torso drive did not fade"
    assert angular_drive(mesh, "thigh_l") == (0.0, 0.0, False), f"{label} leg drive did not release first"
    capture(world, controller, f"Death-{label}-Falling")
    yield from wait_game_seconds(world, max(0, .5 - (u.GameplayStatics.get_time_seconds(world) - death_time)))
    assert angular_drive(mesh, "spine_01") == (0.0, 0.0, False), f"{label} torso drive did not shut off"
    u.GameplayStatics.set_global_time_dilation(world, 1.0)
    yield from wait_game_seconds(world, 1.0)
    assert mesh.is_simulating_physics("pelvis"), f"{label} lost its ragdoll"
    pelvis_height = mesh.get_socket_location("pelvis").z
    head_drop = head_start.z - mesh.get_socket_location("head").z
    gun_height = weapon.get_actor_location().z
    assert -5 < gun_height < 30 and gun_origin.z - gun_height > 30, f"{label} gun failed to land: {gun_height:.1f} cm"
    capture(world, controller, f"Death-{label}-Ragdoll")
    # HighResShot is consumed by the renderer on a later frame. Keep this view until then.
    yield from wait_game_seconds(world, .15)
    REPORT[label] = {"immediate_ragdoll": True, "death_montage": False, "hit_bone": hit_bone,
                     "initial_torso_spring": round(spring, 1), "initial_leg_spring": round(leg_spring, 1),
                     "initial_impact_joint_spring": round(hit_spring, 1),
                     "fading_torso_spring": round(faded_spring, 1), "passive_by_half_second": True,
                     "local_hit_speed_cm_s": round(hit_delta, 1), "local_turn_rad_s": round(relative_turn, 2),
                     "pre_hit_speed_cm_s": round(before_velocity.length(), 1),
                     "carried_speed_cm_s": round(carried_speed, 1),
                     "handoff_pelvis_change_cm": round(handoff_delta, 1), "ragdoll_pelvis_z": round(pelvis_height, 1),
                     "head_drop_cm": round(head_drop, 1), "dropped_gun_z_cm": round(gun_height, 1)}
    if label == "NPC":
        assert relative_turn > .5, f"{label} had no localized joint motion: {relative_turn:.2f} rad/s"
    assert head_drop > 65 and -8 < pelvis_height < 75, f"{label} did not fall to the floor"
    return weapon


def run():
    yield from wait_until(lambda: EDITOR.get_game_world() is not None, "PIE did not start")
    world = EDITOR.get_game_world()
    pc = u.GameplayStatics.get_player_controller(world, 0)
    player = pc.get_controlled_pawn()
    enemies = [pawn for pawn in u.GameplayStatics.get_all_actors_of_class(world, u.Pawn)
               if (enemy := pawn.get_component_by_class(u.SDBEnemyComponent)) and enemy.is_rifle_enemy()]
    assert len(enemies) == 3, "The saved rifle markers did not spawn"
    for pawn in u.GameplayStatics.get_all_actors_of_class(world, u.Pawn):
        if (enemy := pawn.get_component_by_class(u.SDBEnemyComponent)):
            enemy.set_component_tick_enabled(False)

    assert player.set_actor_location(V(-1730, 990, 94), False, True)
    npc = enemies[0]
    assert npc.set_actor_location(V(-1760, -750, 94), False, True)
    u.SystemLibrary.execute_console_command(world, "Summon /Script/Engine.CameraActor", pc)
    camera = u.GameplayStatics.get_actor_of_class(world, u.CameraActor)
    assert camera, "Could not create the temporary death test camera"
    focus = npc.get_actor_location()
    view = focus + V(145, 325, 110)
    camera.set_actor_location_and_rotation(view, u.MathLibrary.find_look_at_rotation(view, focus), False, True)
    pc.set_view_target_with_blend(camera, 0.0)
    yield from wait_until(lambda: held_weapon(world, npc), "The NPC rifle was never visible")
    npc_weapon = yield from kill_and_verify(world, npc, "upperarm_l", -npc.get_actor_forward_vector(), "NPC", pc)
    assert npc.get_component_by_class(u.SDBEnemyComponent).get_enemy_state() == u.SDBEnemyState.DEFEATED

    # Leave the body out of frame while staying close, beyond the former 3.75 s lifespan.
    camera.set_actor_rotation(u.MathLibrary.find_look_at_rotation(focus, view), True)
    yield from wait_game_seconds(world, 4.0)
    assert u.SystemLibrary.is_valid(npc) and u.SystemLibrary.is_valid(npc_weapon), "Nearby corpse or gun expired"
    camera.set_actor_rotation(u.MathLibrary.find_look_at_rotation(view, focus), True)
    yield from wait_game_seconds(world, .15)
    assert player.set_actor_location(V(1770, 1050, 94), False, True)
    corpse_distance = (player.get_actor_location() - npc.get_actor_location()).length()
    assert corpse_distance > 3650
    yield from wait_game_seconds(world, 1.0)
    assert u.SystemLibrary.is_valid(npc) and u.SystemLibrary.is_valid(npc_weapon), "Visible corpse or gun popped away"
    camera.set_actor_rotation(u.MathLibrary.find_look_at_rotation(focus, view), True)
    yield from wait_until(lambda: not u.SystemLibrary.is_valid(npc) and not u.SystemLibrary.is_valid(npc_weapon),
                          "Far offscreen corpse and gun did not clean up together", 5)
    REPORT["corpse_cleanup"] = {"nearby_retained": True, "distant_onscreen_retained": True,
                                "distant_offscreen_removed_with_weapon": True, "distance_m": round(corpse_distance / 100, 1)}

    pc.set_view_target_with_blend(player, 0.0)
    assert player.set_actor_location(V(-1350, 760, 94), False, True)
    combat = pc.get_component_by_class(u.SDBWeaponComponent)
    combat.equip_weapon(1)
    yield from wait_until(lambda: combat.weapon_state == u.SDBWeaponState.READY,
                          "The player's rifle did not finish equipping")
    REPORT["player_rifle_equipped"] = True
    pc.set_control_rotation(u.Rotator(yaw=0))
    mover = player.get_component_by_class(u.CharacterMoverComponent)
    u.SDBWeaponEditorLibrary.send_test_key(pc, "W", True)
    u.SDBWeaponEditorLibrary.send_test_key(pc, "LeftShift", True)
    try:
        yield from wait_until(lambda: mover.get_velocity().length() > 415, "The player did not start running")
        yield from kill_and_verify(world, player, "spine_03", V(0, 1, 0), "Player", pc)
    finally:
        u.SDBWeaponEditorLibrary.send_test_key(pc, "W", False)
        u.SDBWeaponEditorLibrary.send_test_key(pc, "LeftShift", False)
    assert pc.is_move_input_ignored()
    yield from wait_until(lambda: EDITOR.get_game_world() and EDITOR.get_game_world() != world,
                          "Player defeat did not restart the level", 8)
    reset_world = EDITOR.get_game_world()
    yield from wait_until(lambda: u.GameplayStatics.get_player_pawn(reset_world, 0) is not None,
                          "Restart did not respawn the player", 8)
    fresh = u.GameplayStatics.get_player_pawn(reset_world, 0)
    assert fresh.get_component_by_class(u.SDBHealthComponent).is_alive()
    REPORT["restarted"] = True
    REPORT["passed"] = True


def tick(_delta):
    try:
        if time.monotonic() - STARTED > 75:
            raise TimeoutError("Death ragdoll PIE timed out")
        next(scenario)
        return
    except StopIteration:
        u.log("SDB_DEATH_RAGDOLL_PIE_PASSED")
    except Exception:
        REPORT["error"] = traceback.format_exc()
        u.log_error(REPORT["error"])
    u.unregister_slate_post_tick_callback(handle)
    directory = ROOT / ".setup"
    directory.mkdir(exist_ok=True)
    (directory / "DeathRagdollPIE.json").write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    if LEVEL.is_in_play_in_editor():
        LEVEL.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


if LEVEL.is_in_play_in_editor():
    raise RuntimeError("Stop PIE before verifying the death sequence")
world = EDITOR.get_editor_world()
if not world or world.get_path_name().split(".", 1)[0] != MAP:
    if u.EditorLoadingAndSavingUtils.get_dirty_map_packages() or not LEVEL.load_level(MAP):
        raise RuntimeError(f"Could not open {MAP}")
u.EditorPythonScripting.set_keep_python_script_alive(True)
scenario = run()
handle = u.register_slate_post_tick_callback(tick)
LEVEL.editor_request_begin_play()
