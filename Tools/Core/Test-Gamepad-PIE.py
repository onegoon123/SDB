"""Exercise gamepad inputs, visible-target aim assist and force-feedback output in PIE."""

import json
import math
from pathlib import Path
import statistics
import time
import traceback

import unreal as u


MAP = "/Game/Maps/L_SDB_CombatArena"
VEHICLE_MAP = "/Game/Maps/L_SDB_Integration"
OUTPUT = Path(u.Paths.project_dir()).resolve().parent / ".setup"
LEVEL = u.get_editor_subsystem(u.LevelEditorSubsystem)
EDITOR = u.get_editor_subsystem(u.UnrealEditorSubsystem)
TEST = u.SDBWeaponEditorLibrary
V = u.Vector
REPORT = {"passed": False}


def until(condition, failure, timeout=8):
    deadline = time.monotonic() + timeout
    while not condition():
        if time.monotonic() >= deadline:
            raise AssertionError(failure)
        yield


def pause(world, seconds):
    end = u.GameplayStatics.get_time_seconds(world) + seconds
    yield from until(lambda: u.GameplayStatics.get_time_seconds(world) >= end, "World time stopped", 30)


def button(pc, name, down):
    TEST.send_test_key(pc, name, down)


def tap(pc, name):
    button(pc, name, True)
    yield
    button(pc, name, False)
    yield


def axis(pc, name, amount):
    TEST.send_test_axis(pc, name, u.Vector2D(amount, 0))


def pace(world, pc, mover, click=False):
    if click:
        button(pc, "Gamepad_LeftThumbstick", True)
        axis(pc, "Gamepad_LeftY", 1)
        yield
        button(pc, "Gamepad_LeftThumbstick", False)
    end = u.GameplayStatics.get_time_seconds(world) + .9
    speeds = []
    while u.GameplayStatics.get_time_seconds(world) < end:
        axis(pc, "Gamepad_LeftY", 1)
        if mover.is_on_ground() and u.GameplayStatics.get_time_seconds(world) > end - .3:
            velocity = mover.get_velocity()
            speeds.append(math.hypot(velocity.x, velocity.y))
        yield
    return statistics.median(speeds) if speeds else 0.0


def yaw_delta(start, end):
    return abs((end - start + 180) % 360 - 180)


def yaw_speed(world, pc, rotation, stick):
    speeds = []
    for _ in range(4):
        button(pc, "Gamepad_LeftTrigger", True)
        pc.set_control_rotation(rotation)
        yield from pause(world, .12)
        start = pc.get_control_rotation().yaw
        time_start = u.GameplayStatics.get_time_seconds(world)
        axis(pc, "Gamepad_RightX", stick)
        yield
        elapsed = u.GameplayStatics.get_time_seconds(world) - time_start
        axis(pc, "Gamepad_RightX", 0)
        if elapsed > 0:
            speeds.append(yaw_delta(start, pc.get_control_rotation().yaw) / elapsed)
    return statistics.median(speeds)


def verify_vehicle(world, pc, player, mover, driver):
    car = next(car for car in u.GameplayStatics.get_all_actors_of_class(world, u.SDBDrivableVehicle)
               if car.actor_has_tag("SDB.DrivableSedan"))
    car_mesh = car.get_component_by_class(u.SkeletalMeshComponent)
    yield from pause(world, 1.0)
    door = u.MathLibrary.transform_location(car.get_actor_transform(), car.get_editor_property("driver_door"))
    assert player.set_actor_location(door + V(0, -32, 115), False, True)
    yield from pause(world, 1.0)
    yield from until(lambda: mover.is_on_ground() and car_mesh.get_physics_linear_velocity().length() < 30,
                     "Player or car did not settle at the entry point")
    yield from tap(pc, "Gamepad_FaceButton_Top")
    yield from pause(world, .2)
    if driver.get_editor_property("state") == u.SDBVehicleDriverState.ON_FOOT:
        yield from tap(pc, "F")
        yield from pause(world, .2)
        REPORT["vehicle_debug"] = {"keyboard_f_state": str(driver.get_editor_property("state")),
                                   "car": str(car.get_actor_location()), "player": str(player.get_actor_location()),
                                   "door": str(door), "enter_clip": str(car.get_editor_property("enter_animation"))}
        raise AssertionError("Y did not start the boarding sequence")
    yield from until(lambda: driver.get_editor_property("state") == u.SDBVehicleDriverState.DRIVING, "Y did not board the car")
    yield from tap(pc, "Gamepad_FaceButton_Top")
    yield from until(lambda: driver.get_editor_property("state") == u.SDBVehicleDriverState.ON_FOOT, "Y did not exit the car")
    REPORT["vehicle_y"] = True


