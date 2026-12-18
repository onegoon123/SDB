"""Check the projected cover warning at CombatArena wall E on both shoulders."""
import json
from pathlib import Path
import time
import traceback
import unreal as u

G = u.GameplayStatics
LEVEL = u.get_editor_subsystem(u.LevelEditorSubsystem)
EDITOR = u.get_editor_subsystem(u.UnrealEditorSubsystem)
OUT = Path(u.Paths.project_dir()).resolve().parent / ".setup"
REPORT = {"passed": False, "cases": {}}
DEADLINE = time.monotonic() + 100


def run():
    performance = u.get_default_object(u.load_class(None, "/Script/UnrealEd.EditorPerformanceSettings"))
    setting = "bThrottleCPUWhenNotForeground"
    previous = performance.get_editor_property(setting)
    try:
        performance.set_editor_property(setting, False)
        yield from check_arena()
    finally:
        performance.set_editor_property(setting, previous)


def check_arena():
    while not (world := EDITOR.get_game_world()) or G.get_time_seconds(world) < .6:
        yield
    groups = "ViewDistance AntiAliasing Shadow GlobalIllumination Reflection PostProcess Texture Effects Foliage Shading Landscape"
    REPORT["groups"] = {n: u.SystemLibrary.get_console_variable_int_value("sg." + n + "Quality") for n in groups.split()}
    assert set(REPORT["groups"].values()) == {2}
    pc = G.get_player_controller(world, 0)
    pawn = pc.get_controlled_pawn()
    pawn.set_editor_property("can_be_damaged", False)
    weapon = pc.get_component_by_class(u.SDBWeaponComponent)
    assert weapon and weapon.get_owner() == pc and hasattr(weapon, "get_aim_obstruction"), "Reload the built SDBEditor module"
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

    def place(y, x=348):
        assert pawn.set_actor_location(u.Vector(x, y, 94), False, True)
        pc.set_control_rotation(u.Rotator())

    def settle():
        # Let Mover, the pose and attached components catch up after repositioning.
        for _ in range(3):
            yield
        yield from wait(.38)

    def unassisted(aim, record=None):
        gun = next(a for a in G.get_all_actors_of_class(world, u.SDBWeaponActor) if a.get_owner() == pawn)
        muzzle = next(c for c in gun.get_components_by_class(u.SceneComponent) if c.get_name() == "Muzzle")
        start = muzzle.get_world_location()
        if record is not None:
            record.update(start=start.to_tuple(), aim=aim.to_tuple())
        end = aim + (aim - start).normal() * 5
        return u.SDBVehicleDamageComponent.trace_weapon(world, start, end, pawn, gun).to_tuple()[5]

    def sweep(label, positions):
        # Compare both paths in the same pose, without changing the camera or the level.
        rows = REPORT.setdefault("edges", {})[label] = []
        for y in positions:
            place(y)
            yield from settle()
            aim = weapon.get_aim_target_world()
            row = dict(y=y)
            direct = unassisted(aim, row)
            warning = weapon.get_aim_obstruction()
            row.update(hit_y=direct.y, direct=abs(direct.x - 538) < 1, blocked=warning is not None)
            rows.append(row)
            assert aim.x > 700 and (not warning or (direct - warning).length() < .1), (label, y, aim, direct, warning)
        assert rows[0]["blocked"] and not rows[-1]["direct"], rows
        assert any(row["direct"] and not row["blocked"] for row in rows), rows

    def distance_check(label, y):
        # Wall E remains between the character and the far background. Only
        # the distance changes, with the reticle just beyond its side edge.
        rows = REPORT.setdefault("distance", {})[label] = []
        for x in (348, 270, 205, 115, 0):
            place(y, x)
            yield from settle()
            aim = weapon.get_aim_target_world()
            direct = unassisted(aim)
            warning = weapon.get_aim_obstruction()
            rows.append(dict(distance_cm=538-x, aim=aim.to_tuple(), direct=direct.to_tuple(), blocked=warning is not None))
            assert aim.x > 700 and abs(direct.x - 538) < 1, rows
        assert rows[0]["blocked"] and not any(row["blocked"] for row in rows[-2:]), rows
        path = OUT / f"AimCover-{label}-far.png"
        u.SystemLibrary.execute_console_command(world, f'HighResShot 1440x810 filename="{path.as_posix()}"', pc)
        yield from wait(.25)

    def sample(label, blocked, offset=False, photo=True):
        yield from settle()
        yield from wait(.45)
        aim = weapon.get_aim_target_world()
        point = weapon.get_aim_obstruction()
        REPORT["cases"][label] = {"aim": aim.to_tuple(), "direct": unassisted(aim).to_tuple(),
                                  "warning": point.to_tuple() if point else None,
                                  "state": str(weapon.weapon_state), "aiming": weapon.is_aiming()}
        assert (point is not None) == blocked, (label, point)
        if blocked:
            assert abs(point.x - 538) < 1, (label, point)
            assert ((aim - point).length() > 100) == offset, label
            error = (unassisted(aim) - point).length()
            REPORT["cases"][label]["error_cm"] = error
            assert error < .1, (label, error)
        if photo:
            path = OUT / f"AimCover-{label}.png"
            u.SystemLibrary.execute_console_command(world, f'HighResShot 1440x810 filename="{path.as_posix()}"', pc)
            yield from wait(.25)

    place(0)
    weapon.equip_weapon(0)
    while weapon.weapon_state != u.SDBWeaponState.READY:
        yield
    yield from sample("idle", False, photo=False)
    key("RightMouseButton", True)
    yield from sample("center", True)
    place(0, 305)
    yield from sample("beyond_close_range", False, photo=False)
    place(56)
    yield from sample("right", True, True)
    yield from sweep("right", range(56, 169, 8))
    yield from distance_check("right", 56)
    place(185)
    yield from sample("clear", False)
    key("RightMouseButton", False)
    yield from wait(.4)
    key("Gamepad_RightThumbstick", True)
    yield from wait(.08)
    key("Gamepad_RightThumbstick", False)
    place(-40)
    key("Gamepad_LeftTrigger", True)
    yield from sample("left", True, True)
    yield from sweep("left", range(-40, -153, -8))
    yield from distance_check("left", -40)
    place(-40)
    key("Gamepad_LeftTrigger", False)
    yield from sample("released", False, photo=False)
    for index, label in ((1, "rifle"), (2, "shotgun")):
        weapon.equip_weapon(index)
        while weapon.weapon_state != u.SDBWeaponState.READY:
            yield
        key("RightMouseButton", True)
        yield from sample(label, True, True)
        key("RightMouseButton", False)
    assert weapon.shots_fired == 0

    # Confirm real input follows the preview. Only move a pawn in the temporary PIE world.
    target = next(a for a in G.get_all_actors_of_class(world, u.Pawn) if a.get_component_by_class(u.SDBEnemyComponent))
    health = target.get_component_by_class(u.SDBHealthComponent)
    weapon.equip_weapon(0)
    while weapon.weapon_state != u.SDBWeaponState.READY:
        yield
    key("Gamepad_RightThumbstick", True)
    yield from wait(.08)
    key("Gamepad_RightThumbstick", False)
    key("RightMouseButton", True)
    assert target.set_actor_location(u.Vector(1040, 116, 94), False, True)
    for x, blocked in ((348, True), (0, False)):
        place(56, x)
        yield from settle()
        yield from wait(.6)
        aim = weapon.get_aim_target_world()
        direct = unassisted(aim)
        warning = weapon.get_aim_obstruction()
        result = dict(aim=aim.to_tuple(), direct=direct.to_tuple(), blocked=warning is not None)
        REPORT.setdefault("live", {})[538-x] = result
        assert 960 < aim.x < 1050 and abs(direct.x - 538) < 1 and (warning is not None) == blocked, result
        before = health.get_health()
        count = weapon.shots_fired
        key("LeftMouseButton", True)
        yield
        key("LeftMouseButton", False)
        yield from wait(.45)
        result["damage"] = before - health.get_health()
        assert weapon.shots_fired == count + 1 and (result["damage"] == 0) == blocked, result
    key("RightMouseButton", False)
    REPORT["passed"] = True


def tick(_dt):
    try:
        if time.monotonic() > DEADLINE:
            raise TimeoutError("Aim obstruction test timed out")
        next(scenario)
        return
    except StopIteration:
        pass
    except Exception:
        REPORT["error"] = traceback.format_exc()
        u.log_error(REPORT["error"])
    u.unregister_slate_post_tick_callback(handle)
    scenario.close()
    (OUT / "AimObstructionPIE.json").write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    if LEVEL.is_in_play_in_editor():
        LEVEL.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


assert not LEVEL.is_in_play_in_editor()
assert EDITOR.get_editor_world().get_name() == "L_SDB_CombatArena"
u.EditorPythonScripting.set_keep_python_script_alive(True)
scenario = run()
handle = u.register_slate_post_tick_callback(tick)
LEVEL.editor_request_begin_play()
