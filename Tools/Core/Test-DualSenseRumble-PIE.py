"""Verify completed USB rumble writes on a connected DualSense in combat PIE."""

import json
from pathlib import Path
import re
import time
import traceback

import unreal as u


ROOT = Path(u.Paths.project_dir()).resolve().parent
OUTPUT = ROOT / ".setup"
MAP = "/Game/Maps/L_SDB_CombatArena"
LEVEL = u.get_editor_subsystem(u.LevelEditorSubsystem)
EDITOR = u.get_editor_subsystem(u.UnrealEditorSubsystem)
DEVICES = u.get_engine_subsystem(u.InputDeviceSubsystem)
TEST = u.SDBWeaponEditorLibrary
REPORT = {"passed": False}
MATCH = re.compile(rb"USB rumble sent left=(\d+) right=(\d+) bytes=(\d+)")
log_override = re.search(r'-abslog=(?:"([^"]+)"|(\S+))', u.SystemLibrary.get_command_line(), re.IGNORECASE)
LOG = Path(next(part for part in log_override.groups() if part)) if log_override else Path(u.Paths.project_log_dir()) / "SDB.log"


def until(condition, failure, timeout=8):
    end = time.monotonic() + timeout
    while not condition():
        if time.monotonic() >= end:
            raise AssertionError(failure)
        yield


def reports_since(offset):
    with LOG.open("rb") as stream:
        stream.seek(offset)
        return [tuple(int(value) for value in match) for match in MATCH.findall(stream.read())]


def dual_sense_id():
    _, connected = u.InputDeviceLibrary.get_all_connected_input_devices()
    for device in connected:
        hardware = DEVICES.get_input_device_hardware_identifier(device)
        if str(hardware.get_editor_property("hardware_device_identifier")) == "DualSense":
            return device


def verify_pulse(offset, accept, label):
    yield from until(lambda: any(accept(left, right) for left, right, _ in reports_since(offset)),
                     f"No completed USB output for {label}")
    yield from until(lambda: reports_since(offset)[-1][:2] == (0, 0), f"USB rumble did not stop after {label}")
    sequence = reports_since(offset)
    assert all(size >= 48 for _, _, size in sequence)
    REPORT[label] = sequence


def run():
    yield from until(lambda: EDITOR.get_game_world() is not None, "PIE did not start", 25)
    world = EDITOR.get_game_world()
    u.SystemLibrary.execute_console_command(world, "Log LogSDBDualSense Verbose")
    pc = u.GameplayStatics.get_player_controller(world, 0)
    player = pc.get_controlled_pawn()
    for pawn in u.GameplayStatics.get_all_actors_of_class(world, u.Pawn):
        if enemy := pawn.get_component_by_class(u.SDBEnemyComponent):
            enemy.set_component_tick_enabled(False)
            pawn.get_controller().stop_movement()

    yield from until(lambda: dual_sense_id() is not None, "No DualSense registered by GameInput")
    device = dual_sense_id()
    weapon = pc.get_component_by_class(u.SDBWeaponComponent)
    weapon.equip_weapon(0)
    yield from until(lambda: weapon.weapon_state == u.SDBWeaponState.READY, "Pistol did not equip")
    ammo = weapon.get_ammo()

    offset = LOG.stat().st_size
    TEST.send_test_key_to_device(pc, device, "Gamepad_RightTrigger", True)
    yield
    TEST.send_test_key_to_device(pc, device, "Gamepad_RightTrigger", False)
    yield from until(lambda: weapon.get_ammo() == ammo - 1, "Pistol did not fire through the gamepad binding")
    yield from verify_pulse(offset, lambda left, right: left == 0 and right > 0, "shot")

    offset = LOG.stat().st_size
    health = player.get_component_by_class(u.SDBHealthComponent)
    before = health.get_health()
    u.GameplayStatics.apply_damage(player, 16, None, None, None)
    assert health.get_health() < before, "Player did not take damage"
    yield from verify_pulse(offset, lambda left, right: left > 0 and right > 0, "damage")
    REPORT["passed"] = True


def tick(_delta):
    try:
        next(scenario)
        return
    except StopIteration:
        u.log("SDB_DUALSENSE_RUMBLE_PIE_PASSED")
    except Exception:
        REPORT["error"] = traceback.format_exc()
        u.log_error(REPORT["error"])
    u.unregister_slate_post_tick_callback(handle)
    OUTPUT.mkdir(exist_ok=True)
    (OUTPUT / "DualSenseRumblePIE.json").write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    if LEVEL.is_in_play_in_editor():
        LEVEL.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


if LEVEL.is_in_play_in_editor():
    raise RuntimeError("Stop PIE before running the USB rumble check")
world = EDITOR.get_editor_world()
if not world or world.get_path_name().split(".", 1)[0] != MAP:
    if u.EditorLoadingAndSavingUtils.get_dirty_map_packages() or not LEVEL.load_level(MAP):
        raise RuntimeError(f"Could not open {MAP}")
u.EditorPythonScripting.set_keep_python_script_alive(True)
scenario = run()
handle = u.register_slate_post_tick_callback(tick)
LEVEL.editor_request_begin_play()
