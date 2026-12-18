"""Live pistol entry/exit and all six staged weapon-switch directions."""
import json
import math
import time
import traceback
from pathlib import Path
import unreal

ROOT = Path(unreal.Paths.project_dir()).resolve().parent
LEVEL = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
EDITOR = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
REPORT = {"passed": False, "checks": [], "boundaries": []}
START = time.monotonic()
unreal.EditorPythonScripting.set_keep_python_script_alive(True)


def check(condition, message):
    if not condition:
        raise AssertionError(message)
    REPORT["checks"].append(message)
    unreal.log("SDB_PISTOL_SWITCH_TEST: " + message)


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
    REPORT["ready_debug"] = []
    REPORT["step_debug"] = []

    def key(name, pressed=True):
        unreal.SDBWeaponEditorLibrary.send_test_key(pc, name, pressed)

    def pose():
        return {bone: mesh.get_socket_transform(bone, unreal.RelativeTransformSpace.RTS_COMPONENT)
                for bone in ("hand_r", "hand_l", "upperarm_r", "upperarm_l")}

    def gun():
        actors = unreal.GameplayStatics.get_all_actors_of_class(world, unreal.SDBWeaponActor)
        return actors[0] if actors else None

    unarmed_hand_height = pose()["hand_r"].translation.z

    def observe(label, desired, trigger, destination=None, rapid=False):
        previous = pose()
        previous_time = now()
        state = combat.get_editor_property("weapon_state")
        old_index = combat.get_editor_property("selected_index")
        old_gun = gun()
        old_shots = combat.get_editor_property("shots_fired")
        edge_until = now() + .12
        start = now()
        ready_since = None
        max_step = 0
        max_angle = 0
        relaxed_exit_height = 0
        switch_checked = False
        incoming_checked = False
        frames = 0
        key(trigger)
        while now() - start < 7:
            yield
            frames += 1
            key(trigger, False)
            current_state = combat.get_editor_property("weapon_state")
            selected = combat.get_editor_property("selected_index")
            if current_state != state:
                edge_until = now() + .12
                state = current_state
            if destination is not None and not switch_checked:
                expected_state = unreal.SDBWeaponState.HOLSTERING
                check(current_state == expected_state and selected == old_index,
                      label + " puts away the outgoing weapon before changing its definition")
                check(gun() == old_gun, label + " keeps the outgoing gun attached during lowering")
                key("LeftMouseButton")
                switch_checked = True
            elif destination is not None and frames == 2:
                key("LeftMouseButton", False)
                check(combat.get_editor_property("shots_fired") == old_shots, label + " blocks fire during switching")
            if rapid and frames in (2, 3):
                other = "Two" if frames == 2 else "Three"
                key(other)
            if rapid and frames in (3, 4):
                key("Two" if frames == 3 else "Three", False)
            if destination is not None and selected == destination and current_state == unreal.SDBWeaponState.EQUIPPING and not incoming_checked:
                check(gun() != old_gun and gun().get_editor_property("hidden"), label + " hides the incoming model until hand attachment")
                incoming_checked = True
            current = pose()
            dt = now() - previous_time
            if now() <= edge_until and dt > .001:
                for bone, transform in current.items():
                    step = (transform.translation - previous[bone].translation).length() / (dt * 60)
                    if step > max_step:
                        max_step = step
                        REPORT["step_debug"].append({"label": label, "bone": bone, "time": now()-start,
                            "state": str(current_state), "step_cm_60fps": step, "aim_weight": overlay.get_aim_weight(),
                            "action_time": combat.get_action_time(), "action_playback": combat.get_action_playback_time()})
                    a, b = transform.rotation, previous[bone].rotation
                    dot = abs(a.x*b.x + a.y*b.y + a.z*b.z + a.w*b.w)
                    angle = math.degrees(2*math.acos(min(1, max(-1, dot)))) / (dt * 60)
                    if angle > max_angle:
                        max_angle = angle
                        REPORT.setdefault("rotation_debug", []).append({"label": label, "bone": bone,
                            "time": now()-start, "state": str(current_state), "angle_degrees_60fps": angle})
            if current_state == unreal.SDBWeaponState.READY and selected == desired:
                ready_since = now() if ready_since is None else ready_since
                if desired == 0 and not combat.is_aiming() and not combat.should_use_aim_pose() and now()-ready_since >= .36:
                    relaxed_exit_height = max(relaxed_exit_height, abs(current["hand_r"].translation.z - unarmed_hand_height))
                    REPORT["ready_debug"].append({"label": label, "time": now()-start, "baseline": unarmed_hand_height,
                        "height": current["hand_r"].translation.z, "body_weight": overlay.get_upper_body_weight(),
                        "aim_weight": overlay.get_aim_weight(), "last_shot": combat.get_editor_property("last_shot_time")})
                if now() - ready_since >= (.55 if desired == 0 else .30):
                    break
            previous = current
            previous_time = now()
        check(ready_since is not None, label + " completes in ready state")
        check(gun() is not None and not gun().get_editor_property("hidden"), label + " finishes with the gun in hand")
        check(max_step < 12, f"{label} handoff has no large position jump ({max_step:.2f} cm/60fps frame)")
        check(max_angle < 30, f"{label} handoff has no large rotation jump ({max_angle:.2f} degrees/60fps frame)")
        if desired == 0 and not combat.is_aiming():
            check(relaxed_exit_height < 12, label + " returns directly to relaxed GASP arms without a raised-idle detour")
        if destination is not None:
            check(incoming_checked, label + " completes the lowering and drawing phases")
        REPORT["boundaries"].append({"name": label, "frames": frames, "max_step_cm_60fps": max_step,
            "max_rotation_degrees_60fps": max_angle, "pistol_relaxed_exit_height_error_cm": relaxed_exit_height})

    yield from observe("Pistol draw from GASP", 0, "One")
    key("LeftMouseButton")
    yield
    key("LeftMouseButton", False)
    yield from wait(1)
    yield from observe("Pistol neutral reload", 0, "R")
    key("LeftMouseButton")
    yield
    key("LeftMouseButton", False)
    yield from wait(.7)
    key("RightMouseButton")
    yield from wait(.4)
    yield from observe("Pistol ADS reload", 0, "R")
    key("RightMouseButton", False)
    yield from wait(.5)
    names = ("Pistol", "Rifle", "Shotgun")
    keys = ("One", "Two", "Three")
    for source, destination in ((0,1), (1,2), (2,0), (0,2), (2,1), (1,0)):
        check(combat.get_editor_property("selected_index") == source, "Switch chain starts with " + names[source])
        # Both long-gun -> pistol transitions also cover exiting ADS.
        if destination == 0:
            key("RightMouseButton")
            yield from wait(.4)
        yield from observe(names[source] + " to " + names[destination], destination, keys[destination], destination)
        key("RightMouseButton", False)
        yield from wait(.35)
    yield from observe("Rapid pistol-rifle-shotgun selection", 2, "Two", 2, rapid=True)
    check(combat.get_editor_property("selected_index") == 2 and combat.get_editor_property("pending_weapon_index") == -1,
          "Rapid selection resolves to the latest requested weapon")
    REPORT["passed"] = True


