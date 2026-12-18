"""Inspect all 11 vehicle performance clips on the integration sedan in rendered PIE."""
import json
from pathlib import Path
import runpy
import traceback
import unreal as u

suite = runpy.run_path(str(Path(__file__).with_name("Test-SedanDamage-PIE.py")))
level = suite["LEVEL"]
until = suite["until"]
output = suite["OUTPUT"].with_name("SeatedPistolPIE.json")
report = dict(passed=False, clips=[], poses={})
v = u.Vector


def run():
    trial = suite["Trial"]()
    yield from trial.start()
    groups = "ViewDistance AntiAliasing Shadow GlobalIllumination Reflection PostProcess Texture Effects Foliage Shading Landscape"
    report["groups"] = {n: u.SystemLibrary.get_console_variable_int_value("sg." + n + "Quality") for n in groups.split()}
    assert set(report["groups"].values()) == {2}
    door = trial.car.get_editor_property("driver_door")
    trial.move_pawn(trial.player, door + v(0, -32, 115))
    yield from trial.wait(.85)
    yield from trial.tap("F")
    yield from until(lambda: trial.driver.get_editor_property("state") == u.SDBVehicleDriverState.DRIVING,
                     10, "Could not board sedan")
    yield from trial.wait(.3)
    mesh = trial.player.get_component_by_class(u.SkeletalMeshComponent)
    overlay = mesh.get_post_process_instance()
    clip = lambda: str(overlay.get_seated_pistol_clip())
    gun = trial.pc.get_editor_property("weapons")
    report["initial"] = [str(gun.get_editor_property("weapon_state")), clip(), overlay.get_name()]
    local = lambda bone: u.MathLibrary.inverse_transform_location(trial.car.get_actor_transform(), mesh.get_socket_location(bone))
    steering, hip = local("hand_l"), local("pelvis")

    def expect(name):
        try:
            yield from until(lambda: clip() == "SDB_AS_Pistol_" + name, 3, "Waiting for " + name)
        except TimeoutError:
            report["unexpected"] = [str(gun.get_editor_property("weapon_state")), clip(), str(overlay)]
            raise
        report["clips"].append(name)

    def record(name):
        pose = {b: [round(x, 1) for x in (local(b).x, local(b).y, local(b).z)] for b in ("hand_r", "hand_l", "head", "pelvis")}
        report["poses"][name] = pose
        assert (local("pelvis") - hip).length() < 4, (name, pose)
        assert (local("hand_l") - steering).length() < 10, (name, pose)

    yield from trial.tap("One")
    yield from expect("Equip")
    yield from expect("Hold_Idle")
    record("Hold")
    # Frame the driver's upper body from inside the car using a temporary PIE camera.
    yield from trial.camera(v(0, 0, 155), v(100, 0, 155))
    camera = trial.pc.get_view_target()
    focus = local("head") - v(0, 0, 10)
    for name, direction in (("Front", v(1, 0, 0)), ("Right", v(0, 1, 0)),
                            ("Back", v(-1, 0, 0)), ("Left", v(0, -1, 0))):
        at = trial.at(focus - direction * 86)
        camera.set_actor_location_and_rotation(at, u.MathLibrary.find_look_at_rotation(at, trial.at(focus)), False, True)
        yield from trial.wait(.15)
        trial.pedal("RightMouseButton", True)
        try:
            yield from trial.wait(.48)
            yield from expect("Point_" + name)
            record("Point_" + name)
            start = local("hand_r")
            yield from trial.tap("LeftMouseButton")
            yield from expect("Shoot_" + name)
            yield from trial.wait(.105)
            record("Shoot_" + name)
            assert (local("hand_r") - start).length() > 1, "No movement during " + name
            if name in ("Left", "Back"):
                yield from trial.capture("Seated" + name)
            yield from expect("Point_" + name)
        finally:
            trial.pedal("RightMouseButton", False)
        yield from expect("Hold_Idle")
    yield from trial.tap("Q")
    yield from expect("Unequip")
    yield from until(lambda: clip() == "None", 4, "return to seat")
    assert len(set(report["clips"])) == 11
    report["passed"] = True


def tick(_dt):
    try:
        next(task)
        return
    except StopIteration:
        pass
    except Exception:
        report["error"] = traceback.format_exc()
        u.log_error(report["error"])
    output.write_text(json.dumps(report, indent=2), encoding="utf8")
    u.unregister_slate_post_tick_callback(handle)
    if level.is_in_play_in_editor():
        level.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


suite["prepare_map"]()
u.EditorPythonScripting.set_keep_python_script_alive(True)
task = run()
handle = u.register_slate_post_tick_callback(tick)
