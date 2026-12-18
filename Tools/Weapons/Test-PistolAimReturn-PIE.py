"""Sample rendered arms during pistol ADS/fire return and interrupted lowering."""
import json
import math
import time
import traceback
from pathlib import Path
import unreal

ROOT = Path(unreal.Paths.project_dir()).resolve().parent
LEVEL = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
EDITOR = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
REPORT = {"passed": False, "checks": [], "cases": [], "interruptions": [], "images": []}
START = time.monotonic()
unreal.EditorPythonScripting.set_keep_python_script_alive(True)


def check(ok, message):
    if not ok:
        raise AssertionError(message)
    REPORT["checks"].append(message)
    unreal.log("SDB_PISTOL_AIM_RETURN: " + message)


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
    mesh = next(m for m in pawn.get_components_by_class(unreal.SkeletalMeshComponent) if m.get_name().startswith("SkeletalMesh"))
    overlay = mesh.get_post_process_instance()
    def key(name, down=True):
        unreal.SDBWeaponEditorLibrary.send_test_key(pc, name, down)
    def pose():
        pelvis = mesh.get_socket_transform("pelvis", unreal.RelativeTransformSpace.RTS_COMPONENT)
        return {b: unreal.MathLibrary.make_relative_transform(mesh.get_socket_transform(b, unreal.RelativeTransformSpace.RTS_COMPONENT), pelvis)
                for b in ("hand_r", "hand_l", "lowerarm_r", "lowerarm_l")}
    def step(previous, current, dt):
        if dt <= .001:
            return 0., 0.
        position, rotation = 0., 0.
        for bone, transform in current.items():
            position = max(position, (transform.translation-previous[bone].translation).length()/(dt*60))
            a, b = previous[bone].rotation, transform.rotation
            dot = abs(a.x*b.x+a.y*b.y+a.z*b.z+a.w*b.w)
            rotation = max(rotation, math.degrees(2*math.acos(min(1., dot)))/(dt*60))
        return position, rotation
    def capture(label):
        path = str(ROOT / ".setup/PistolAimReturnCaptures" / (label+".png"))
        if not unreal.SDBWeaponEditorLibrary.capture_weapon_test_pose(pc, path):
            raise RuntimeError("Could not capture " + label)
        REPORT["images"].append(path)

    combat.equip_weapon(0)
    yield from wait(2)
    for label, pitch, movement, fire in (("ADS center", 0, None, False), ("ADS up", 30, None, False),
            ("ADS down", -30, None, False), ("ADS forward", 0, "W", False),
            ("ADS strafe", 0, "D", False), ("Hip fire", 0, None, True)):
        pc.set_control_rotation(unreal.Rotator(pitch=pitch, yaw=0, roll=0))
        if movement:
            key(movement)
        yield from wait(.8)
        if fire:
            count = combat.get_editor_property("shots_fired")
            key("LeftMouseButton")
            yield
            key("LeftMouseButton", False)
            deadline = now()+2
            while combat.should_use_aim_pose() or combat.get_editor_property("shots_fired") == count:
                if now() > deadline:
                    raise TimeoutError("Fire pose did not finish its hold")
                yield
        else:
            key("RightMouseButton")
            yield from wait(.6)
            check(overlay.is_fire_pose_ready(), label + " starts from a fully raised pose")
            key("RightMouseButton", False)
        start = now()
        frames, max_step, max_angle, end_step, end_angle = [], 0., 0., 0., 0.
        previous, previous_time = pose(), now()
        while now()-start < .45:
            yield
            weight = overlay.get_upper_body_weight()
            current = pose()
            dt = now()-previous_time
            distance, angle = step(previous, current, dt)
            max_step, max_angle = max(max_step, distance), max(max_angle, angle)
            if weight < .02:
                end_step, end_angle = max(end_step, distance), max(end_angle, angle)
            frames.append({"time": now()-start, "weight": weight, "step_cm_at_60fps": distance, "angle_at_60fps": angle,
                "hands": {b: [t.translation.x, t.translation.y, t.translation.z] for b, t in current.items()}})
            previous, previous_time = current, now()
        finished = next(f["time"] for f in frames if f["weight"] < .001)
        zero = next(i for i, f in enumerate(frames) if f["weight"] <= .00001)
        handoff, preceding = frames[zero], frames[max(0, zero-1)]
        # Walking GASP already swings the arms several cm per frame. Compare
        # the handoff with its live gait, rather than a stationary-pose bound.
        gasp_step, gasp_angle = 0., 0.
        baseline_end = now()+.6
        while now() < baseline_end:
            yield
            current = pose()
            distance, angle = step(previous, current, now()-previous_time)
            gasp_step, gasp_angle = max(gasp_step, distance), max(gasp_angle, angle)
            previous, previous_time = current, now()
        REPORT["cases"].append({"case": label, "finished": finished, "max_step": max_step, "max_angle": max_angle,
            "end_step": end_step, "end_angle": end_angle, "handoff": handoff, "gasp_step": gasp_step, "gasp_angle": gasp_angle, "frames": frames})
        check(.30 <= finished <= .40, label + " blends back to GASP over about 0.35 seconds")
        early = min(frames, key=lambda f: abs(f["time"]-.06))
        check(early["weight"] > .85, label + " starts lowering gently")
        check(all(b["weight"] <= a["weight"]+.001 for a, b in zip(frames, frames[1:])), label + " has a continuous monotonic return")
        check(max_step < 8+gasp_step and max_angle < 30+gasp_angle,
              label + " keeps rendered hand and elbow motion within crossfade plus live gait movement")
        check(handoff["step_cm_at_60fps"] < max(2.5, gasp_step+1, preceding["step_cm_at_60fps"]+1) and
              handoff["angle_at_60fps"] < max(12, gasp_angle+4, preceding["angle_at_60fps"]+4),
              label + " hands and elbows hand off within the live GASP movement range")
        check(overlay.get_upper_body_weight() < .001 and not overlay.is_fire_pose_ready(), label + " completes at the live GASP pose")
        if movement:
            key(movement, False)
        yield from wait(.8)

    # Reverse the lowering midway; a new request must not jump to fully relaxed.
    for trigger in ("RightMouseButton", "LeftMouseButton"):
        key("RightMouseButton")
        yield from wait(.6)
        key("RightMouseButton", False)
        yield from wait(.15)
        weight = overlay.get_upper_body_weight()
        check(.2 < weight < .9, trigger + " interrupts a partial return")
        before, start, previous = combat.get_editor_property("shots_fired"), now(), pose()
        key(trigger)
        yield
        if trigger == "LeftMouseButton":
            key(trigger, False)
        check(overlay.get_upper_body_weight() >= weight-.02, trigger + " resumes from current weight without dropping the arms")
        max_step, max_angle = 0., 0.
        interruption = {"trigger": trigger, "weight": weight, "frames": []}
        REPORT["interruptions"].append(interruption)
        previous = pose()
        previous_time = now()
        while now()-start < .3:
            current = pose()
            distance, angle = step(previous, current, now()-previous_time)
            fired = combat.get_editor_property("shots_fired") > before
            # The return reversal ends at firing readiness. The authored recoil
            # that follows is measured separately by Test-PistolFireRise-PIE.
            if trigger != "LeftMouseButton" or not fired:
                max_step, max_angle = max(max_step, distance), max(max_angle, angle)
            interruption["frames"].append({"time": now()-start, "weight": overlay.get_upper_body_weight(),
                "step": distance, "angle": angle, "fired": fired})
            previous, previous_time = current, now()
            yield
        interruption.update(max_step=max_step, max_angle=max_angle)
        preparing = [f["step"] for f in interruption["frames"] if trigger != "LeftMouseButton" or not f["fired"]]
        speed_change = max((abs(b-a) for a, b in zip(preparing, preparing[1:])), default=0.)
        interruption["max_speed_change"] = speed_change
        check(max_step < 12 and max_angle < 30 and speed_change < 5,
              trigger + " reverses direction without an abrupt frame-to-frame change")
        check(overlay.is_fire_pose_ready(), trigger + " prepares aiming again without an extra return delay")
        if trigger == "LeftMouseButton":
            check(combat.get_editor_property("shots_fired") == before+1, "A tap during return fires exactly once after preparing")
        key(trigger, False)
        yield from wait(1.1)

    # Actual rendered pose captures, with slow game time only for sampling.
    pc.set_control_rotation(unreal.Rotator(pitch=0, yaw=0, roll=0))
    key("RightMouseButton")
    yield from wait(.6)
    unreal.GameplayStatics.set_global_time_dilation(world, .2)
    capture("Raised")
    key("RightMouseButton", False)
    start = now()
    for at, label in ((.12, "Return-120ms"), (.26, "Return-260ms"), (.42, "GASP")):
        while now()-start < at:
            yield
        capture(label)
    unreal.GameplayStatics.set_global_time_dilation(world, 1.)
    REPORT["passed"] = True


