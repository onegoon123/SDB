"""Exercise both shoulder controls and the camera sweep around CombatArena cover E."""
import json
from pathlib import Path
import time
import traceback

import unreal as u


G = u.GameplayStatics
LEVEL = u.get_editor_subsystem(u.LevelEditorSubsystem)
EDITOR = u.get_editor_subsystem(u.UnrealEditorSubsystem)
OUT = Path(u.Paths.project_dir()).resolve().parent / ".setup"
REPORT = {"passed": False, "side_cm": {}}


def run():
    while not (world := EDITOR.get_game_world()) or G.get_time_seconds(world) < 1:
        yield
    groups = "ViewDistance AntiAliasing Shadow GlobalIllumination Reflection PostProcess Texture Effects Foliage Shading Landscape"
    REPORT["groups"] = {n: u.SystemLibrary.get_console_variable_int_value("sg." + n + "Quality") for n in groups.split()}
    assert set(REPORT["groups"].values()) == {2}
    pc = G.get_player_controller(world, 0)
    camera = pc.player_camera_manager
    pawn = pc.get_controlled_pawn()
    pawn.set_editor_property("can_be_damaged", False)
    for other in G.get_all_actors_of_class(world, u.Pawn):
        if enemy := other.get_component_by_class(u.SDBEnemyComponent):
            enemy.set_component_tick_enabled(False)
            other.get_controller().stop_movement()

    def wait(seconds):
        end = G.get_time_seconds(world) + seconds
        while G.get_time_seconds(world) < end:
            yield

    def key(name, down):
        u.SDBWeaponEditorLibrary.send_test_key(pc, name, down)

    def tap(name):
        key(name, True)
        yield from wait(.06)
        key(name, False)
        yield from wait(.35)

    def side():
        right = u.MathLibrary.get_right_vector(camera.get_camera_rotation())
        return u.MathLibrary.dot_vector_vector(camera.get_camera_location() - pawn.get_actor_location(), right)

    def check(label, expected):
        REPORT["side_cm"][label] = round(side(), 2)
        assert abs(side() - expected) < 2, label

    def capture(label):
        path = OUT / f"Shoulder-{label}.png"
        u.SystemLibrary.execute_console_command(world, f'HighResShot 1440x810 filename="{path.as_posix()}"', pc)
        yield from wait(.3)

    def center_blocked():
        start = camera.get_camera_location()
        end = start + u.MathLibrary.get_forward_vector(camera.get_camera_rotation()) * 450
        return bool(u.SystemLibrary.line_trace_single(world, start, end, u.TraceTypeQuery.ECC_VISIBILITY,
                                                      False, [pawn], u.DrawDebugTrace.NONE, True))

    pawn.set_actor_location(u.Vector(445, -110, 95), False, True)
    pc.set_control_rotation(u.Rotator())
    yield from tap("One")
    yield from wait(1.2)
    check("default", 40)
    key("RightMouseButton", True)
    yield from wait(.8)
    check("aim_right", 60)
    initial = camera.get_camera_location()
    fov = camera.get_fov_angle()
    assert center_blocked(), "Expected cover E at screen center"
    yield from capture("Right")
    key("MiddleMouseButton", True)
    samples = []
    end = G.get_time_seconds(world) + .55
    while G.get_time_seconds(world) < end:
        samples.append(round(side(), 2))
        yield
    key("MiddleMouseButton", False)
    REPORT["transition"] = samples
    assert any(-55 < s < 55 for s in samples)
    assert all(b <= a + .5 for a, b in zip(samples, samples[1:]))
    check("aim_left", -60)
    delta = camera.get_camera_location() - initial
    assert abs(delta.x) < 1 and abs(delta.z) < 1 and abs(camera.get_fov_angle() - fov) < .1
    assert u.MathLibrary.get_forward_vector(camera.get_camera_rotation()).x > .9999
    assert not center_blocked(), "Left view should clear cover E"
    yield from capture("Left")
    key("RightMouseButton", False)
    yield from wait(1.2)
    check("release_aim", -40)
    pc.set_control_rotation(u.Rotator(yaw=90, pitch=-15))
    yield from wait(.8)
    check("rotated_left", -40)
    yield from tap("Gamepad_RightThumbstick")
    check("rotated_right", 40)
    pc.set_control_rotation(u.Rotator())
    key("Gamepad_LeftTrigger", True)
    yield from wait(.8)
    yield from tap("Gamepad_RightThumbstick")
    check("pad_aim_left", -60)
    # The mirrored boom crosses Y=109 at X=552, inside cover E (X=538..622).
    pawn.set_actor_location(u.Vector(710, 152, 95), False, True)
    yield from wait(.8)
    REPORT["blocked_location"] = camera.get_camera_location().to_tuple()
    assert camera.get_camera_location().y >= 120 and -45 < side() < 0
    pawn.set_actor_location(u.Vector(445, -110, 95), False, True)
    yield from wait(.8)
    check("clear_again", -60)
    yield from tap("MiddleMouseButton")
    check("restored", 60)
    key("Gamepad_LeftTrigger", False)
    yield from wait(1.2)
    yield from tap("MiddleMouseButton")
    check("before_blend", -40)

    # A second view target must stay independent even when UE evaluates the
    # player's camera and the outgoing camera in the same frame.
    u.SystemLibrary.execute_console_command(world, "Summon /Script/Engine.CameraActor", pc)
    external = G.get_actor_of_class(world, u.CameraActor)
    external.set_actor_location_and_rotation(camera.get_camera_location() + u.Vector(0, 240, 0),
                                             u.Rotator(), False, True)
    pc.set_view_target_with_blend(external, .35)
    yield from wait(.5)
    yield from tap("Gamepad_RightThumbstick")
    check("external", 200)
    pc.set_view_target_with_blend(pawn, .5)
    blend = REPORT["return_blend"] = []
    end = G.get_time_seconds(world) + .8
    while G.get_time_seconds(world) < end:
        blend.append(round(side(), 2))
        yield
    assert any(10 < s < 190 for s in blend)
    assert all(b <= a + 1 for a, b in zip(blend, blend[1:]))
    check("after_blend", -40)

    car = next(a for a in G.get_all_actors_of_class(world, u.SDBDrivableVehicle)
               if a.get_actor_label() == "Arena sedan A")
    # The arena attaches a nav volume to this prop. Boarding rejects cars
    # with non-rider attachments, so detach it in this PIE world only.
    keep = u.DetachmentRule.KEEP_WORLD
    for child in car.get_attached_actors():
        if isinstance(child, u.NavModifierVolume):
            child.detach_from_actor(keep, keep, keep)
    door = u.MathLibrary.transform_location(car.get_actor_transform(), car.get_editor_property("driver_door"))
    pawn.set_actor_location(door + u.Vector(0, -35, 115), False, True)
    yield from wait(.8)
    yield from tap("F")
    # Allow the chase camera to finish its automatic pitch return.
    yield from wait(6)
    assert pc.get_view_target() == car
    seated = camera.get_camera_location()
    yield from wait(.4)
    REPORT["vehicle_idle_cm"] = (camera.get_camera_location() - seated).length()
    seated = camera.get_camera_location()
    yield from tap("Gamepad_RightThumbstick")
    REPORT["vehicle_shift_cm"] = (camera.get_camera_location() - seated).length()
    yield from tap("F")
    yield from wait(3)
    assert pc.get_view_target() == pawn
    pc.set_control_rotation(u.Rotator())
    yield from wait(.8)
    check("after_exit", -40)
    assert REPORT["vehicle_shift_cm"] < 2
    REPORT["passed"] = True


def tick(_dt):
    try:
        if time.monotonic() > deadline:
            raise TimeoutError("Shoulder camera test timed out")
        next(scenario)
        return
    except StopIteration:
        pass
    except Exception:
        REPORT["error"] = traceback.format_exc()
        u.log_error(REPORT["error"])
    u.unregister_slate_post_tick_callback(handle)
    (OUT / "ShoulderCameraPIE.json").write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    if LEVEL.is_in_play_in_editor():
        LEVEL.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


assert not LEVEL.is_in_play_in_editor()
assert EDITOR.get_editor_world().get_package().get_name() == "/Game/Maps/L_SDB_CombatArena"
OUT.mkdir(exist_ok=True)
deadline = time.monotonic() + 90
u.EditorPythonScripting.set_keep_python_script_alive(True)
scenario = run()
handle = u.register_slate_post_tick_callback(tick)
LEVEL.editor_request_begin_play()
