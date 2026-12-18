"""Verify responsive upper-body equip blending and reverse-equip holstering."""
import json
import math
import time
import traceback
from pathlib import Path
import unreal

ROOT = Path(unreal.Paths.project_dir()).resolve().parent
LEVEL = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
EDITOR = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
REPORT = {"passed": False, "checks": [], "reverse_samples": []}
START = time.monotonic()
unreal.EditorPythonScripting.set_keep_python_script_alive(True)


def check(ok, message):
    if not ok:
        raise AssertionError(message)
    REPORT["checks"].append(message)
    unreal.log("SDB_PISTOL_HOLSTER_TEST: " + message)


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
    def ready(check_return=False):
        deadline = now()+5
        while combat.get_editor_property("weapon_state") != unreal.SDBWeaponState.READY:
            if now() > deadline:
                raise TimeoutError("Weapon did not finish drawing")
            yield
        ready_time = now()
        if check_return:
            yield from wait(.12)
            check(mesh.get_post_process_instance().get_upper_body_weight() > .99,
                  "Pistol draw retains its upper-body layer during the longer return to GASP")
            yield from wait(.50)
            check(mesh.get_post_process_instance().get_upper_body_weight() < .01,
                  "Pistol draw return finishes at the live GASP upper body")
        else:
            yield from wait(.35)
        return ready_time

    check(abs(combat.get_editor_property("pistol_equip_blend_in_seconds")-.20) < .001, "Pistol upper-body entry uses a responsive 0.20-second blend")
    REPORT["initial_state"] = str(combat.get_editor_property("weapon_state"))
    # Sample the short entry at quarter speed so startup/render stalls cannot
    # skip the entire visibility window. Timing assertions use game seconds.
    unreal.GameplayStatics.set_global_time_dilation(world, .25)
    start = now()
    yield from tap("One")
    shots = combat.get_editor_property("shots_fired")
    yield from tap("LeftMouseButton")
    yield from wait(.05)
    REPORT["entry_debug"] = {"state": str(combat.get_editor_property("weapon_state")),
        "playback": combat.get_action_playback_time(), "hidden": gun().get_editor_property("hidden") if gun() else None,
        "clip_seconds": combat.get_definition().get_editor_property("equip_animation").get_play_length()}
    check(combat.get_editor_property("weapon_state") == unreal.SDBWeaponState.EQUIPPING, "Equip entry stays in drawing state")
    check(combat.get_action_playback_time() > .04 and gun().get_editor_property("hidden"), "Draw playback advances immediately while the gun stays hidden before attachment")
    check(combat.get_editor_property("shots_fired") == shots, "Fire is blocked during the draw")
    overlay = mesh.get_post_process_instance()
    entry_end = min(combat.get_action_blend_in_time(), combat.get_definition().get_editor_property("equip_animation").get_play_length()*.4)
    while combat.get_action_playback_time() < entry_end+.02:
        yield
    entry_weight = overlay.get_upper_body_weight()
    check(entry_weight > .99, "The live GASP upper body reaches the equip pose within the entry window")
    early_clip = combat.get_definition().get_editor_property("equip_animation")
    while combat.get_action_playback_time() < early_clip.get_play_length()-.05:
        yield
    early_options = unreal.AnimPoseEvaluationOptions()
    early_options.set_editor_property("evaluation_type", unreal.AnimDataEvalType.COMPRESSED)
    early_options.set_editor_property("optional_skeletal_mesh", mesh.get_skeletal_mesh_asset())
    early_reference = unreal.AnimPoseExtensions.get_anim_pose_at_time(early_clip, combat.get_action_playback_time(), early_options)
    early_hand = unreal.AnimPoseExtensions.get_bone_pose(early_reference, "hand_r", unreal.AnimPoseSpaces.WORLD)
    early_spine = unreal.AnimPoseExtensions.get_bone_pose(early_reference, "spine_03", unreal.AnimPoseSpaces.WORLD)
    early_expected = unreal.MathLibrary.make_relative_transform(early_hand, early_spine)
    early_actual = unreal.MathLibrary.make_relative_transform(mesh.get_socket_transform("hand_r", unreal.RelativeTransformSpace.RTS_COMPONENT),
        mesh.get_socket_transform("spine_03", unreal.RelativeTransformSpace.RTS_COMPONENT))
    REPORT["early_return"] = {"playback": combat.get_action_playback_time(), "clip_seconds": early_clip.get_play_length(),
        "difference_from_unblended_equip_cm": (early_actual.translation-early_expected.translation).length()}
    check(combat.get_editor_property("weapon_state") == unreal.SDBWeaponState.EQUIPPING and
          REPORT["early_return"]["difference_from_unblended_equip_cm"] > .2,
          "Rendered pistol arms begin returning to GASP before the equip clip finishes")
    ready_at = yield from ready(check_return=True)
    unreal.GameplayStatics.set_global_time_dilation(world, 1.)
    clip = combat.get_definition().get_editor_property("equip_animation")
    REPORT["equip_timing"] = {"clip_seconds": clip.get_play_length(), "ready_seconds": ready_at-start, "entry_sample_weight": entry_weight}
    check(clip.get_play_length()-.03 <= ready_at-start <= clip.get_play_length()+.08, "Drawing completes in the clip duration without an extra entry delay")

    def holster(label, aiming=False, moving=False):
        if aiming:
            key("RightMouseButton")
            yield from wait(.4)
        if moving:
            key("W")
            yield from wait(.25)
        before_location = pawn.get_actor_location()
        old_gun = gun()
        ammo = combat.get_ammo()
        shots_before = combat.get_editor_property("shots_fired")
        yield from tap("Q")
        check(combat.get_editor_property("weapon_state") == unreal.SDBWeaponState.HOLSTERING, label + " starts animated holstering")
        check(gun() == old_gun and not old_gun.get_editor_property("hidden"), label + " retains the outgoing gun in the hand")
        start_time = now()
        previous_playback = combat.get_action_playback_time()
        yield from tap("LeftMouseButton")
        yield from tap("R")
        check(combat.get_editor_property("weapon_state") == unreal.SDBWeaponState.HOLSTERING and combat.get_editor_property("shots_fired") == shots_before, label + " blocks firing and reloading")
        yield from wait(.06)
        check(previous_playback-combat.get_action_playback_time() > .03, label + " reverses immediately during holster entry without a held final frame")
        hidden_seen = False
        errors = []
        decreasing = False
        while combat.get_editor_property("weapon_state") == unreal.SDBWeaponState.HOLSTERING:
            yield
            if combat.get_editor_property("weapon_state") != unreal.SDBWeaponState.HOLSTERING:
                break
            elapsed = combat.get_action_time()
            playback = combat.get_action_playback_time()
            check_time = elapsed > combat.get_action_blend_in_time()+.025 and elapsed < clip.get_play_length()*.55
            if playback < previous_playback-.0001:
                decreasing = True
            previous_playback = playback
            hidden_seen |= old_gun.get_editor_property("hidden")
            if check_time:
                options = unreal.AnimPoseEvaluationOptions()
                options.set_editor_property("evaluation_type", unreal.AnimDataEvalType.COMPRESSED)
                options.set_editor_property("optional_skeletal_mesh", mesh.get_skeletal_mesh_asset())
                reference = unreal.AnimPoseExtensions.get_anim_pose_at_time(clip, playback, options)
                reference_hand = unreal.AnimPoseExtensions.get_bone_pose(reference, "hand_r", unreal.AnimPoseSpaces.WORLD)
                reference_spine = unreal.AnimPoseExtensions.get_bone_pose(reference, "spine_03", unreal.AnimPoseSpaces.WORLD)
                expected = unreal.MathLibrary.make_relative_transform(reference_hand, reference_spine)
                actual = unreal.MathLibrary.make_relative_transform(
                    mesh.get_socket_transform("hand_r", unreal.RelativeTransformSpace.RTS_COMPONENT),
                    mesh.get_socket_transform("spine_03", unreal.RelativeTransformSpace.RTS_COMPONENT))
                error = (actual.translation-expected.translation).length()
                errors.append(error)
                REPORT["reverse_samples"].append({"label": label, "elapsed": elapsed, "playback": playback, "rendered_position_error_cm": error})
            if now()-start_time > 4:
                raise TimeoutError("Holster did not complete")
        key("RightMouseButton", False)
        key("W", False)
        check(decreasing, label + " evaluates the equip sequence backward")
        check(len(errors) > 1 and max(errors) < 1, label + " rendered hand follows reverse equip frames")
        check(hidden_seen, label + " hides the model at the inverse hand-attachment point")
        check(combat.get_editor_property("weapon_state") == unreal.SDBWeaponState.HOLSTERED and gun() is None, label + " removes the model only after holstering completes")
        check(combat.get_ammo() == ammo, label + " preserves ammunition")
        if moving:
            check((pawn.get_actor_location()-before_location).length() > 20, label + " preserves GASP locomotion")
        yield from wait(.35)

    yield from holster("Neutral pistol holster")
    yield from tap("One")
    yield from ready()
    yield from holster("ADS moving pistol holster", aiming=True, moving=True)

    yield from tap("One")
    yield from wait(.1)
    yield from tap("Q")
    check(combat.get_editor_property("weapon_state") == unreal.SDBWeaponState.HOLSTERED and gun() is None, "Cancelling before attachment cleans up the hidden draw model")
    yield from tap("One")
    while combat.get_action_time() < clip.get_play_length()*.5:
        yield
    partial_time = combat.get_action_playback_time()
    yield from tap("Q")
    check(combat.get_editor_property("weapon_state") == unreal.SDBWeaponState.HOLSTERING and combat.get_action_playback_time() < clip.get_play_length()-.03, "Cancelling an attached draw reverses from its current clip time")
    yield from wait(1.2)
    check(combat.get_editor_property("weapon_state") == unreal.SDBWeaponState.HOLSTERED and gun() is None, "Interrupted draw finishes without a leftover gun")

    yield from tap("One")
    yield from ready()
    yield from tap("Q")
    yield from tap("Two")
    yield from tap("Three")
    check(combat.get_editor_property("selected_index") == 0 and combat.get_editor_property("pending_weapon_index") == 2, "Selection while holstering retains the pistol and queues the latest destination")
    yield from ready()
    check(combat.get_editor_property("selected_index") == 2, "Queued switching draws the latest weapon after reverse holstering")
    yield from tap("One")
    yield from ready()
    yield from tap("Q")
    yield from tap("Q")
    check(combat.get_editor_property("pending_weapon_index") == 0, "A second toggle queues drawing again after the current holster")
    yield from ready()
    check(combat.get_editor_property("selected_index") == 0 and gun() is not None, "Rapid toggle returns to one equipped pistol")
    yield from tap("Q")
    pc.un_possess()
    yield from wait(.1)
    check(combat.get_editor_property("weapon_state") == unreal.SDBWeaponState.HOLSTERED and gun() is None, "Unpossessing during holster forces immediate weapon cleanup")
    REPORT["passed"] = True