def tick(delta):
    try:
        if time.monotonic()-START > 120:
            raise TimeoutError("Pistol return validation timed out")
        next(TEST)
        return
    except StopIteration:
        unreal.log("SDB_PISTOL_AIM_RETURN_PIE_PASSED")
    except Exception:
        REPORT["error"] = traceback.format_exc()
        unreal.log_error(REPORT["error"])
    if EDITOR.get_game_world():
        world = EDITOR.get_game_world()
        unreal.GameplayStatics.set_global_time_dilation(world, 1.)
        pc = unreal.GameplayStatics.get_player_controller(world, 0)
        for name in ("W", "D", "LeftMouseButton", "RightMouseButton"):
            unreal.SDBWeaponEditorLibrary.send_test_key(pc, name, False)
    unreal.unregister_slate_post_tick_callback(HANDLE)
    output = Path(globals().get("REPORT_PATH_OVERRIDE", ROOT / ".setup/PistolAimReturnPIE.json"))
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    LEVEL.editor_request_end_play()


if LEVEL.is_in_play_in_editor():
    raise RuntimeError("Stop PIE before validating pistol return")
if not globals().get("REUSE_CURRENT_LEVEL", False):
    LEVEL.load_level("/Game/Maps/L_SDB_Integration")
TEST = run()
HANDLE = unreal.register_slate_post_tick_callback(tick)
LEVEL.editor_request_begin_play()
