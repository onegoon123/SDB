"""Exercise saved sedan damage, alternate exits, blast damage, and the Niagara burst."""
import json
import math
import time
import traceback
from pathlib import Path

import unreal as u


MAP = "/Game/Maps/L_SDB_Integration"
EDITOR = u.get_editor_subsystem(u.UnrealEditorSubsystem)
LEVEL = u.get_editor_subsystem(u.LevelEditorSubsystem)
OUTPUT = Path(u.Paths.project_dir()).resolve().parent / ".setup" / "SedanDamagePIE.json"
STATE = u.SDBVehicleDriverState
REGION = u.SDBVehicleDamageRegion
REPORT = {"passed": False, "checks": []}
START = u.Vector(-4250, -1300, 35)


def check(condition, description):
    if not condition:
        raise AssertionError(description)
    REPORT["checks"].append(description)
    u.log("SDB_SEDAN_DAMAGE_TEST: " + description)


def until(condition, duration, description):
    deadline = time.monotonic() + duration
    while not condition():
        if time.monotonic() > deadline:
            raise TimeoutError(description)
        yield


def health(pawn):
    return pawn.get_component_by_class(u.SDBHealthComponent).get_health()


def check_scorched_parts(car, label, has_fractured_glass):
    damage = car.get_component_by_class(u.SDBVehicleDamageComponent)
    soot = damage.get_editor_property("scorched_paint")
    parts = {part.get_name(): part for part in car.get_components_by_class(u.StaticMeshComponent)}
    opaque_names = ("SM_Frame", "DriverFrontDoor", "PassengerFrontDoor", "SM_Brake_Pad_L", "SM_Brake_Pad_R",
                    "SM_Wheel_Front_L", "SM_Wheel_Front_R", "SM_Wheel_Rear_L", "SM_Wheel_Rear_R")
    check(soot and all(parts[name].get_materials() and all(mat == soot for mat in parts[name].get_materials())
                       for name in opaque_names),
          f"{label} has scorched trim, doors, brakes, and wheel materials after exploding")
    windows = [parts[side + "FrontDoorGlass"].get_material(0) for side in ("Driver", "Passenger")]
    check(all(isinstance(mat, u.MaterialInstanceDynamic) and
              abs(mat.get_scalar_parameter_value("Opacity Facing") - 0.88) < 0.001 for mat in windows),
          f"{label} has soot-darkened door glass after exploding")
    if has_fractured_glass:
        check(all(mat.get_editor_property("Parent").get_name().endswith("_Fractured") for mat in windows),
              f"{label} keeps its fractured window material under the soot")


