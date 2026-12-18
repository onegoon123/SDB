"""Validate the sedan's physical pedestrian impacts in the integration map."""
import json
import runpy
import time
import traceback
from pathlib import Path

import unreal


LEVEL = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
EDITOR = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
ROOT = Path(unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_dir())).resolve().parent
OUTPUT = ROOT / ".setup" / "VehicleImpactPIE.json"
SHOTS = ROOT / ".setup" / "VehicleImpact"
SHOTS.mkdir(exist_ok=True)
HIGH = runpy.run_path(str(ROOT / "Tools/World/HanbitCity/P75/Quality.py"))["high"]
MAP = "/Game/Maps/L_SDB_Integration"
REPORT = {"passed": False, "geometry_passed": False,
          "runtime_loaded": hasattr(unreal, "SDBVehicleImpactRecoveryComponent"), "checks": []}


def check(condition, message):
    if not condition:
        raise AssertionError(message)
    REPORT["checks"].append(message)


def until(condition, seconds, description):
    deadline = time.monotonic() + seconds
    while not condition():
        if time.monotonic() >= deadline:
            raise TimeoutError(description)
        yield


def wait(seconds):
    finished = time.monotonic() + seconds
    yield from until(lambda: time.monotonic() >= finished, seconds + 1, "Frame wait timed out")


