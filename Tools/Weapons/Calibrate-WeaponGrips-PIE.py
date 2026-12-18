"""Calibrate project-owned prototype grips against evaluated GASP/Lyra poses.

Run once in the interactive Editor, with PIE stopped. Saves only the three
prototype definitions and Tools/Weapons/WeaponGripOffsets.json, then stops PIE.
Real weapon meshes require their own socket tuning.
"""
import json
import traceback
from pathlib import Path
import unreal

ROOT = Path(unreal.Paths.project_dir()).resolve().parent
LEVEL = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
EDITOR = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
OFFSETS = {}


def calibrate():
    while not EDITOR.get_game_world():
        yield
    world = EDITOR.get_game_world()

    def wait(seconds):
        until = unreal.GameplayStatics.get_time_seconds(world) + seconds
        while unreal.GameplayStatics.get_time_seconds(world) < until:
            yield

    yield from wait(3)
    pc = unreal.GameplayStatics.get_player_controller(world, 0)
    pawn = pc.get_controlled_pawn()
    combat = pc.get_editor_property("weapons")
    mesh = next(m for m in pawn.get_components_by_class(unreal.SkeletalMeshComponent) if m.get_name().startswith("SkeletalMesh"))
    for index, name in enumerate(("Pistol", "Rifle", "Shotgun")):
        combat.equip_weapon(index)
        yield from wait(3)
        definition = combat.get_definition()
        if definition.get_editor_property("weapon_mesh"):
            raise RuntimeError("Prototype calibration must not overwrite real weapon grips")
        hand = mesh.get_socket_transform("hand_r", unreal.RelativeTransformSpace.RTS_WORLD)
        desired = unreal.Transform(
            location=hand.translation + pawn.get_actor_forward_vector() * 8 + unreal.Vector(0, 0, -2),
            rotation=pawn.get_actor_rotation())
        grip = unreal.MathLibrary.make_relative_transform(desired, hand)
        definition.set_editor_property("grip_transform", grip)
        # Reattach through normal equipment flow to use the saved offset.
        combat.holster_weapon()
        combat.equip_weapon(index)
        yield from wait(3)
        weapon = unreal.GameplayStatics.get_all_actors_of_class(world, unreal.SDBWeaponActor)[0]
        alignment = weapon.get_actor_forward_vector().dot(pawn.get_actor_forward_vector())
        if alignment < .85:
            raise RuntimeError(f"Prototype barrel still misaligned: {name}: {alignment}")
        q = grip.rotation
        t = grip.translation
        OFFSETS[name] = {"translation": [t.x, t.y, t.z], "quaternion": [q.x, q.y, q.z, q.w], "forward_alignment": alignment}
    LEVEL.editor_request_end_play()
    while LEVEL.is_in_play_in_editor():
        yield
    yield
    for name in OFFSETS:
        definition = unreal.load_asset(f"/Game/Weapons/{name}/DA_{name}")
        if not unreal.EditorAssetLibrary.save_loaded_asset(definition, False):
            raise RuntimeError("Could not save prototype grip")
    (ROOT / "Tools" / "Weapons" / "WeaponGripOffsets.json").write_text(json.dumps(OFFSETS, indent=2), encoding="utf-8")
    unreal.log("SDB_WEAPON_GRIPS_CALIBRATED")


def tick(delta):
    try:
        next(TEST)
        return
    except StopIteration:
        pass
    except Exception:
        unreal.log_error(traceback.format_exc())
    unreal.unregister_slate_post_tick_callback(HANDLE)


if LEVEL.is_in_play_in_editor():
    raise RuntimeError("Stop PIE before calibrating")
TEST = calibrate()
HANDLE = unreal.register_slate_post_tick_callback(tick)
LEVEL.editor_request_begin_play()