class Trial:
    def start(self):
        LEVEL.editor_request_begin_play()
        yield from until(lambda: EDITOR.get_game_world() is not None, 45, "PIE did not start")
        self.world = EDITOR.get_game_world()
        self.pc = u.GameplayStatics.get_player_controller(self.world, 0)
        yield from until(lambda: self.pc and self.pc.get_controlled_pawn(), 14, "Player did not spawn")
        self.player = self.pc.get_controlled_pawn()
        self.driver = self.pc.get_editor_property("vehicle_driver")
        vehicles = u.GameplayStatics.get_all_actors_of_class(self.world, u.SDBDrivableVehicle)
        self.car, = [car for car in vehicles if car.actor_has_tag("SDB.DrivableSedan")]
        self.damage = self.car.get_component_by_class(u.SDBVehicleDamageComponent)
        check(self.damage is not None, "Saved damage is installed on the integration sedan")
        self.chassis = self.car.get_component_by_class(u.SkeletalMeshComponent)
        self.movement = self.car.get_component_by_class(u.ChaosWheeledVehicleMovementComponent)
        self.parts = {part.get_name(): part for part in self.car.get_components_by_class(u.StaticMeshComponent)}
        self.intact_wheels = {name: part.get_editor_property("static_mesh") for name, part in self.parts.items()
                              if name.startswith("SM_Wheel_")}
        self.blockers = u.GameplayStatics.get_all_actors_of_class(self.world, u.SDBWeaponTarget)
        assert len(self.blockers) >= 2, "Integration blockers are missing"
        self.blocker_origins = [target.get_actor_transform() for target in self.blockers]
        self.enemies = []
        for pawn in u.GameplayStatics.get_all_actors_of_class(self.world, u.Pawn):
            enemy = pawn.get_component_by_class(u.SDBEnemyComponent)
            if enemy:
                enemy.set_component_tick_enabled(False)
                pawn.get_controller().stop_movement()
                self.enemies.append(pawn)
        yield from self.place_car()

    def now(self):
        return u.GameplayStatics.get_time_seconds(self.world)

    def wait(self, duration):
        finish = self.now() + duration
        yield from until(lambda: self.now() >= finish, max(8, duration * 7), "PIE clock did not advance")

    def place_car(self):
        self.movement.set_parked(True)
        self.car.set_actor_location_and_rotation(START, u.Rotator(), False, True)
        self.chassis.set_physics_linear_velocity(u.Vector())
        self.chassis.set_physics_angular_velocity_in_degrees(u.Vector())
        yield from self.wait(0.55)

    def at(self, point):
        return u.MathLibrary.transform_location(self.car.get_actor_transform(), point)

    def move_pawn(self, pawn, local):
        pawn.set_actor_location(self.at(local), False, True)

    def wall(self, index, position, scale):
        actor = self.blockers[index]
        actor.set_actor_scale3d(scale)
        actor.set_actor_location(self.at(position), False, True)

    def remove_walls(self):
        for actor, transform in zip(self.blockers, self.blocker_origins):
            actor.set_actor_transform(transform, False, True)

    def pedal(self, key, held):
        u.SDBWeaponEditorLibrary.send_test_key(self.pc, key, held)

    def tap(self, key):
        self.pedal(key, True)
        yield
        self.pedal(key, False)
        yield

    def board(self):
        door = self.car.get_editor_property("driver_door")
        self.move_pawn(self.player, door + u.Vector(0, -32, 115))
        yield from self.tap("F")
        yield from until(lambda: self.driver.get_editor_property("state") == STATE.DRIVING, 10, "Could not board sedan")

    def shoot_damage(self, amount, local):
        self.shoot_from(amount, local + u.Vector(350, 0, 0), local - u.Vector(120, 0, 0))

    def shoot_from(self, amount, start, end):
        origin, target = self.at(start), self.at(end)
        hit = u.SDBVehicleDamageComponent.trace_weapon(self.world, origin, target, self.player, None)
        component = hit.to_tuple()[10]
        if not component or component.get_owner() != self.car:
            raise RuntimeError("The vehicle did not block the test gunshot trace")
        shot = target - origin
        u.GameplayStatics.apply_point_damage(self.car, amount, shot / shot.length(), hit, self.pc, self.player, None)

    def disable_with_gunfire(self):
        threshold = self.damage.get_editor_property("disable_drive_damage")
        multiplier = self.damage.get_engine_shot_damage_multiplier()
        self.shoot_damage((threshold + 1.0) / multiplier, u.Vector(218, 0, 70))

    def crash(self, speed):
        self.movement.set_parked(False)
        self.movement.set_handbrake_input(False)
        self.movement.set_sleeping(False)
        self.chassis.set_physics_linear_velocity(u.Vector(speed / 0.036, 0, 0))

    def capture(self, name):
        path = OUTPUT.with_name(f"SedanDamage-{name}.png")
        if path.exists():
            path.unlink()
        u.SystemLibrary.execute_console_command(self.world, f'HighResShot 1280x720 filename="{path.as_posix()}"', self.pc)
        yield from until(lambda: path.is_file() and path.stat().st_size > 10000, 12, "Rendered PIE screenshot not saved")
        REPORT[name + "_image"] = str(path)

    def camera(self, offset=u.Vector(690, 590, 310), focus=u.Vector(40, 0, 80)):
        u.SystemLibrary.execute_console_command(self.world, "Summon /Script/Engine.CameraActor", self.pc)
        find = lambda: u.GameplayStatics.get_actor_of_class(self.world, u.CameraActor)
        yield from until(find, 8, "Could not spawn PIE camera")
        camera = find()
        location = self.at(offset)
        target = self.at(focus)
        camera.set_actor_location_and_rotation(location, u.MathLibrary.find_look_at_rotation(location, target), False, True)
        camera.get_component_by_class(u.CameraComponent).set_field_of_view(56)
        self.pc.set_view_target_with_blend(camera, 0.0)
        yield
        yield


