"""Verify shared rifle/shotgun layers and rendered reverse-equip holstering."""
import json
import time
import traceback
from pathlib import Path
import unreal

ROOT = Path(unreal.Paths.project_dir()).resolve().parent
LEVEL = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
EDITOR = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
REPORT = {"passed": False, "checks": [], "reverse_samples": [], "draw_returns": [], "holster_returns": [], "images": []}
START = time.monotonic()
unreal.EditorPythonScripting.set_keep_python_script_alive(True)


def check(ok, message):
    if not ok:
        raise AssertionError(message)
    REPORT["checks"].append(message)
    unreal.log("SDB_LONG_GUN_TEST: " + message)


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
    pc.set_control_rotation(unreal.Rotator(pitch=0, yaw=90, roll=0))
    definitions = combat.get_editor_property("weapon_definitions")
    for field in ("idle_animation", "moving_animation", "aim_animation", "equip_animation", "fire_animation", "reload_animation", "relaxed_carry"):
        check(definitions[1].get_editor_property(field) == definitions[2].get_editor_property(field), "Shotgun shares rifle " + field)
    def key(name, down=True):
        unreal.SDBWeaponEditorLibrary.send_test_key(pc, name, down)
    def tap(name):
        key(name)
        yield
        key(name, False)
        yield
    def gun():
        actors = unreal.GameplayStatics.get_all_actors_of_class(world, unreal.SDBWeaponActor)
        return actors[0] if actors else None
    def ready(index):
        deadline = now()+6
        while combat.get_editor_property("weapon_state") != unreal.SDBWeaponState.READY or combat.get_editor_property("selected_index") != index:
            if now() > deadline:
                raise TimeoutError("Long gun did not finish equipping")
            yield
        yield from wait(.35)
    def hands():
        return {hand: unreal.MathLibrary.make_relative_transform(mesh.get_socket_transform(hand, unreal.RelativeTransformSpace.RTS_COMPONENT),
            mesh.get_socket_transform("spine_03", unreal.RelativeTransformSpace.RTS_COMPONENT)).translation for hand in ("hand_r", "hand_l")}
    def capture(label):
        path = str(ROOT / ".setup/LongGunBlendCaptures" / (label+".png"))
        if unreal.SDBWeaponEditorLibrary.capture_weapon_test_pose(pc, path):
            REPORT["images"].append(path)

    for index, name in ((1, "Rifle"), (2, "Shotgun")):
        combat.equip_weapon(index)
        clip = combat.get_definition().get_editor_property("equip_animation")
        while combat.get_editor_property("weapon_state") == unreal.SDBWeaponState.EQUIPPING and combat.get_action_playback_time() < clip.get_play_length()*.67:
            yield
        options = unreal.AnimPoseEvaluationOptions()
        options.set_editor_property("evaluation_type", unreal.AnimDataEvalType.COMPRESSED)
        options.set_editor_property("optional_skeletal_mesh", mesh.get_skeletal_mesh_asset())
        reference = unreal.AnimPoseExtensions.get_anim_pose_at_time(clip, combat.get_action_playback_time(), options)
        expected_hand = unreal.MathLibrary.make_relative_transform(
            unreal.AnimPoseExtensions.get_bone_pose(reference, "hand_r", unreal.AnimPoseSpaces.WORLD),
            unreal.AnimPoseExtensions.get_bone_pose(reference, "spine_03", unreal.AnimPoseSpaces.WORLD))
        draw_difference = (hands()["hand_r"]-expected_hand.translation).length()
        REPORT["draw_returns"].append({"weapon": name, "playback": combat.get_action_playback_time(), "clip_seconds": clip.get_play_length(), "difference_from_equip_cm": draw_difference})
        check(combat.get_editor_property("weapon_state") == unreal.SDBWeaponState.EQUIPPING and draw_difference > .2,
              name + " rendered arms begin blending to carry before the final third of equip")
        yield from ready(index)
        check(overlay.is_arms_only_carry() and overlay.get_locomotion_torso_error() < .001, name + " standing carry preserves the GASP torso")
        key("W")
        yield from wait(.25)
        check(overlay.is_arms_only_carry() and overlay.get_locomotion_torso_error() < .001, name + " moving carry uses the same rifle arms layer")
        key("RightMouseButton")
        yield from wait(.45)
        old_gun = gun()
        ammo = combat.get_ammo()
        shots = combat.get_editor_property("shots_fired")
        before_location = pawn.get_actor_location()
        clip = combat.get_definition().get_editor_property("equip_animation")
        yield from tap("Q")
        check(combat.get_editor_property("weapon_state") == unreal.SDBWeaponState.HOLSTERING, name + " enters animated reverse holstering")
        check(gun() == old_gun and not old_gun.get_editor_property("hidden"), name + " keeps the outgoing gun attached")
        playback = combat.get_action_playback_time()
        yield from tap("LeftMouseButton")
        yield from tap("R")
        yield from wait(.05)
        check(combat.get_action_playback_time() < playback-.025, name + " reverses immediately during entry")
        check(combat.get_editor_property("shots_fired") == shots and combat.get_editor_property("weapon_state") == unreal.SDBWeaponState.HOLSTERING,
              name + " blocks fire and reload during holstering")
        hidden_seen = False
        errors = []
        deadline = now()+4
        while combat.get_editor_property("weapon_state") == unreal.SDBWeaponState.HOLSTERING:
            yield
            if combat.get_editor_property("weapon_state") != unreal.SDBWeaponState.HOLSTERING:
                break
            hidden_seen |= old_gun.get_editor_property("hidden")
            elapsed = combat.get_action_time()
            if combat.get_action_blend_in_time()+.025 < elapsed < clip.get_play_length()*.65:
                options = unreal.AnimPoseEvaluationOptions()
                options.set_editor_property("evaluation_type", unreal.AnimDataEvalType.COMPRESSED)
                options.set_editor_property("optional_skeletal_mesh", mesh.get_skeletal_mesh_asset())
                pose = unreal.AnimPoseExtensions.get_anim_pose_at_time(clip, combat.get_action_playback_time(), options)
                for hand in ("hand_r", "hand_l"):
                    expected = unreal.MathLibrary.make_relative_transform(
                        unreal.AnimPoseExtensions.get_bone_pose(pose, hand, unreal.AnimPoseSpaces.WORLD),
                        unreal.AnimPoseExtensions.get_bone_pose(pose, "spine_03", unreal.AnimPoseSpaces.WORLD))
                    actual = unreal.MathLibrary.make_relative_transform(mesh.get_socket_transform(hand, unreal.RelativeTransformSpace.RTS_COMPONENT),
                        mesh.get_socket_transform("spine_03", unreal.RelativeTransformSpace.RTS_COMPONENT))
                    error = (actual.translation-expected.translation).length()
                    errors.append(error)
                    REPORT["reverse_samples"].append({"weapon": name, "hand": hand, "elapsed": elapsed, "error_cm": error})
            if now() > deadline:
                raise TimeoutError("Long gun did not finish holstering")
        key("W", False)
        key("RightMouseButton", False)
        check(len(errors) > 2 and max(errors) < 1., name + " rendered hands follow the equip clip backward")
        check(hidden_seen and gun() is None, name + " hides then removes the model at the authored reverse attachment point")
        check(combat.get_editor_property("weapon_state") == unreal.SDBWeaponState.HOLSTERED and combat.get_ammo() == ammo,
              name + " completes holstering without losing ammunition")
        check((pawn.get_actor_location()-before_location).length() > 20., name + " keeps GASP movement during ADS holstering")

        combat.equip_weapon(index)
        while combat.get_action_playback_time() < clip.get_play_length()*.55:
            yield
        yield from tap("Q")
        check(combat.get_editor_property("weapon_state") == unreal.SDBWeaponState.HOLSTERING and combat.get_action_playback_time() < clip.get_play_length()*.8,
              name + " cancels an attached draw by reversing from its current frame")
        yield from wait(clip.get_play_length()+.2)
        check(combat.get_editor_property("weapon_state") == unreal.SDBWeaponState.HOLSTERED and gun() is None,
              name + " interrupted draw leaves no weapon model")

        combat.equip_weapon(index)
        yield from ready(index)
        if index == 1:
            capture("Rifle-Carry")
        yield from tap("Q")
        last_hands = hands()
        captured = set()
        while combat.get_editor_property("weapon_state") == unreal.SDBWeaponState.HOLSTERING:
            last_hands = hands()
            if index == 1:
                elapsed = combat.get_action_time()
                for label, at in (("Rifle-Holster-Entry", .06), ("Rifle-Holster-Middle", clip.get_play_length()*.5)):
                    if label not in captured and elapsed >= at:
                        capture(label)
                        captured.add(label)
            yield
        end = now()+.3
        post_holster_hands = []
        while now() < end:
            post_holster_hands.append(hands())
            yield
        # Use the settled GASP pose from this same stationary return. A pose
        # captured before equipping may still contain the preceding movement
        # stop, so comparing against it confuses locomotion changes with a rebound.
        neutral = hands()
        last_error = max((last_hands[hand]-neutral[hand]).length() for hand in neutral)
        after_error = max(max((sample[hand]-neutral[hand]).length() for hand in neutral) for sample in post_holster_hands)
        if index == 1:
            capture("Rifle-Holstered")
        REPORT["holster_returns"].append({"weapon": name, "last_frame_neutral_error_cm": last_error, "post_holster_neutral_error_cm": after_error})
        check(last_error < 15., name + " finishes reverse holstering at GASP instead of raised rifle carry")
        check(after_error < 15., name + " does not raise the arms again after holstering")

    combat.equip_weapon(1)
    yield from ready(1)
    combat.equip_weapon(2)
    yield
    check(combat.get_editor_property("weapon_state") == unreal.SDBWeaponState.HOLSTERING and combat.get_editor_property("selected_index") == 1,
          "Rifle to shotgun switching holsters the rifle before changing its definition")
    combat.equip_weapon(0)
    combat.equip_weapon(2)
    yield from ready(2)
    check(combat.get_editor_property("pending_weapon_index") == -1 and gun() is not None,
          "Long-gun holstering queues the latest selected destination")
    outgoing_shotgun = gun()
    combat.equip_weapon(1)
    yield
    check(combat.get_editor_property("weapon_state") == unreal.SDBWeaponState.HOLSTERING and
          combat.get_editor_property("selected_index") == 2 and gun() == outgoing_shotgun,
          "Shotgun to rifle switching keeps the shotgun until its reverse holster completes")
    yield from ready(1)
    check(combat.get_editor_property("selected_index") == 1 and gun() != outgoing_shotgun,
          "Shotgun to rifle switching completes with one newly drawn rifle")
    REPORT["passed"] = True


