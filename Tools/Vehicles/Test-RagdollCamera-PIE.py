"""Verify that the gameplay camera frames the player after a sedan blast."""
import json
import runpy
import traceback
from pathlib import Path

import unreal as u


DAMAGE_TEST = runpy.run_path(str(Path(__file__).with_name("Test-SedanDamage-PIE.py")))
Trial = DAMAGE_TEST["Trial"]
until = DAMAGE_TEST["until"]
LEVEL = DAMAGE_TEST["LEVEL"]
EDITOR = DAMAGE_TEST["EDITOR"]
OUTPUT = DAMAGE_TEST["OUTPUT"].with_name("RagdollCameraPIE.json")
REPORT = {"passed": False}
FRAME_BONES = ("head", "pelvis", "hand_l", "hand_r", "foot_l", "foot_r")


def frame_margin(pc, mesh):
    width, height = pc.get_viewport_size()
    if not width or not height:
        raise RuntimeError("The gameplay viewport has no rendered size")
    margins = []
    for bone in FRAME_BONES:
        point = u.GameplayStatics.project_world_to_screen(pc, mesh.get_socket_location(bone), True)
        if point is None:
            return -1.0
        margins.append(min(point.x / width, point.y / height, 1 - point.x / width, 1 - point.y / height))
    return min(margins)


def watch_ragdoll(trial, name, recovering):
    mesh = trial.player.get_component_by_class(u.SkeletalMeshComponent)
    pc = trial.pc
    camera = pc.player_camera_manager
    yield from until(lambda: mesh.is_simulating_physics("pelvis"), 8, f"{name} did not launch the player")
    body_at_launch = mesh.get_socket_location("pelvis")
    camera_at_launch = camera.get_camera_location()
    start = trial.now()
    previous_camera = camera_at_launch
    ragdoll_margins = []
    getup_margins = []
    max_body_travel = 0.0
    max_camera_travel = 0.0
    captured = False
    sample = {}
    REPORT[name] = sample
    while recovering():
        elapsed = trial.now() - start
        if elapsed > 16:
            raise RuntimeError("The launched player did not finish getting up")
        position = camera.get_camera_location()
        pelvis = mesh.get_socket_location("pelvis")
        max_body_travel = max(max_body_travel, (pelvis - body_at_launch).length())
        max_camera_travel = max(max_camera_travel, (position - camera_at_launch).length())
        previous_camera = position
        if mesh.is_simulating_physics("pelvis"):
            if elapsed > 0.18:
                ragdoll_margins.append(frame_margin(pc, mesh))
            head_to_feet_z = mesh.get_socket_location("head").z - mesh.get_socket_location("foot_l").z
            if not captured and elapsed > 0.5 and max_body_travel > 85 and (abs(head_to_feet_z) < 110 or elapsed > 1.0):
                image_name = "PlayerRagdoll" + name.title()
                yield from trial.capture(image_name)
                sample["ragdoll_image"] = DAMAGE_TEST["REPORT"][image_name + "_image"]
                captured = True
        else:
            getup_margins.append(frame_margin(pc, mesh))
        yield

    handoff_step = (camera.get_camera_location() - previous_camera).length()
    yield from trial.wait(0.5)
    sample.update({
        "ragdoll_frames": len(ragdoll_margins),
        "getup_frames": len(getup_margins),
        "ragdoll_min_screen_margin": min(ragdoll_margins, default=-1.0),
        "getup_min_screen_margin": min(getup_margins, default=-1.0),
        "pelvis_travel_cm": max_body_travel,
        "camera_travel_cm": max_camera_travel,
        "recovery_handoff_step_cm": handoff_step,
    })
    u.log("SDB_RAGDOLL_CAMERA_SAMPLE " + name + " " + json.dumps(sample))
    if (len(ragdoll_margins) < 8 or len(getup_margins) < 8 or max_body_travel < 100 or max_camera_travel < 100 or
            min(ragdoll_margins) < 0.04 or min(getup_margins) < 0.04):
        raise AssertionError(f"{name} did not keep the player fully framed during the launch and get-up")
    if handoff_step > 85 or pc.get_view_target() != trial.player or pc.is_move_input_ignored():
        raise AssertionError(f"{name} did not return smoothly to the controllable player camera")


def run():
    trial = Trial()
    yield from trial.start()
    no_notification = u.PropertyAccessChangeNotifyMode.NEVER
    trial.damage.set_editor_property("explosion_delay", 0.9, no_notification)
    trial.damage.set_editor_property("blast_damage", 45.0, no_notification)
    trial.damage.set_editor_property("vehicle_chain_radius", 0.0, no_notification)
    offset = trial.damage.get_editor_property("effect_offset")
    trial.move_pawn(trial.player, u.Vector(offset.x, offset.y + 310, 110))
    yield from trial.wait(0.55)
    camera = trial.pc.player_camera_manager
    trial.pc.set_control_rotation(u.MathLibrary.find_look_at_rotation(
        camera.get_camera_location(), trial.car.get_actor_location()))
    yield from trial.wait(0.2)
    trial.disable_with_gunfire()

    def blast_recovering():
        recovery = trial.player.get_component_by_class(u.SDBVehicleImpactRecoveryComponent)
        return recovery and recovery.is_in_vehicle_impact_ragdoll()

    yield from watch_ragdoll(trial, "blast", blast_recovering)
    LEVEL.editor_request_end_play()
    yield from until(lambda: EDITOR.get_game_world() is None, 12, "The explosion PIE session did not stop")

    trial = Trial()
    yield from trial.start()
    trial.car.set_actor_location_and_rotation(u.Vector(-5650, -6250, 35), u.Rotator(), False, True)
    yield from trial.wait(0.75)
    yield from trial.board()
    trial.pedal("W", True)
    try:
        yield from until(lambda: trial.movement.get_forward_speed() * 0.036 > 19,
                         8, "The car could not accelerate to moving exit speed")
        yield from trial.tap("Gamepad_FaceButton_Top")
        if trial.driver.get_editor_property("state") != u.SDBVehicleDriverState.JUMPING_OUT:
            raise RuntimeError("The moving car did not play the jump exit")
    finally:
        trial.pedal("W", False)
    states = (u.SDBVehicleDriverState.RAGDOLL, u.SDBVehicleDriverState.GETTING_UP)
    yield from watch_ragdoll(trial, "jump", lambda: trial.driver.get_editor_property("state") in states)
    REPORT["passed"] = True


def tick(_delta):
    try:
        next(test)
        return
    except StopIteration:
        u.log("SDB_RAGDOLL_CAMERA_PIE_PASSED")
    except Exception:
        REPORT["error"] = traceback.format_exc()
        u.log_error(REPORT["error"])
    u.unregister_slate_post_tick_callback(handle)
    OUTPUT.write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    LEVEL.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


DAMAGE_TEST["prepare_map"]()
u.EditorPythonScripting.set_keep_python_script_alive(True)
test = run()
handle = u.register_slate_post_tick_callback(tick)