def check_engine_fire():
    trial = Trial()
    yield from trial.start()
    trial.move_pawn(trial.player, u.Vector(-1050, -480, 110))
    yield from trial.camera(u.Vector(580, 460, 270), u.Vector(100, 0, 105))
    damage = trial.damage
    rifle = u.load_asset("/Game/Weapons/Rifle/DA_Rifle")
    shot_damage = rifle.get_editor_property("damage")
    multiplier = damage.get_engine_shot_damage_multiplier()
    threshold = damage.get_editor_property("disable_drive_damage")
    shots = math.ceil(threshold / (shot_damage * multiplier))
    check(shots == 45, "The saved rifle and sedan tuning require 45 front engine hits")
    front = trial.parts["DamageFrontBody"]
    intact = front.get_editor_property("static_mesh")
    heavy_hit = (threshold + 1) / multiplier
    trial.shoot_from(heavy_hit, u.Vector(-570, 0, 70), u.Vector(-100, 0, 70))
    trial.shoot_from(heavy_hit, u.Vector(0, -570, 70), u.Vector(0, 0, 70))
    check(not damage.is_drive_disabled(), "Rear and side body hits leave the engine running")
    for _ in range(shots - 1):
        trial.shoot_damage(shot_damage, u.Vector(218, 0, 70))
    check(not damage.is_drive_disabled(), "After 44 engine hits, drive is still enabled")
    trial.shoot_damage(shot_damage, u.Vector(218, 0, 70))
    started = trial.now()
    check(damage.is_drive_disabled() and not damage.is_engine_burning() and not damage.has_exploded(),
          "The threshold hit stops the engine and starts a smoke-only warning")
    check(front.get_editor_property("static_mesh") == intact and all(damage.get_region_damage(region) == 0 for region in
          (REGION.FRONT, REGION.REAR, REGION.DRIVER_SIDE, REGION.PASSENGER_SIDE)),
          "Gunfire leaves panel deformation and regional crash damage untouched")

    def has_smoke():
        asset = damage.get_editor_property("warning_effect")
        return any(isinstance(effect, u.NiagaraComponent) and effect.is_active() and effect.get_asset() == asset
                   for effect in trial.chassis.get_children_components(False))

    def has_flame():
        asset = damage.get_editor_property("engine_flame_effect")
        return any(isinstance(effect, u.ParticleSystemComponent) and effect.is_active() and
                   effect.get_editor_property("template") == asset for effect in trial.chassis.get_children_components(False))

    yield from trial.wait(1.2)
    check(has_smoke() and not has_flame(), "Only Niagara smoke is active initially")
    yield from trial.capture("EngineSmoke")
    yield from until(damage.is_engine_burning, 7, "The engine did not ignite")
    ignition = trial.now()
    check(has_flame() and not damage.has_exploded(), "Ignition adds active flames before the blast")
    yield from trial.wait(0.55)
    yield from trial.capture("EngineFire")
    trial.shoot_damage(shot_damage, u.Vector(218, 0, 70))
    yield from trial.wait(1.5)
    check(damage.is_engine_burning() and has_flame(), "The engine flame persists during the fuse")
    yield from until(damage.has_exploded, 9, "The burning car did not detonate automatically")
    REPORT["rifle_engine_hits_to_disable"] = shots
    REPORT["engine_smoke_seconds"] = ignition - started
    REPORT["engine_fire_seconds"] = damage.get_explosion_world_time() - ignition
    check(abs(REPORT["engine_smoke_seconds"] - damage.get_editor_property("engine_smoke_duration")) < 0.25 and
          abs(damage.get_explosion_world_time() - started - damage.get_editor_property("explosion_delay")) < 0.25,
          "Extra gunfire leaves the two warning stages and detonation on schedule")
    check(not damage.is_engine_burning() and not has_flame() and not has_smoke(),
          "Detonation removes the engine warning effects")
    LEVEL.editor_request_end_play()
    yield from until(lambda: EDITOR.get_game_world() is None, 14, "Engine fire PIE session did not end")


