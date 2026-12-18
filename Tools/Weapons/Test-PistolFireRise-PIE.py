"""Measure rendered pistol arms from the first hip-fire frame, without saving assets."""
import json
import math
import time
import traceback
from pathlib import Path
import unreal

ROOT = Path(unreal.Paths.project_dir()).resolve().parent
LEVEL = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
EDITOR = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
REPORT = {"passed": False, "checks": [], "shots": []}
START = time.monotonic()
unreal.EditorPythonScripting.set_keep_python_script_alive(True)


def check(ok, message):
    if not ok:
        raise AssertionError(message)
    REPORT["checks"].append(message)


def run():
    while not EDITOR.get_game_world():
        yield
    world = EDITOR.get_game_world()
    def now():
        return unreal.GameplayStatics.get_time_seconds(world)
    def wait(seconds):
        until = now() + seconds
        while now() < until:
            yield
    yield from wait(4)
    pc = unreal.GameplayStatics.get_player_controller(world, 0)
    pawn = pc.get_controlled_pawn()
    combat = pc.get_editor_property("weapons")
    mesh = next(m for m in pawn.get_components_by_class(unreal.SkeletalMeshComponent) if m.get_name().startswith("SkeletalMesh"))
    overlay = mesh.get_post_process_instance()
    def key(name, down=True):
        unreal.SDBWeaponEditorLibrary.send_test_key(pc, name, down)
    def hands():
        # Relative to pelvis cancels root offset and world movement, retaining
        # torso aiming so an inverted spine correction cannot hide a dip.
        pelvis = mesh.get_socket_transform("pelvis", unreal.RelativeTransformSpace.RTS_COMPONENT).translation.z
        return {b: mesh.get_socket_transform(b, unreal.RelativeTransformSpace.RTS_COMPONENT).translation.z - pelvis
                for b in ("hand_r", "hand_l")}
    def grip():
        transforms = {b: mesh.get_socket_transform(b, unreal.RelativeTransformSpace.RTS_COMPONENT)
                      for b in ("hand_r", "hand_l", "lowerarm_r", "lowerarm_l")}
        right = transforms["hand_r"]
        left = transforms["hand_l"]
        relative = unreal.MathLibrary.make_relative_transform(left, right)
        return {"distance": (left.translation-right.translation).length(),
                "elbow_span": (transforms["lowerarm_l"].translation-transforms["lowerarm_r"].translation).length(),
                "relative_position": [relative.translation.x, relative.translation.y, relative.translation.z]}
    key("One")
    yield
    key("One", False)
    yield from wait(3)
    check(combat.get_editor_property("weapon_state") == unreal.SDBWeaponState.READY, "Pistol draw completes")
    for pitch, moving, ads in ((0, False, False), (25, False, False), (-25, False, False), (0, True, False), (0, False, True), (25, False, True)):
        pc.set_control_rotation(unreal.Rotator(pitch=pitch, yaw=0, roll=0))
        if moving:
            key("W")
        if ads:
            key("RightMouseButton")
        yield from wait(.8)
        baseline = hands()
        count = combat.get_editor_property("shots_fired")
        start = now()
        gun = unreal.GameplayStatics.get_all_actors_of_class(world, unreal.SDBWeaponActor)[0]
        sample = {"pitch": pitch, "moving": moving, "ads": ads, "baseline": baseline,
                  "baseline_grip": grip(), "baseline_gun_pitch": gun.get_actor_rotation().pitch, "frames": []}
        REPORT["shots"].append(sample)
        key("LeftMouseButton")
        fire_start = now() if combat.get_editor_property("shots_fired") > count else None
        while fire_start is None or now() - fire_start < .36:
            if now()-start > 3:
                raise TimeoutError("Pistol posture never became ready")
            yield
            key("LeftMouseButton", False)
            if fire_start is None and combat.get_editor_property("shots_fired") > count:
                fire_start = now()
            gun = unreal.GameplayStatics.get_all_actors_of_class(world, unreal.SDBWeaponActor)[0]
            direction = combat.get_aim_target_world() - gun.get_actor_location()
            dot = direction.dot(gun.get_actor_forward_vector()) / max(direction.length(), .001)
            sample["frames"].append({"time": now()-start, "hands": hands(),
                "grip": grip(),
                "gun_pitch": gun.get_actor_rotation().pitch,
                "aim_error": math.degrees(math.acos(max(-1, min(1, dot)))),
                "body_weight": overlay.get_upper_body_weight(), "aim_weight": overlay.get_aim_weight()})
        sample["preparation_seconds"] = fire_start-start
        for frame in sample["frames"]:
            frame["time"] -= sample["preparation_seconds"]
        check(combat.get_editor_property("shots_fired") == count + 1, "A single pistol shot is registered")
        if ads:
            # Recoil deliberately moves the barrel away from the target. Check
            # precise aim again after the entire fire clip has finished.
            yield from wait(combat.get_definition().get_editor_property("fire_animation").get_play_length() + .1)
            gun = unreal.GameplayStatics.get_all_actors_of_class(world, unreal.SDBWeaponActor)[0]
            direction = combat.get_aim_target_world() - gun.get_actor_location()
            dot = direction.dot(gun.get_actor_forward_vector()) / max(direction.length(), .001)
            check(math.degrees(math.acos(max(-1, min(1, dot)))) < 6, "ADS barrel returns to camera target after recoil")
        # Do all scenarios before asserting so the failing trace remains useful.
        key("W", False)
        key("RightMouseButton", False)
        yield from wait(1)
    for sample in REPORT["shots"]:
        label = f"pitch={sample['pitch']}, moving={sample['moving']}"
        frames = sample["frames"]
        if sample["ads"]:
            max_gap = max(f["grip"]["distance"] for f in frames)
            check(max_gap < sample["baseline_grip"]["distance"] + 6,
                  f"{label}: support hand stays together with pistol grip (max gap {max_gap:.2f} cm)")
            recoil_rise = max(f["gun_pitch"] for f in frames if f["time"] < .15) - sample["baseline_gun_pitch"]
            check(recoil_rise > .1, label + ": firing recoil raises the pistol barrel")
            for bone in ("hand_r", "hand_l"):
                dip = sample["baseline"][bone] - min(f["hands"][bone] for f in frames if f["time"] < .2)
                check(dip < 4, f"{label}: ADS {bone} recoil does not push the arm down ({dip:.2f} cm)")
            continue
        for bone in ("hand_r", "hand_l"):
            dip = sample["baseline"][bone] - min(f["hands"][bone] for f in frames)
            check(dip < 4, f"{label}: {bone} does not dip below relaxed height ({dip:.2f} cm)")
            rise = max(f["hands"][bone] for f in frames) - sample["baseline"][bone]
            check(rise > 12, f"{label}: {bone} rises into firing posture ({rise:.2f} cm)")
        max_gap = max(f["grip"]["distance"] for f in frames)
        check(max_gap < sample["baseline_grip"]["distance"] + 2,
              f"{label}: arms do not flare outward while raising the pistol ({max_gap:.2f} cm)")
        late_gap = max(f["grip"]["distance"] for f in frames if f["time"] >= .18)
        check(late_gap < 24, f"{label}: hands converge promptly on the pistol grip ({late_gap:.2f} cm)")
        elbow_bound = max(sample["baseline_grip"]["elbow_span"], frames[-1]["grip"]["elbow_span"]) + 3
        max_elbows = max(f["grip"]["elbow_span"] for f in frames)
        check(max_elbows < elbow_bound, f"{label}: elbows do not swing outward during entry ({max_elbows:.2f} cm)")
        check(frames[-1]["aim_error"] < 10, label + ": firing pose tracks the camera with visible recoil")
    REPORT["passed"] = True


def tick(delta):
    try:
        if time.monotonic()-START > 80:
            raise TimeoutError("Pistol fire rise test timed out")
        next(TEST)
        return
    except StopIteration:
        unreal.log("SDB_PISTOL_FIRE_RISE_PIE_PASSED")
    except Exception:
        REPORT["error"] = traceback.format_exc()
        unreal.log_error(REPORT["error"])
    if EDITOR.get_game_world():
        pc = unreal.GameplayStatics.get_player_controller(EDITOR.get_game_world(), 0)
        for name in ("W", "LeftMouseButton", "RightMouseButton"):
            unreal.SDBWeaponEditorLibrary.send_test_key(pc, name, False)
    unreal.unregister_slate_post_tick_callback(HANDLE)
    (ROOT / ".setup" / "PistolFireRisePIE.json").write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    LEVEL.editor_request_end_play()


if LEVEL.is_in_play_in_editor():
    raise RuntimeError("Stop PIE before running the pistol fire test")
if not globals().get("REUSE_CURRENT_LEVEL", False):
    LEVEL.load_level("/Game/Maps/L_SDB_Integration")
TEST = run()
HANDLE = unreal.register_slate_post_tick_callback(tick)
LEVEL.editor_request_begin_play()