def run():
    yield from until(lambda: EDITOR.get_game_world() is not None, "PIE did not start")
    world = EDITOR.get_game_world()
    pc = u.GameplayStatics.get_player_controller(world, 0)
    player = pc.get_controlled_pawn()
    mover = player.get_component_by_class(u.CharacterMoverComponent)
    combat = pc.get_component_by_class(u.SDBWeaponComponent)
    ready = u.SDBWeaponState.READY
    enemies = []
    for pawn in u.GameplayStatics.get_all_actors_of_class(world, u.Pawn):
        if enemy := pawn.get_component_by_class(u.SDBEnemyComponent):
            enemy.set_component_tick_enabled(False)
            pawn.get_controller().stop_movement()
            enemies.append(pawn)
    assert enemies, "No enemy spawned for the aim-assist check"

    start = V(-1470, -925, 125)
    assert player.set_actor_location(start, False, True)
    pc.set_control_rotation(u.Rotator())
    yield from pause(world, .5)
    yield from until(mover.is_on_ground, "Player did not reach the floor")
    jump_origin = player.get_actor_location()
    button(pc, "Gamepad_FaceButton_Bottom", True)
    yield from until(lambda: not mover.is_on_ground() and player.get_actor_location().z > jump_origin.z + 12,
                     "A did not jump", 3)
    button(pc, "Gamepad_FaceButton_Bottom", False)
    try:
        yield from until(mover.is_on_ground, "Player did not land", 3)
    except AssertionError:
        REPORT["jump_state"] = {"start": str(jump_origin), "current": str(player.get_actor_location()),
                                "velocity": str(mover.get_velocity()), "mode": str(mover.get_movement_mode_name())}
        raise
    yield from tap(pc, "Gamepad_FaceButton_Right")
    yield from until(mover.is_crouching, "B did not crouch", 3)
    yield from tap(pc, "Gamepad_FaceButton_Right")
    yield from until(lambda: not mover.is_crouching(), "B did not stand", 3)
    REPORT["movement"] = {"jump_and_crouch": True}
    walk = yield from pace(world, pc, mover)
    jog = yield from pace(world, pc, mover, click=True)
    sprint = yield from pace(world, pc, mover, click=True)
    axis(pc, "Gamepad_LeftY", 0)
    yield from until(lambda: mover.is_on_ground() and mover.get_velocity().length() < 30, "Player did not stop")
    resumed = yield from pace(world, pc, mover)
    axis(pc, "Gamepad_LeftY", 0)
    REPORT["movement"].update(walk_cm_s=round(walk, 1), jog_cm_s=round(jog, 1),
                              sprint_cm_s=round(sprint, 1), resumed_cm_s=round(resumed, 1))
    assert 70 < walk < 200 and jog > walk * 1.5 and sprint > jog * 1.12, REPORT["movement"]
    assert abs(resumed - walk) < 25, REPORT["movement"]

    for key, index in (("Gamepad_DPad_Right", 0), ("Gamepad_DPad_Right", 1), ("Gamepad_DPad_Left", 0)):
        yield from tap(pc, key)
        yield from until(lambda: combat.weapon_state == ready and combat.selected_index == index,
                         f"{key} did not equip slot {index}")
        assert pc.get_controlled_pawn() == player, "D-pad switched the sample pawn"
    yield from tap(pc, "Gamepad_DPad_Down")
    yield from until(lambda: combat.weapon_state == u.SDBWeaponState.HOLSTERED, "D-pad Down did not holster")
    yield from tap(pc, "Gamepad_DPad_Up")
    yield from until(lambda: combat.weapon_state == ready, "D-pad Up did not draw the next slot")
    REPORT["dpad"] = True

    target = enemies[0]
    target_position = V(-760, -1000, 94)
    assert player.set_actor_location(start, False, True)
    assert target.set_actor_location(target_position, False, True)
    button(pc, "Gamepad_LeftTrigger", True)
    yield from pause(world, .4)
    camera = pc.get_editor_property("player_camera_manager")
    target_mesh = next(mesh for mesh in target.get_components_by_class(u.SkeletalMeshComponent)
                       if mesh.get_name().startswith("SkeletalMesh"))
    for _ in range(4):
        desired = u.MathLibrary.find_look_at_rotation(camera.get_camera_location(), target_mesh.get_socket_location("spine_03"))
        error = u.MathLibrary.normalized_delta_rotator(desired, camera.get_camera_rotation())
        control = pc.get_control_rotation()
        pc.set_control_rotation(u.Rotator(pitch=control.pitch + error.pitch, yaw=control.yaw + error.yaw))
        yield from pause(world, .22)
    rotation = pc.get_control_rotation()
    still_yaw = pc.get_control_rotation().yaw
    yield from pause(world, .15)
    assert yaw_delta(still_yaw, pc.get_control_rotation().yaw) < .1, "Aim assist moved a resting stick"
    origin = camera.get_camera_location()
    chest = target_mesh.get_socket_location("spine_03")
    trace = u.SDBVehicleDamageComponent.trace_weapon(world, origin, chest, player, None)
    hit_component = trace.to_tuple()[10]
    assert hit_component and hit_component.get_owner() == target, "The test target was not visible from the camera"
    assisted = yield from yaw_speed(world, pc, rotation, .4)

    cube = u.load_asset("/Engine/BasicShapes/Cube")
    before = set(u.GameplayStatics.get_all_actors_of_class(world, u.StaticMeshActor))
    u.SystemLibrary.execute_console_command(world, "Summon /Script/Engine.StaticMeshActor", pc)
    blocker = next(actor for actor in u.GameplayStatics.get_all_actors_of_class(world, u.StaticMeshActor) if actor not in before)
    blocker_mesh = blocker.get_component_by_class(u.StaticMeshComponent)
    blocker_mesh.set_mobility(u.ComponentMobility.MOVABLE)
    blocker_mesh.set_static_mesh(cube)
    blocker_mesh.set_collision_profile_name("BlockAll")
    blocker.set_actor_location(V(-1160, -1000, 135), False, True)
    blocker.set_actor_scale3d(V(1.0, 2.5, 2.5))
    blocked = yield from yaw_speed(world, pc, rotation, .4)
    assert target.set_actor_location(target_position + V(0, 550, 0), False, True)
    blocker.destroy_actor()
    baseline = yield from yaw_speed(world, pc, rotation, .4)
    REPORT["aim_assist"] = {"clear_deg_s": round(assisted, 1), "blocked_deg_s": round(blocked, 1),
                            "no_target_deg_s": round(baseline, 1), "no_idle_pull": True}
    assist_verified = baseline > 5 and assisted < baseline * .84 and math.isclose(blocked, baseline, rel_tol=.18)
    screenshot = (OUTPUT / "GamepadAim.png").as_posix()
    u.SystemLibrary.execute_console_command(world, f'HighResShot 960x540 filename="{screenshot}"', pc)
    yield from pause(world, .18)

    before_ammo = combat.get_ammo()
    button(pc, "Gamepad_RightTrigger", True)
    yield from until(lambda: TEST.get_test_rumble(pc).y > .2 and combat.get_ammo() < before_ammo,
                     "RT did not fire and produce right-motor output", 5)
    button(pc, "Gamepad_RightTrigger", False)
    button(pc, "Gamepad_LeftTrigger", False)
    yield from tap(pc, "Gamepad_FaceButton_Left")
    yield from until(lambda: combat.weapon_state == u.SDBWeaponState.RELOADING, "X did not reload")
    assert not player.get_component_by_class(u.SkeletalMeshComponent).is_simulating_physics("pelvis")
    yield from until(lambda: combat.weapon_state == ready and combat.get_ammo() == before_ammo, "Reload did not finish")
    u.GameplayStatics.apply_damage(player, 16, None, None, None)
    yield from until(lambda: TEST.get_test_rumble(pc).x > .25, "Damage did not produce left-motor output", 3)
    yield from until(lambda: TEST.get_test_rumble(pc).length() < .01, "Rumble did not stop", 3)
    REPORT["fire_reload_and_rumble"] = True

    u.GameplayStatics.open_level(world, VEHICLE_MAP, True, "")
    yield from until(lambda: EDITOR.get_game_world() and EDITOR.get_game_world() != world,
                     "Vehicle test did not reach the integration map", 40)
    world = EDITOR.get_game_world()
    yield from until(lambda: u.GameplayStatics.get_player_pawn(world, 0), "No player spawned for the vehicle test")
    pc = u.GameplayStatics.get_player_controller(world, 0)
    player = pc.get_controlled_pawn()
    for pawn in u.GameplayStatics.get_all_actors_of_class(world, u.Pawn):
        if enemy := pawn.get_component_by_class(u.SDBEnemyComponent):
            enemy.set_component_tick_enabled(False)
            pawn.get_controller().stop_movement()
    yield from verify_vehicle(world, pc, player, player.get_component_by_class(u.CharacterMoverComponent),
                              pc.get_component_by_class(u.SDBVehicleDriverComponent))
    assert assist_verified, f"Stick rates differed from the expected slowdown: {assisted:.2f}, {blocked:.2f}, {baseline:.2f} deg/s"
    REPORT["passed"] = True


def tick(_delta):
    try:
        next(scenario)
        return
    except StopIteration:
        u.log("SDB_GAMEPAD_PIE_PASSED")
    except Exception:
        REPORT["error"] = traceback.format_exc()
        u.log_error(REPORT["error"])
    u.unregister_slate_post_tick_callback(handle)
    OUTPUT.mkdir(exist_ok=True)
    (OUTPUT / "GamepadPIE.json").write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    if LEVEL.is_in_play_in_editor():
        LEVEL.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


if LEVEL.is_in_play_in_editor():
    raise RuntimeError("Stop PIE before validating gamepad input")
world = EDITOR.get_editor_world()
if not world or world.get_path_name().split(".", 1)[0] != MAP:
    if u.EditorLoadingAndSavingUtils.get_dirty_map_packages() or not LEVEL.load_level(MAP):
        raise RuntimeError(f"Could not open {MAP}")
u.EditorPythonScripting.set_keep_python_script_alive(True)
scenario = run()
handle = u.register_slate_post_tick_callback(tick)
LEVEL.editor_request_begin_play()