def run():
    HIGH(EDITOR.get_editor_world())
    runpy.run_path(str(ROOT / "Tools/Core/Check-Editor.py"))
    LEVEL.editor_request_begin_play()
    yield from until(lambda: EDITOR.get_game_world() is not None, 30, "PIE did not start")
    world = EDITOR.get_game_world()
    REPORT["quality"] = HIGH(world)
    pc = unreal.GameplayStatics.get_player_controller(world, 0)
    player = pc.get_controlled_pawn()
    car, = (actor for actor in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.SDBDrivableVehicle)
            if actor.actor_has_tag("SDB.DrivableSedan"))
    chassis = car.get_component_by_class(unreal.SkeletalMeshComponent)
    movement = car.get_component_by_class(unreal.ChaosWheeledVehicleMovementComponent)
    pawns = {"player": player}
    for pawn in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.Pawn):
        if enemy := pawn.get_component_by_class(unreal.SDBEnemyComponent):
            pawns["rifle enemy" if enemy.is_rifle_enemy() else "melee enemy"] = pawn
            # Keep the encounter behavior from steering a target out of the measured lane.
            enemy.set_component_tick_enabled(False)
            pawn.get_controller().stop_movement()
    check(len(pawns) == 3 and all(pawn.get_component_by_class(unreal.CharacterMoverComponent) for pawn in pawns.values()),
          "The integration map has all three Mover characters")
    guard = next(box for box in car.get_components_by_class(unreal.BoxComponent)
                 if box.get_name() == "PedestrianCollision")
    extent = guard.get_scaled_box_extent()
    for name, pawn in pawns.items():
        capsule = pawn.get_component_by_class(unreal.CapsuleComponent)
        check(capsule.get_collision_object_type() == unreal.CollisionChannel.ECC_PAWN,
              f"The {name}'s movement capsule is a Pawn query target")
        center = capsule.get_world_location() - unreal.Vector(0, 0, 16)
        ignored = [car, *(other for other in pawns.values() if other != pawn)]

        def sweep():
            return unreal.SystemLibrary.box_trace_multi_for_objects(
                world, center - unreal.Vector(extent.x + 68, 0, 0), center - unreal.Vector(extent.x + 8, 0, 0),
                extent, unreal.Rotator(), [unreal.ObjectTypeQuery.ECC_PAWN], False,
                ignored, unreal.DrawDebugTrace.NONE, True)

        hits = sweep()
        collision = capsule.get_collision_enabled()
        capsule.set_collision_enabled(unreal.CollisionEnabled.NO_COLLISION)
        try:
            check(hits and not sweep(), f"The sedan's swept box detects the {name}'s movement capsule")
        finally:
            capsule.set_collision_enabled(collision)
    REPORT["geometry_passed"] = True
    if not REPORT["runtime_loaded"]:
        return

    def place(pawn, lane, reverse=False):
        direction = -1 if reverse else 1
        anchor = unreal.Vector(-1550, lane, 110)
        offset = unreal.Vector(-direction * 280, 0, -90)
        movement.set_parked(True)
        car.set_actor_location_and_rotation(anchor + offset, unreal.Rotator(), False, True)
        chassis.set_physics_linear_velocity(unreal.Vector())
        pawn.set_actor_location(anchor, False, True)
        yield from wait(0.55)
        return direction

    def roll(speed):
        movement.set_parked(False)
        movement.set_handbrake_input(False)
        movement.set_sleeping(False)
        chassis.set_physics_linear_velocity(unreal.Vector(speed, 0, 0))

    def health(pawn):
        return pawn.get_component_by_class(unreal.SDBHealthComponent).get_health()

    def active(pawn):
        recovery = pawn.get_component_by_class(unreal.SDBVehicleImpactRecoveryComponent)
        return recovery and recovery.is_in_vehicle_impact_ragdoll()

    yield from wait(1.)
    yield from place(player, 1000)
    initial = health(player)
    roll(225)
    start = car.get_actor_location()
    yield from until(lambda: (car.get_actor_location() - start).length() > 58, 3,
                     "The sedan did not reach the player in the low-speed test")
    yield from wait(0.3)
    check(health(player) == initial and not active(player), "A gentle vehicle contact causes neither damage nor ragdoll")

    for index, (name, pawn) in enumerate(pawns.items()):
        direction = yield from place(pawn, 1500 + index * 600, reverse=name == "melee enemy")
        initial = health(pawn)
        mesh = pawn.get_component_by_class(unreal.SkeletalMeshComponent)
        roll(direction * 930)
        if name == "player":
            capsule = pawn.get_component_by_class(unreal.CapsuleComponent)
            radius = capsule.get_scaled_capsule_radius()
            deadline = time.monotonic() + 3
            while not active(pawn):
                local = unreal.MathLibrary.inverse_transform_location(guard.get_world_transform(),
                                                                      capsule.get_world_location())
                if time.monotonic() > deadline:
                    raise TimeoutError("The player did not enter impact ragdoll")
                if abs(local.y) < extent.y and abs(local.x) < extent.x + radius:
                    raise AssertionError("The sedan reached the player a frame before impact ragdoll started")
                pelvis_before_hit = mesh.get_socket_location("pelvis")
                head_before_hit = mesh.get_socket_location("head")
                yield
            check(True, "The player starts ragdoll by the first frame of vehicle contact")
            pelvis_step = (mesh.get_socket_location("pelvis") - pelvis_before_hit).x * direction
            head_step = (mesh.get_socket_location("head") - head_before_hit).x * direction
            check(pelvis_step > 4 and head_step > pelvis_step + 2,
                  "The pelvis and upper body lean away on the first impact frame")
        else:
            yield from until(lambda: active(pawn), 3, f"The {name} did not enter impact ragdoll")
        hit_health = health(pawn)
        check(0 < hit_health < initial and mesh.is_simulating_physics("pelvis") and
              mesh.get_physics_linear_velocity("pelvis").x * direction > 100,
              f"The {name} loses health and is pushed by the vehicle")
        if name == "player":
            check(pc.is_move_input_ignored(), "The player cannot move while knocked down")
        if name in ("player", "melee enemy"):
            movement.set_target_gear(direction, True)
            movement.set_throttle_input(0.7 if direction > 0 else 0.0)
            movement.set_brake_input(0.7 if direction < 0 else 0.0)
            forward_position = car.get_actor_location().x * direction
            deadline = unreal.GameplayStatics.get_time_seconds(world) + 0.5
            overlap_frames = 0
            while unreal.GameplayStatics.get_time_seconds(world) < deadline:
                for bone in ("pelvis", "spine_03"):
                    hit = unreal.SystemLibrary.sphere_overlap_components(
                        world, mesh.get_socket_location(bone), 2.0, [unreal.ObjectTypeQuery.ECC_VEHICLE],
                        unreal.SkeletalMeshComponent, [pawn])
                    if hit and chassis in hit:
                        overlap_frames += 1
                        break
                yield
            movement.set_throttle_input(0.0)
            movement.set_brake_input(0.0)
            check(car.get_actor_location().x * direction > forward_position + 50,
                  f"The sedan keeps rolling after hitting the {name}")
            check(overlap_frames <= 1, f"The moving chassis does not pass through the {name}'s torso")
        movement.set_parked(True)
        yield from wait(0.25)
        check(health(pawn) == hit_health, f"The {name} takes damage once for the continuous contact")
        yield from until(lambda: not active(pawn), 14, f"The {name} did not recover")
        if name == "player":
            check(not pc.is_move_input_ignored(), "Getting up restores the player's input")

    # Use real traffic pawns of both skeleton variants and the sedan's Chaos chassis.
    V, system, game = unreal.Vector, unreal.SystemLibrary, unreal.GameplayStatics
    cmd = lambda text: system.execute_console_command(world, text, pc)
    cmd("DisableAllScreenMessages")
    cmd("sdb.Test.CitizenFight")
    cmd("summon /Script/Engine.CameraActor")
    yield
    citizens = sorted(game.get_all_actors_of_class(world, unreal.SDBTrafficCitizen),
                      key=lambda p: p.get_actor_location().y)
    check(len(citizens) == 3, "Spawned three traffic pedestrians")
    camera = game.get_actor_of_class(world, unreal.CameraActor)
    pc.set_view_target_with_blend(camera, 0.)
    samples = REPORT["pedestrians"] = []

    def photo(name):
        cmd("Shot -nosuffix filename=" + (SHOTS / (name + ".png")).as_posix())

    for i, (walker, speed) in enumerate(zip(citizens, [600., -1150., 1900.])):
        lane = 900 + i * 1150
        direction = yield from place(walker, lane, reverse=speed < 0)
        body = next(c for c in walker.get_components_by_class(unreal.SkeletalMeshComponent)
                    if c.get_name() == "SkeletalMesh")
        capsule = walker.get_component_by_class(unreal.CapsuleComponent)
        start = walker.get_actor_location()
        focus = start + V(direction * 180, 0, -20)
        camera.set_actor_location_and_rotation(focus + V(0, 720, 137),
            unreal.MathLibrary.find_look_at_rotation(focus + V(0, 720, 137), focus), False, True)
        hp = health(walker)
        sample = {"speed_cm_s": speed, "hp_before": hp}
        samples.append(sample)
        if not i:
            yield from wait(.3)
            check(not active(walker) and health(walker) == hp, "Stationary car leaves pedestrian standing")
        roll(speed)
        yield from until(lambda: active(walker) or health(walker) < hp, 3, "Pedestrian missed by car")
        sample.update(damage=hp-health(walker), pelvis_x=body.get_physics_linear_velocity("pelvis").x,
                      physics=body.is_simulating_physics("pelvis"), recovering=bool(active(walker)))
        unreal.log("SDB_PEDESTRIAN " + str(sample))
        check(active(walker) and sample["physics"] and sample["pelvis_x"] * direction > 100,
              "Pedestrian enters physical ragdoll in the impact direction")
        yield from wait(.25)
        photo("Impact" + str(i))
        movement.set_parked(True)
        if i: movement.set_handbrake_input(True)
        yield from wait(.35)
        check(health(walker) == hp - sample["damage"], "Contact does not apply repeated damage")
        if i == 2:
            yield from wait(1.8)
            check(health(walker) == 0 and body.is_simulating_physics("pelvis"), "Fatal pedestrian stays down")
            break
        check(0 < health(walker) < hp, "Moderate impact is survivable")
        deadline = time.monotonic()+12
        sample["rest"] = []
        while body.is_simulating_physics("pelvis"):
            if time.monotonic() > deadline:
                raise TimeoutError("Pedestrian did not settle")
            if time.monotonic() >= deadline-12+len(sample["rest"]):
                p = body.get_socket_location("pelvis")
                sample["rest"].append([p.to_tuple(), car.get_actor_location().to_tuple(),
                                       body.get_physics_linear_velocity("pelvis").length(),
                                       body.get_physics_angular_velocity_in_radians("head").length()])
                eye = p+V(direction*400,-360,360)
                camera.set_actor_location_and_rotation(eye,
                    unreal.MathLibrary.find_look_at_rotation(eye,p),False,True)
                if len(sample["rest"]) in (2,6): photo("Rest"+str(i))
            yield
        yield from wait(.65)
        p = body.get_socket_location("pelvis")
        eye = p+V(direction*235,-420,135)
        camera.set_actor_location_and_rotation(eye, unreal.MathLibrary.find_look_at_rotation(eye,p),False,True)
        photo("Recover" + str(i))
        yield from until(lambda: not active(walker), 7, "Pedestrian did not stand")
        yield from wait(.3)
        photo("Standing" + str(i))
        sample["moved_cm"] = (walker.get_actor_location()-start).length()
        check(sample["moved_cm"] < 1450, "No runaway sliding across the pavement")
        sample["height_cm"] = (body.get_socket_location("head")-body.get_socket_location("foot_l")).z
        check(capsule.get_collision_enabled() != unreal.CollisionEnabled.NO_COLLISION and
              body.get_attach_parent() == capsule and sample["height_cm"] > 110 and
              walker.get_editor_property("state") == unreal.SDBCitizenState.WALKING,
              "Pedestrian stands and regains walking collision")
    check(0 < samples[0]["damage"] < samples[1]["damage"] < samples[2]["damage"],
          "Increasing impact produces increasing damage")
    pc.set_view_target_with_blend(player, 0.)
    enemy = pawns["melee enemy"]
    yield from place(enemy, 3900)
    roll(1730)
    yield from until(lambda: not unreal.SystemLibrary.is_valid(enemy) or health(enemy) == 0, 3,
                     "The high-speed impact did not defeat the weakened enemy")
    check(active(enemy) and enemy.get_component_by_class(unreal.SkeletalMeshComponent).is_simulating_physics("pelvis"),
          "Fatal vehicle damage leaves the enemy in ragdoll")
    REPORT["passed"] = True


def tick(_delta):
    try:
        next(test)
        return
    except StopIteration:
        unreal.log("SDB_VEHICLE_IMPACT_PIE_PASSED" if REPORT["passed"] else "SDB_VEHICLE_IMPACT_GEOMETRY_PASSED")
    except Exception:
        REPORT["error"] = traceback.format_exc()
        unreal.log_error(REPORT["error"])
    unreal.unregister_slate_post_tick_callback(handle)
    OUTPUT.write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    LEVEL.editor_request_end_play()
    unreal.EditorPythonScripting.set_keep_python_script_alive(False)


if __name__ == "__main__":
    editor_world = EDITOR.get_editor_world()
    if LEVEL.is_in_play_in_editor() or not editor_world or editor_world.get_path_name().split(".", 1)[0] != MAP:
        raise RuntimeError("Open the integration map outside PIE before running the test")
    unreal.EditorPythonScripting.set_keep_python_script_alive(True)
    test = run()
    handle = unreal.register_slate_post_tick_callback(tick)