def tick(delta):
    try:
        if time.monotonic()-START > 150:
            raise TimeoutError("Long gun motion test timed out")
        next(TEST)
        return
    except StopIteration:
        unreal.log("SDB_LONG_GUN_PIE_PASSED")
    except Exception:
        REPORT["error"] = traceback.format_exc()
        unreal.log_error(REPORT["error"])
    if EDITOR.get_game_world():
        pc = unreal.GameplayStatics.get_player_controller(EDITOR.get_game_world(), 0)
        for name in ("W", "RightMouseButton", "LeftMouseButton", "R", "Q"):
            unreal.SDBWeaponEditorLibrary.send_test_key(pc, name, False)
    unreal.unregister_slate_post_tick_callback(HANDLE)
    output = Path(globals().get("REPORT_PATH_OVERRIDE", ROOT / ".setup/LongGunPIE.json"))
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    LEVEL.editor_request_end_play()


if LEVEL.is_in_play_in_editor():
    raise RuntimeError("Stop PIE before long gun validation")
if not globals().get("REUSE_CURRENT_LEVEL", False):
    LEVEL.load_level("/Game/Maps/L_SDB_Integration")
TEST = run()
HANDLE = unreal.register_slate_post_tick_callback(tick)
LEVEL.editor_request_begin_play()
