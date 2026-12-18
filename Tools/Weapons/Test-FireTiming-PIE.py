"""Compare first-shot timing while the real camera ray switches hit depth."""
import json
import time
import traceback
from pathlib import Path
import unreal

ROOT = Path(unreal.Paths.project_dir()).resolve().parent
LEVEL = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
EDITOR = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
REPORT = {"passed": False, "checks": [], "cases": []}
OBSTACLES = []
START = time.monotonic()
unreal.EditorPythonScripting.set_keep_python_script_alive(True)


def check(ok, message):
    if not ok:
        raise AssertionError(message)
    REPORT["checks"].append(message)
    unreal.log("SDB_FIRE_TIMING_TEST: " + message)


def run():
    while not EDITOR.get_game_world():
        yield
    world = EDITOR.get_game_world()
    def now():
        return unreal.GameplayStatics.get_time_seconds(world)
    def wait(seconds):
        until = now()+seconds
        while now() < until:
            yield
    yield from wait(4)
    pc = unreal.GameplayStatics.get_player_controller(world, 0)
    pawn = pc.get_controlled_pawn()
    combat = pc.get_editor_property("weapons")
    camera = pc.get_editor_property("player_camera_manager")
    mesh = next(m for m in pawn.get_components_by_class(unreal.SkeletalMeshComponent) if m.get_name().startswith("SkeletalMesh"))
    overlay = mesh.get_post_process_instance()
    def key(name, down=True):
        unreal.SDBWeaponEditorLibrary.send_test_key(pc, name, down)
    def shots():
        return combat.get_editor_property("shots_fired")

    for index, name in enumerate(("Pistol", "Rifle", "Shotgun")):
        combat.equip_weapon(index)
        deadline = now()+6
        while combat.get_editor_property("weapon_state") != unreal.SDBWeaponState.READY:
            if now() > deadline:
                raise TimeoutError("Weapon did not finish drawing")
            yield
        pc.set_control_rotation(unreal.Rotator(pitch=15, yaw=0, roll=0))
        key("RightMouseButton")
        yield from wait(1.3)
        gun = unreal.GameplayStatics.get_all_actors_of_class(world, unreal.SDBWeaponActor)[0]
        forward = unreal.MathLibrary.get_forward_vector(camera.get_camera_rotation())
        camera_position = camera.get_camera_location()
        along = (gun.get_actor_location()-camera_position).dot(forward)
        box = unreal.SDBWeaponEditorLibrary.spawn_weapon_test_obstacle(pc, camera_position+forward*(max(100., along)+180.))
        if not box:
            raise RuntimeError("Could not create the transient target")
        # Accommodate the camera's relaxed/ADS shoulder transition.
        box.set_actor_scale3d(unreal.Vector(.2, 1, 1))
        OBSTACLES.append(box)
        obstacle = box.get_component_by_class(unreal.StaticMeshComponent)
        def collision(blocking):
            before = combat.get_aim_target_world()
            obstacle.set_collision_enabled(unreal.CollisionEnabled.QUERY_ONLY if blocking else unreal.CollisionEnabled.NO_COLLISION)
            return (combat.get_aim_target_world()-before).length()
        key("RightMouseButton", False)
        yield from wait(1.2)
        delays = []
        for case in ("steady", "switch during preparation", "repeated switches"):
            pc.set_control_rotation(unreal.Rotator(pitch=15, yaw=0, roll=0))
            collision(False)
            yield from wait(1.2)
            check(not combat.should_use_aim_pose() and not overlay.is_fire_pose_ready(), name + " " + case + " starts from carry")
            before, ammo, start = shots(), combat.get_ammo(), now()
            key("LeftMouseButton")
            yield
            key("LeftMouseButton", False)
            check(shots() == before and combat.get_ammo() == ammo, name + " " + case + " still blocks an unraised first shot")
            flips, last_flip, blocking = 0, 0., False
            previous_ready = overlay.is_fire_pose_ready()
            max_dt = 0.
            previous_time = now()
            while shots() == before:
                if now()-start > 1:
                    raise TimeoutError(name + " " + case + " stalled on target convergence")
                elapsed = now()-start
                flip = (case == "switch during preparation" and flips == 0 and elapsed >= .18) or (
                    case == "repeated switches" and elapsed >= .05 and elapsed-last_flip >= .05)
                if flip:
                    blocking = not blocking
                    jump = collision(blocking)
                    check(jump > 100, name + " " + case + " changes the actual camera ray target")
                    flips += 1
                    last_flip = elapsed
                previous_ready = overlay.is_fire_pose_ready()
                yield
                max_dt = max(max_dt, now()-previous_time)
                previous_time = now()
            delay = now()-start
            delays.append(delay)
            REPORT["cases"].append({"weapon": name, "case": case, "delay": delay, "target_switches": flips, "max_frame_seconds": max_dt})
            check(previous_ready, name + " " + case + " fires after an evaluated raised posture")
            check(.18 <= delay < .36, name + " " + case + " keeps a bounded posture preparation time")
            yield from wait(1.1)
            check(shots() == before+1 and combat.get_ammo() == ammo-1, name + " " + case + " preserves exactly one queued round")
        check(max(delays)-min(delays) <= .045, name + " first-shot delay stays within 45ms across target changes")

        # Once raised, moving to another object must not create a second wait.
        collision(False)
        key("RightMouseButton")
        yield from wait(1)
        check(overlay.is_fire_pose_ready(), name + " ADS posture is ready")
        check(collision(True) > 100, name + " ADS changes target depth just before fire")
        yield
        before, start = shots(), now()
        key("LeftMouseButton")
        yield
        key("LeftMouseButton", False)
        check(shots() == before+1, name + " new ADS target fires on the next input frame")
        REPORT["cases"].append({"weapon": name, "case": "ADS target switch", "delay": now()-start})
        key("RightMouseButton", False)
        yield from wait(1.2)

        if name == "Rifle":
            collision(False)
            key("LeftMouseButton")
            before, start = shots(), now()
            while shots() == before:
                if now()-start > 1:
                    raise TimeoutError("Automatic rifle did not prepare")
                yield
            times = [now()]
            previous, start, last_flip, blocking = shots(), now(), now(), False
            flips = 0
            while now()-start < .8:
                if now()-last_flip >= .05:
                    blocking = not blocking
                    check(collision(blocking) > 100, "Automatic rifle switches the real ray target")
                    last_flip = now()
                    flips += 1
                yield
                if shots() > previous:
                    times.append(now())
                    previous = shots()
            key("LeftMouseButton", False)
            intervals = [b-a for a, b in zip(times, times[1:])]
            check(len(intervals) >= 6 and flips >= 8, "Rifle continues firing while repeatedly changing targets")
            interval = combat.get_definition().get_editor_property("fire_interval")
            check(all(interval-.025 <= dt <= interval+.045 for dt in intervals), "Target changes do not stall automatic cadence")
            REPORT["automatic_intervals"] = intervals
            yield from wait(1.2)
        box.destroy_actor()
        OBSTACLES.remove(box)
    REPORT["passed"] = True


