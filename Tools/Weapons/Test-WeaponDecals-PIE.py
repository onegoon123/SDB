"""Fire the pistol at the sedan and verify its mark survives time and mesh swaps."""
import json
import runpy
import traceback
from pathlib import Path

import unreal as u


SUPPORT = runpy.run_path(str(Path(__file__).resolve().parents[1] / "Vehicles" / "Test-SedanDamage-PIE.py"))
Trial, until, LEVEL = (SUPPORT[key] for key in ("Trial", "until", "LEVEL"))
OUTPUT = SUPPORT["OUTPUT"].with_name("WeaponDecalsPIE.json")
V = u.Vector
REPORT = {"passed": False, "checks": []}


def check(condition, description):
    if not condition:
        raise AssertionError(description)
    REPORT["checks"].append(description)
    u.log(f"SDB_WEAPON_DECAL_TEST: {description}")


def decals(car):
    return car.get_components_by_class(u.DecalComponent)


def mark_is_on_surface(mark, panel):
    start = mark.get_world_location()
    axis = mark.get_forward_vector() * 4
    previous = panel.get_collision_enabled()
    panel.set_collision_enabled(u.CollisionEnabled.QUERY_ONLY)
    try:
        return panel.line_trace_component(start - axis, start + axis, True, False, False) is not None
    finally:
        panel.set_collision_enabled(previous)


def run():
    trial = Trial()
    yield from trial.start()
    trial.move_pawn(trial.player, V(630, -60, 105))
    target = trial.at(V(215, 0, 70))
    panel = trial.parts["DamageFrontBody"]
    intact = panel.get_editor_property("static_mesh")
    weapons = trial.pc.get_editor_property("weapons")
    yield from trial.wait(.5)
    yield from trial.tap("One")
    yield from until(lambda: weapons.get_editor_property("weapon_state") == u.SDBWeaponState.READY, 10,
                     "Pistol did not equip")
    trial.pedal("RightMouseButton", True)
    try:
        finish = trial.now() + .6
        while trial.now() < finish:
            camera = trial.pc.player_camera_manager.get_camera_location()
            trial.pc.set_control_rotation(u.MathLibrary.find_look_at_rotation(camera, target))
            yield
        yield from trial.tap("LeftMouseButton")
        yield from until(lambda: decals(trial.car), 6, "Pistol did not create a sedan decal")
    finally:
        trial.pedal("RightMouseButton", False)

    mark, = decals(trial.car)
    attachment = mark.get_attach_parent()
    check(attachment == panel, f"The pistol decal attaches to the rendered front panel (hit {attachment.get_name()})")
    check(panel.get_editor_property("static_mesh") == intact and mark_is_on_surface(mark, panel),
          "The first mark lies on the intact panel surface")

    yield from trial.camera(V(420, -220, 145), V(200, 0, 70))
    u.GameplayStatics.set_global_time_dilation(trial.world, 4.0)
    try:
        yield from trial.wait(25)
    finally:
        u.GameplayStatics.set_global_time_dilation(trial.world, 1.0)
    check(mark in decals(trial.car), "A watched mark remains past the former 20-second deadline")

    visual = next(v for v in trial.damage.get_editor_property("visuals")
                  if str(v.get_editor_property("mesh_component")) == panel.get_name())
    trial.shoot_damage(160, V(215, 0, 70))
    check(panel.get_editor_property("static_mesh") == intact and mark in decals(trial.car),
          "Engine gunfire retains the intact panel and its decal")
    trial.wall(0, V(262, 0, 105), V(.25, 5, 2.4))
    trial.crash(32)
    damaged = [visual.get_editor_property(stage) for stage in ("dented_mesh", "crushed_mesh")]
    yield from until(lambda: panel.get_editor_property("static_mesh") in damaged, 6,
                     "The frontal collision did not deform the sedan")
    check(mark in decals(trial.car) and mark.get_attach_parent() == panel and mark_is_on_surface(mark, panel),
          "The original decal stays on the panel after collision deformation")
    REPORT["passed"] = True


def tick(_delta):
    try:
        next(test)
        return
    except StopIteration:
        u.log("SDB_WEAPON_DECALS_PIE_PASSED")
    except Exception:
        REPORT["error"] = traceback.format_exc()
        u.log_error(REPORT["error"])
    u.unregister_slate_post_tick_callback(handle)
    OUTPUT.write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    LEVEL.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


if __name__ == "__main__":
    if globals().get("REUSE_CURRENT_LEVEL", False):
        if LEVEL.is_in_play_in_editor():
            raise RuntimeError("Stop PIE before running the decal test")
    else:
        SUPPORT["prepare_map"]()
    u.EditorPythonScripting.set_keep_python_script_alive(True)
    test = run()
    handle = u.register_slate_post_tick_callback(tick)