def run():
    yield from check_engine_fire()
    trial = Trial()
    yield from trial.start()
    damage = trial.damage
    trial.wall(0, u.Vector(262, 0, 105), u.Vector(0.25, 5, 2.4))
    trial.crash(5)
    yield from trial.wait(0.9)
    check(damage.get_region_damage(REGION.FRONT) == 0, "A slow parking collision does not damage the sedan")
    yield from trial.place_car()
    trial.crash(32)
    yield from until(lambda: damage.get_region_damage(REGION.FRONT) > 0, 6, "The moving chassis did not register a frontal collision")
    check(damage.get_region_damage(REGION.REAR) == 0, "The physical collision affects the front instead of the rear")
    REPORT["crash_damage"] = damage.get_region_damage(REGION.FRONT)
    trial.remove_walls()
    yield from trial.place_car()
    check("Intact" not in trial.parts["DamageFrontBody"].get_editor_property("static_mesh").get_name(),
          "Collision damage selects a generated front mesh")
    check("Intact" not in trial.parts["DamageFrontGlass"].get_editor_property("static_mesh").get_name(),
          "The front light covers deform along with the body panels")

    trial.move_pawn(trial.player, u.Vector(0, -550, 105))
    yield from trial.wait(0.6)
    weapons = trial.pc.get_editor_property("weapons")
    yield from trial.tap("One")
    yield from until(lambda: weapons.get_editor_property("weapon_state") == u.SDBWeaponState.READY, 8, "Pistol did not equip")
    trial.pedal("RightMouseButton", True)
    for _ in range(22):
        camera = trial.pc.player_camera_manager
        trial.pc.set_control_rotation(u.MathLibrary.find_look_at_rotation(camera.get_camera_location(),
                                                                         trial.at(u.Vector(0, -66, 76))))
        yield
    hits_before = weapons.get_editor_property("hits_registered")
    yield from trial.tap("LeftMouseButton")
    yield from until(lambda: weapons.get_editor_property("hits_registered") > hits_before, 6,
                     "Player pistol did not register the shot at the sedan's driver side")
    trial.pedal("RightMouseButton", False)
    check(damage.get_region_damage(REGION.DRIVER_SIDE) == 0 and
          damage.get_region_damage(REGION.PASSENGER_SIDE) == 0 and not damage.is_drive_disabled(),
          "Actual side gunfire leaves the engine and both side panels intact")

    yield from trial.board()
    trial.disable_with_gunfire()
    started = trial.now()
    check(damage.is_drive_disabled() and not damage.has_exploded(), "Heavy damage cuts drive and starts the warning")
    check(len(trial.intact_wheels) == 4 and all(trial.parts[name].get_editor_property("static_mesh") == intact
                                              for name, intact in trial.intact_wheels.items()),
          "The tires stay intact during the explosion countdown")
    trial.pedal("W", True)
    yield from trial.wait(0.25)
    trial.pedal("W", False)
    trial.pedal("S", True)
    yield from trial.wait(0.25)
    trial.pedal("S", False)
    check(abs(trial.movement.get_forward_speed()) < 45 and trial.movement.get_target_gear() == 0,
          "Forward and reverse inputs cannot propel the disabled car")

    trial.wall(0, u.Vector(0, -151, 112), u.Vector(7.0, 0.4, 2.4))
    yield from trial.tap("Gamepad_FaceButton_Top")
    yield from until(lambda: trial.driver.get_editor_property("state") == STATE.ON_FOOT, 4,
                     "Manual alternate exit did not return the driver to on-foot control")
    check(trial.player.get_attach_parent_actor() is None and trial.player.get_actor_enable_collision(),
          "Blocked driver door falls back to a reachable exit")
    trial.move_pawn(trial.player, u.Vector(-1050, -480, 110))
    check(len(trial.enemies) == 2, "The blast test has two enemy samples")
    trial.move_pawn(trial.enemies[0], u.Vector(185, 390, 112))
    trial.move_pawn(trial.enemies[1], u.Vector(157, -230, 112))
    yield from trial.camera()
    yield from trial.capture("Dented")
    delay = damage.get_editor_property("explosion_delay")
    yield from until(lambda: trial.now() - started > delay - 0.18, 12, "Explosion countdown did not advance")
    car_before = trial.car.get_actor_location()
    enemy_mesh = trial.enemies[0].get_component_by_class(u.SkeletalMeshComponent)
    pelvis_before = enemy_mesh.get_socket_location("pelvis")
    u.GameplayStatics.set_global_time_dilation(trial.world, 0.25)
    trial.shoot_damage(50, u.Vector(218, 0, 70))
    yield from until(damage.has_exploded, 5, "The sedan did not explode")
    REPORT["explosion_delay_seconds"] = damage.get_explosion_world_time() - started
    yield from trial.wait(0.23)
    recoil = (car_before - trial.car.get_actor_location()).dot(trial.car.get_actor_forward_vector())
    REPORT["sedan_recoil_cm"] = recoil
    check(8 < recoil < 110, "The exploding chassis recoils a short distance")
    recovery = trial.enemies[0].get_component_by_class(u.SDBVehicleImpactRecoveryComponent)
    displaced = enemy_mesh.get_socket_location("pelvis").y - pelvis_before.y
    REPORT["on_foot_launch_cm"] = displaced
    check(recovery and recovery.is_in_vehicle_impact_ragdoll() and displaced > 20,
          "An exposed character is thrown away from the blast into ragdoll")
    yield from trial.capture("Explosion")
    u.GameplayStatics.set_global_time_dilation(trial.world, 1.0)
    check(abs(REPORT["explosion_delay_seconds"] - delay) < 0.25, "Additional damage does not restart the explosion countdown")
    check(0 < health(trial.enemies[0]) < 100 and health(trial.enemies[1]) == 100 and health(trial.player) == 200,
          "Nearby exposed character takes damage while a wall and distance protect the others")
    hit_health = health(trial.enemies[0])
    REPORT["on_foot_damage_at_four_metres"] = 100 - hit_health
    check(100 - hit_health >= 65, "The enlarged blast does substantial damage from four metres")
    trial.disable_with_gunfire()
    yield from trial.wait(1.0)
    check(health(trial.enemies[0]) == hit_health, "The wreck cannot inflict a second blast")
    check(any("ScorchedPaint" in trial.parts["DamageFrontBody"].get_material(i).get_name()
              for i in range(trial.parts["DamageFrontBody"].get_num_materials())),
          "The exploded sedan retains scorched paint")
    check(all(trial.parts[name].get_editor_property("static_mesh").get_name().endswith("Wreck")
              for name in ("DamageFrontBody", "SM_Frame", "DriverFrontDoor", "PassengerFrontDoor",
                           "DamageFrontGlass", "SM_All_Trans", "DriverFrontDoorGlass", "PassengerFrontDoorGlass")),
          "All eight body and glass render components use permanent wreck meshes")
    check_scorched_parts(trial.car, "The starter sedan", has_fractured_glass=True)
    check(all(trial.parts[name].get_editor_property("static_mesh").get_name().endswith("_BurstWreck")
              for name in trial.intact_wheels),
          "All four exploded sedan tires switch to torn, collapsed wheel meshes")
    yield from trial.wait(1.5)
    effects = {component.get_asset().get_name() for component in trial.car.get_components_by_class(u.NiagaraComponent)
               if component.get_asset() and component.is_active()}
    check({"NS_Spark_Continuous", "NS_Chimney_Smoke"} <= effects, "The wreck has active embers and smoke after the burst")
    yield from trial.capture("Wreck")
    yield from until(lambda: not recovery.is_in_vehicle_impact_ragdoll(), 20,
                     "The surviving blast victim did not recover from ragdoll")
    check(health(trial.enemies[0]) > 0 and trial.enemies[0].get_actor_enable_collision(),
          "A surviving knocked-down character finishes the get-up and restores collision")
    LEVEL.editor_request_end_play()
    yield from until(lambda: EDITOR.get_game_world() is None, 14, "First PIE session did not end")

    trial = Trial()
    yield from trial.start()
    yield from trial.board()
    trial.wall(0, u.Vector(0, -151, 112), u.Vector(7.0, 0.4, 2.4))
    trial.disable_with_gunfire()
    yield from trial.tap("F")
    yield from until(lambda: trial.driver.get_editor_property("state") == STATE.ON_FOOT, 4,
                     "The driver could not use the opposite door")
    check(trial.player.get_attach_parent_actor() is None and trial.player.get_actor_enable_collision(),
          "The alternate exit restores driver collision")
    LEVEL.editor_request_end_play()
    yield from until(lambda: EDITOR.get_game_world() is None, 14, "Second PIE session did not end")

    trial = Trial()
    yield from trial.start()
    yield from trial.board()
    trial.wall(0, u.Vector(0, -151, 112), u.Vector(7.0, 0.4, 2.4))
    trial.wall(1, u.Vector(0, 151, 112), u.Vector(7.0, 0.4, 2.4))
    trial.disable_with_gunfire()
    started = trial.now()
    yield from trial.tap("F")
    check(trial.player.get_attach_parent_actor() == trial.car,
          "The driver remains seated when neither door has a safe exit")
    check(trial.driver.should_show_blocked_exit(), "A rejected exit displays the blocked-exit prompt")
    yield from until(trial.damage.has_exploded, 12, "Blocked occupied sedan did not explode")
    REPORT["blocked_explosion_delay_seconds"] = trial.damage.get_explosion_world_time() - started
    check(abs(REPORT["blocked_explosion_delay_seconds"] - trial.damage.get_editor_property("explosion_delay")) < 0.35,
          "Blocked exits and seated occupants do not delay the explosion")
    check(health(trial.player) == 0, "The seated driver takes direct blast damage")
    yield from until(lambda: trial.driver.get_editor_property("state") == STATE.ON_FOOT, 3,
                     "Fatal blast did not release the vehicle driver state")
    check(trial.player.get_attach_parent_actor() is None, "Fatal blast detaches the driver and clears vehicle state")
    LEVEL.editor_request_end_play()
    yield from until(lambda: EDITOR.get_game_world() is None, 14, "Occupied PIE session did not end")

    trial = Trial()
    yield from trial.start()
    fleet = u.GameplayStatics.get_all_actors_of_class(trial.world, u.SDBDrivableVehicle)
    chain_cars = []
    for label, location in (("SportSedan", u.Vector(580, 30, 35)), ("Taxi", u.Vector(1170, 30, 35)),
                            ("Pickup", u.Vector(145, 645, 35)), ("PoliceSedan", u.Vector(90, -540, 35)),
                            ("DeliveryVan", u.Vector(-500, 1200, 35))):
        car, = [actor for actor in fleet if actor.actor_has_tag("SDB.Drivable" + label)]
        anchor = trial.car.get_actor_location()
        car.set_actor_location_and_rotation(u.Vector(anchor.x + location.x, anchor.y + location.y, location.z),
                                            u.Rotator(), False, True)
        chain_cars.append(car)
    first, second, partial, shielded, distant = chain_cars
    trial.wall(0, u.Vector(100, -270, 150), u.Vector(8.0, 0.4, 3.0))
    trial.move_pawn(trial.enemies[0], u.Vector(175, 205, 112))
    yield from trial.camera(u.Vector(1160, 1390, 510), u.Vector(650, 0, 90))
    trial.disable_with_gunfire()
    yield from trial.wait(5.1)
    first_before = first.get_actor_location()
    partial_before = partial.get_actor_location()
    shielded_before = shielded.get_actor_location()
    distant_before = distant.get_actor_location()
    yield from until(trial.damage.has_exploded, 12, "The initiating sedan did not explode")
    near_damage = first.get_component_by_class(u.SDBVehicleDamageComponent)
    check(near_damage and near_damage.is_drive_disabled() and not near_damage.has_exploded(),
          "The first blast cuts a nearby variant's drive before its delayed explosion")
    regions = (REGION.FRONT, REGION.REAR, REGION.DRIVER_SIDE, REGION.PASSENGER_SIDE)

    def total_damage(car):
        component = car.get_component_by_class(u.SDBVehicleDamageComponent)
        return sum(component.get_region_damage(region) for region in regions)

    check(total_damage(second) == 0,
          "The second variant starts outside the initiating explosion's radius")
    partial_damage = partial.get_component_by_class(u.SDBVehicleDamageComponent)
    check(partial_damage and not partial_damage.is_drive_disabled(),
          "A vehicle farther from the blast only takes partial damage")
    REPORT["partial_vehicle_damage"] = total_damage(partial)
    check(0 < REPORT["partial_vehicle_damage"] < partial_damage.get_editor_property("disable_drive_damage"),
          "The partial blast damage remains below the explosion threshold")
    check(not u.SystemLibrary.is_valid(trial.enemies[0]) or health(trial.enemies[0]) == 0,
          "An exposed character close to the blast takes fatal damage")
    yield from trial.wait(0.24)
    REPORT["near_vehicle_displacement_cm"] = first.get_actor_location().x - first_before.x
    REPORT["partial_vehicle_displacement_cm"] = partial.get_actor_location().y - partial_before.y
    check(REPORT["near_vehicle_displacement_cm"] > 20 and REPORT["partial_vehicle_displacement_cm"] > 5
          and REPORT["near_vehicle_displacement_cm"] > REPORT["partial_vehicle_displacement_cm"],
          "Both exposed vehicles are pushed outwards, with more knockback closer to the blast")
    yield from until(near_damage.has_exploded, 5, "The first nearby vehicle did not explode")
    check_scorched_parts(first, "The sport sedan in the chain", has_fractured_glass=False)
    second_damage = second.get_component_by_class(u.SDBVehicleDamageComponent)
    check(second_damage and second_damage.is_drive_disabled() and not second_damage.has_exploded(),
          "The first variant propagates the blast to the second variant")
    u.GameplayStatics.set_global_time_dilation(trial.world, 0.3)
    yield from until(second_damage.has_exploded, 8, "The second nearby vehicle did not explode")
    yield from trial.wait(0.16)
    yield from trial.capture("Chain")
    u.GameplayStatics.set_global_time_dilation(trial.world, 1.0)
    check(total_damage(shielded) == 0
          and (shielded.get_actor_location() - shielded_before).length() < 12,
          "A nearby vehicle behind a wall takes neither damage nor knockback")
    check(total_damage(distant) == 0
          and (distant.get_actor_location() - distant_before).length() < 12,
          "A vehicle beyond the blast radius takes neither damage nor knockback")
    check(not partial_damage.is_drive_disabled() and not partial_damage.has_exploded(),
          "The partially damaged vehicle never joins this chain")
    REPORT["passed"] = True


def tick(_delta):
    try:
        next(test)
        return
    except StopIteration:
        u.log("SDB_SEDAN_DAMAGE_PIE_PASSED")
    except Exception:
        REPORT["error"] = traceback.format_exc()
        u.log_error(REPORT["error"])
    u.unregister_slate_post_tick_callback(handle)
    OUTPUT.write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    LEVEL.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


def prepare_map():
    if LEVEL.is_in_play_in_editor():
        raise RuntimeError("Stop PIE before running the sedan damage test")
    world = EDITOR.get_editor_world()
    if not world or world.get_path_name().split(".", 1)[0] != MAP:
        if u.EditorLoadingAndSavingUtils.get_dirty_map_packages() or not LEVEL.load_level(MAP):
            raise RuntimeError("Save pending map edits before loading the integration map")


if __name__ == "__main__":
    prepare_map()
    u.EditorPythonScripting.set_keep_python_script_alive(True)
    test = run()
    handle = u.register_slate_post_tick_callback(tick)