def tick(delta):
    try:
        if time.monotonic()-START > 120:
            raise TimeoutError("Fire timing test exceeded 120 seconds")
        next(TEST)
        return
    except StopIteration:
        unreal.log("SDB_FIRE_TIMING_PIE_PASSED")
    except Exception:
        REPORT["error"] = traceback.format_exc()
        unreal.log_error(REPORT["error"])
    if EDITOR.get_game_world():
        pc = unreal.GameplayStatics.get_player_controller(EDITOR.get_game_world(), 0)
        for name in ("LeftMouseButton", "RightMouseButton"):
            unreal.SDBWeaponEditorLibrary.send_test_key(pc, name, False)
    for box in OBSTACLES:
        box.destroy_actor()
    unreal.unregister_slate_post_tick_callback(HANDLE)
    output = Path(globals().get("REPORT_PATH_OVERRIDE", ROOT / ".setup/FireTimingPIE.json"))
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    LEVEL.editor_request_end_play()


if LEVEL.is_in_play_in_editor():
    raise RuntimeError("Stop PIE before checking shot timing")
if not globals().get("REUSE_CURRENT_LEVEL", False):
    LEVEL.load_level("/Game/Maps/L_SDB_Integration")
TEST = run()
HANDLE = unreal.register_slate_post_tick_callback(tick)
LEVEL.editor_request_begin_play()
