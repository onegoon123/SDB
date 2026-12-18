"""Change ray-hit depth with a temporary obstacle and sample rendered aim motion."""
import json
import math
import time
import traceback
from pathlib import Path
import unreal

ROOT = Path(unreal.Paths.project_dir()).resolve().parent
LEVEL = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
EDITOR = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
REPORT = {"passed": False, "checks": [], "cases": []}
START = time.monotonic()
OBSTACLES = []
unreal.EditorPythonScripting.set_keep_python_script_alive(True)


def check(ok, message):
    if not ok:
        raise AssertionError(message)
    REPORT["checks"].append(message)
    unreal.log("SDB_AIM_SMOOTHING_TEST: " + message)


def angle(a, b):
    return math.degrees(math.acos(max(-1., min(1., a.dot(b) / max(.0001, a.length()*b.length())))))


def run():
    while not EDITOR.get_game_world():
        yield
    world = EDITOR.get_game_world()
    def now():
        return unreal.GameplayStatics.get_time_seconds(world)
    def wait(seconds):
        end = now()+seconds
        while now() < end:
            yield
    yield from wait(4)
    pc = unreal.GameplayStatics.get_player_controller(world, 0)
    pawn = pc.get_controlled_pawn()
    combat = pc.get_editor_property("weapons")
    camera = pc.get_editor_property("player_camera_manager")
    def key(name, down=True):
        unreal.SDBWeaponEditorLibrary.send_test_key(pc, name, down)
    for index, name in enumerate(("Pistol", "Rifle", "Shotgun")):
        key("RightMouseButton", False)
        combat.equip_weapon(index)
        deadline = now()+6
        while combat.get_editor_property("weapon_state") != unreal.SDBWeaponState.READY:
            if now() > deadline:
                raise TimeoutError("Weapon did not finish equipping")
            yield
        pc.set_control_rotation(unreal.Rotator(pitch=15, yaw=0, roll=0))
        key("RightMouseButton")
        yield from wait(1.3)
        gun, = [actor for actor in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.SDBWeaponActor)
                if actor.get_owner() == pawn]
        camera_position = camera.get_camera_location()
        forward = unreal.MathLibrary.get_forward_vector(camera.get_camera_rotation())
        along = (gun.get_actor_location()-camera_position).dot(forward)
        # First verify full parallax at a reachable distance.
        center = camera_position + forward * (max(100., along)+180.)
        box = unreal.SDBWeaponEditorLibrary.spawn_weapon_test_obstacle(pc, center)
        if not box:
            raise RuntimeError("Could not spawn the temporary aim obstacle")
        component = box.get_component_by_class(unreal.StaticMeshComponent)
        OBSTACLES.append(box)
        yield from wait(.2)

        for blocking, label in ((True, "far to near object"), (False, "near object to far")):
            before_target = combat.get_aim_target_world()
            before_forward = gun.get_actor_forward_vector()
            before_rotation = pc.get_control_rotation()
            component.set_collision_enabled(unreal.CollisionEnabled.QUERY_ONLY if blocking else unreal.CollisionEnabled.NO_COLLISION)
            target = combat.get_aim_target_world()
            distance_jump = (target-before_target).length()
            required_turn = angle(before_forward, target-gun.get_actor_location())
            check(distance_jump > 100., name + " " + label + " changes the actual ray hit depth")
            check(required_turn > 5., name + " " + label + " exercises a visible parallax correction")
            previous = before_forward
            previous_time = now()
            start = now()
            first_step = None
            max_step = 0.
            samples = 0
            while now()-start < .85:
                yield
                current = gun.get_actor_forward_vector()
                dt = now()-previous_time
                if dt > .001:
                    step = angle(previous, current)
                    if first_step is None:
                        first_step = step
                    if now()-start < .30:
                        max_step = max(max_step, step/(dt*60.))
                    samples += 1
                previous, previous_time = current, now()
            final_error = angle(gun.get_actor_forward_vector(), combat.get_aim_target_world()-gun.get_actor_location())
            rotation = pc.get_control_rotation()
            REPORT["cases"].append({"weapon": name, "case": label, "target_jump_cm": distance_jump,
                "required_turn_degrees": required_turn, "first_step_degrees": first_step,
                "max_step_degrees_at_60fps": max_step, "final_error_degrees": final_error, "samples": samples})
            check(samples > 10 and first_step is not None and first_step < required_turn*.75,
                name + " " + label + " eases into the new direction instead of snapping")
            check(max_step < 6., name + " " + label + " keeps rendered barrel motion gradual")
            check(final_error < 3., name + " " + label + " converges to the current target")
            check(abs(rotation.pitch-before_rotation.pitch) < .01 and abs(rotation.yaw-before_rotation.yaw) < .01,
                name + " " + label + " leaves camera input unchanged")

        # The shoulder camera can see a pillar before the player's hands.
        # Keep the real hit and test only the rendered pose against the view.
        for pitch in (0., 20., -20.):
            component.set_collision_enabled(unreal.CollisionEnabled.NO_COLLISION)
            pc.set_control_rotation(unreal.Rotator(pitch=pitch, yaw=0, roll=0))
            yield from wait(.9)
            eye = camera.get_camera_location()
            view = unreal.MathLibrary.get_forward_vector(camera.get_camera_rotation())
            hand_depth = (gun.get_actor_location()-eye).dot(view)
            check(hand_depth > 55., name + " third person view has room for a near pillar")
            box.set_actor_location(eye + view*(hand_depth-30.), False, True)
            component.set_collision_enabled(unreal.CollisionEnabled.QUERY_ONLY)
            yield from wait(.95)
            current_view = unreal.MathLibrary.get_forward_vector(camera.get_camera_rotation())
            hit = combat.get_aim_target_world()
            depth = (hit-eye).dot(view)
            error = angle(gun.get_actor_forward_vector(), current_view)
            case = f"{name} pillar at {pitch:.0f} degrees"
            REPORT["cases"].append({"weapon": name, "case": case, "view_error_degrees": error,
                                    "hit_depth_cm": depth, "original_hand_depth_cm": hand_depth})
            check(0. < depth < hand_depth-15. and (hit-box.get_actor_location()).length() < 19.,
                  case + " preserves the near intersection")
            check(angle(view, current_view) < .5, case + " does not change camera direction")
            check(error < 4., case + " keeps the upper body aligned with the view")
        box.destroy_actor()
        OBSTACLES.remove(box)
        key("RightMouseButton", False)
    REPORT["passed"] = True