def tick(delta):
    try:
        if time.monotonic()-START > 120:
            raise TimeoutError("Pistol holster test timed out")
        next(TEST)
        return
    except StopIteration:
        unreal.log("SDB_PISTOL_HOLSTER_PIE_PASSED")
    except Exception:
        REPORT["error"] = traceback.format_exc()
        unreal.log_error(REPORT["error"])
    if EDITOR.get_game_world():
        unreal.GameplayStatics.set_global_time_dilation(EDITOR.get_game_world(), 1.)
        pc = unreal.GameplayStatics.get_player_controller(EDITOR.get_game_world(), 0)
        for name in ("W", "Q", "LeftMouseButton", "RightMouseButton"):
            unreal.SDBWeaponEditorLibrary.send_test_key(pc, name, False)
    unreal.unregister_slate_post_tick_callback(HANDLE)
    Path(globals().get("REPORT_PATH_OVERRIDE", ROOT / ".setup/PistolHolsterPIE.json")).write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    LEVEL.editor_request_end_play()


if LEVEL.is_in_play_in_editor():
    raise RuntimeError("Stop PIE before running the pistol holster test")
if not globals().get("REUSE_CURRENT_LEVEL", False):
    LEVEL.load_level("/Game/Maps/L_SDB_Integration")
TEST = run()
HANDLE = unreal.register_slate_post_tick_callback(tick)
LEVEL.editor_request_begin_play()