def tick(delta):
    try:
        if time.monotonic() - START > 150:
            raise TimeoutError("Pistol/switch test timed out")
        next(TEST)
        return
    except StopIteration:
        unreal.log("SDB_PISTOL_SWITCH_PIE_PASSED")
    except Exception:
        REPORT["error"] = traceback.format_exc()
        unreal.log_error(REPORT["error"])
    if EDITOR.get_game_world():
        pc = unreal.GameplayStatics.get_player_controller(EDITOR.get_game_world(), 0)
        for name in ("One", "Two", "Three", "R", "LeftMouseButton", "RightMouseButton"):
            unreal.SDBWeaponEditorLibrary.send_test_key(pc, name, False)
    unreal.unregister_slate_post_tick_callback(HANDLE)
    Path(globals().get("REPORT_PATH_OVERRIDE", ROOT / ".setup/PistolSwitchPIE.json")).write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    LEVEL.editor_request_end_play()


if LEVEL.is_in_play_in_editor():
    raise RuntimeError("Stop PIE before running the pistol/switch test")
if not globals().get("REUSE_CURRENT_LEVEL", False):
    LEVEL.load_level("/Game/Maps/L_SDB_Integration")
TEST = run()
HANDLE = unreal.register_slate_post_tick_callback(tick)
LEVEL.editor_request_begin_play()