def tick(delta):
    try:
        if time.monotonic()-START > 120:
            raise TimeoutError("Aim smoothing test timed out")
        next(TEST)
        return
    except StopIteration:
        unreal.log("SDB_AIM_SMOOTHING_PIE_PASSED")
    except Exception:
        REPORT["error"] = traceback.format_exc()
        unreal.log_error(REPORT["error"])
    if EDITOR.get_game_world():
        pc = unreal.GameplayStatics.get_player_controller(EDITOR.get_game_world(), 0)
        unreal.SDBWeaponEditorLibrary.send_test_key(pc, "RightMouseButton", False)
    for obstacle in OBSTACLES:
        obstacle.destroy_actor()
    unreal.unregister_slate_post_tick_callback(HANDLE)
    output = Path(globals().get("REPORT_PATH_OVERRIDE", ROOT / ".setup/AimTargetSmoothingPIE.json"))
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    LEVEL.editor_request_end_play()


if LEVEL.is_in_play_in_editor():
    raise RuntimeError("Stop PIE before running aim smoothing validation")
if not globals().get("REUSE_CURRENT_LEVEL", False):
    LEVEL.load_level("/Game/Maps/L_SDB_Integration")
TEST = run()
HANDLE = unreal.register_slate_post_tick_callback(tick)
LEVEL.editor_request_begin_play()
