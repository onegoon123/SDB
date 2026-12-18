"""Run in the interactive Editor with -ExecutePythonScript, not a commandlet.

Uses the real player input path, live GASP pawn and saved project data. Stops PIE
on completion/failure and writes .setup/WeaponsPIE.json without saving test state.
"""
import json
import time
import traceback
from pathlib import Path
import unreal

unreal.EditorPythonScripting.set_keep_python_script_alive(True)

ROOT = Path(unreal.Paths.project_dir()).resolve().parent
LEVEL = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
EDITOR = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
REPORT = {"passed": False, "checks": [], "weapons": []}
START = time.monotonic()


def check(condition, message):
    if not condition:
        raise AssertionError(message)
    REPORT["checks"].append(message)
    unreal.log("SDB_WEAPON_TEST: " + message)


def run():
    while not EDITOR.get_game_world():
        yield
    world = EDITOR.get_game_world()

    def wait(seconds):
        until = unreal.GameplayStatics.get_time_seconds(world) + seconds
        while unreal.GameplayStatics.get_time_seconds(world) < until:
            yield

    yield from wait(5)
    pc = unreal.GameplayStatics.get_player_controller(world, 0)
    check(isinstance(pc, unreal.SDBPlayerController), "Live player uses the native project controller")
    pawn = pc.get_controlled_pawn()
    combat = pc.get_editor_property("weapons")
    mesh = next(m for m in pawn.get_components_by_class(unreal.SkeletalMeshComponent)
                if m.get_name().startswith("SkeletalMesh"))
    check(mesh.get_anim_instance().get_class().get_name() == "SandboxCharacter_Mover_ABP_C", "Original GASP locomotion AnimBP remains active")
    check(isinstance(mesh.get_post_process_instance(), unreal.SDBWeaponOverlayAnimInstance), "Native weapon post-process is instantiated")
    targets = unreal.GameplayStatics.get_all_actors_of_class(world, unreal.SDBWeaponTarget)
    target = targets[0]
    target.set_actor_scale3d(unreal.Vector(1, 6, 3))

    def key(name, down=True):
        unreal.SDBWeaponEditorLibrary.send_test_key(pc, name, down)

    def tap(name):
        key(name)
        yield
        key(name, False)
        yield

    def aim():
        camera = pc.get_editor_property("player_camera_manager")
        pc.set_control_rotation(unreal.MathLibrary.find_look_at_rotation(camera.get_camera_location(), target.get_actor_location()))

    def player_weapons():
        return [actor for actor in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.SDBWeaponActor)
                if actor.get_owner() == pawn]

    holstered_hand = mesh.get_socket_transform("hand_r", unreal.RelativeTransformSpace.RTS_COMPONENT).translation
    for index, name in enumerate(("Pistol", "Rifle", "Shotgun")):
        yield from tap(("One", "Two", "Three")[index])
        yield from wait(.15)
        check(index in (combat.get_editor_property("selected_index"), combat.get_editor_property("pending_weapon_index")), name + " selection key reaches weapon component")
        check(combat.get_editor_property("weapon_state") in (unreal.SDBWeaponState.SWITCHING, unreal.SDBWeaponState.HOLSTERING, unreal.SDBWeaponState.EQUIPPING), name + " puts away or draws before shooting")
        before = combat.get_ammo()
        yield from tap("LeftMouseButton")
        check(combat.get_ammo() == before, name + " cannot shoot while drawing")
        yield from wait(3)
        check(combat.get_editor_property("weapon_state") == unreal.SDBWeaponState.READY, name + " draw completes")
        before = combat.get_ammo()
        hand = mesh.get_socket_transform("hand_r", unreal.RelativeTransformSpace.RTS_COMPONENT).translation
        overlay = mesh.get_post_process_instance()
        if name == "Pistol":
            check(overlay.get_upper_body_weight() < .01, "Pistol preserves the unarmed GASP upper body outside aim/fire")
        else:
            check((hand - holstered_hand).length() > 5, name + " changes the evaluated upper-body hand pose")
        weapon, = player_weapons()
        alignment = weapon.get_actor_forward_vector().dot(pawn.get_actor_forward_vector())
        model = combat.get_definition().get_editor_property("weapon_mesh")
        fitted_models = {"Pistol": "SK_SDB_PolicePistol", "Rifle": "SK_SDB_AR4"}
        if name in fitted_models:
            check(model and model.get_name() == fitted_models[name], name + " selects the saved fitted model")
            rendered = weapon.get_component_by_class(unreal.SkeletalMeshComponent)
            muzzle = next(component for component in weapon.get_components_by_class(unreal.SceneComponent)
                          if component.get_name() == "Muzzle")
            check(rendered.get_editor_property("skeletal_mesh_asset") == model and rendered.is_visible(),
                  name + " renders its fitted mesh on the actual player")
            check(all(not part.is_visible() for part in weapon.get_components_by_class(unreal.StaticMeshComponent)),
                  name + " hides the prototype geometry")
            check((rendered.get_socket_location("b_gun_muzzleflash") - muzzle.get_world_location()).length() < .15,
                  name + " muzzle lines up with the existing effects and trace origin")
        if name != "Pistol":
            check(combat.get_definition().get_editor_property("idle_animation") == combat.get_definition().get_editor_property("moving_animation"), name + " holds the common carry pose while stationary")
        key("RightMouseButton")
        yield from wait(.3)
        check(combat.is_aiming(), name + " right mouse input enables ADS")
        ads_hand = mesh.get_socket_transform("hand_r", unreal.RelativeTransformSpace.RTS_COMPONENT).translation
        check((ads_hand - hand).length() > .2, name + " ADS evaluates a different upper-body pose")
        if name in fitted_models:
            finger = mesh.get_socket_location("index_03_r")
            check((finger - rendered.get_socket_location("b_gun_trigger")).length() < 4,
                  name + " trigger is within the player's evaluated aiming grip")
        key("RightMouseButton", False)
        yield from wait(.3)
        aim()
        damage_before = target.get_editor_property("total_damage")
        shots_before = combat.get_editor_property("shots_fired")
        key("LeftMouseButton")
        deadline = unreal.GameplayStatics.get_time_seconds(world) + 3
        while combat.get_editor_property("shots_fired") == shots_before:
            if unreal.GameplayStatics.get_time_seconds(world) > deadline:
                raise TimeoutError(name + " did not finish preparing the first shot")
            yield
        yield from wait(.65)
        key("LeftMouseButton", False)
        yield from wait(.12)
        fired = combat.get_editor_property("shots_fired") - shots_before
        check(fired >= 3 if name == "Rifle" else fired == 1, name + " trigger cadence matches automatic/semi-automatic behavior")
        check(combat.get_ammo() == before - fired, name + " consumes one round per shot")
        check(target.get_editor_property("total_damage") > damage_before, name + " hitscan damages the live target")
        REPORT["weapons"].append({"name": name, "shots_while_held": fired, "ammo_after_fire": combat.get_ammo(), "hand_pose": [hand.x, hand.y, hand.z], "forward_alignment": alignment, "damage": target.get_editor_property("total_damage") - damage_before})
        reserve = combat.get_reserve_ammo()
        yield from tap("R")
        check(combat.get_editor_property("weapon_state") == unreal.SDBWeaponState.RELOADING, name + " reload key starts reload")
        yield from tap("LeftMouseButton")
        check(combat.get_ammo() == before - fired, name + " blocks fire during reload")
        yield from wait(4)
        check(combat.get_ammo() == before and combat.get_reserve_ammo() == reserve - fired, name + " reload transfers magazine ammo from reserve")
        yield from tap("RightMouseButton")
        # Movement is tested while holding a weapon, through the GASP input path.
        old_location = pawn.get_actor_location()
        key("W")
        yield from wait(.65)
        key("W", False)
        check((pawn.get_actor_location() - old_location).length() > 20, name + " preserves GASP movement while armed")
        yield from wait(.3)

    yield from tap("Q")
    holster_deadline = unreal.GameplayStatics.get_time_seconds(world)+4
    while combat.get_editor_property("weapon_state") == unreal.SDBWeaponState.HOLSTERING:
        if unreal.GameplayStatics.get_time_seconds(world) > holster_deadline:
            raise TimeoutError("Weapon did not finish reverse holstering")
        yield
    check(combat.get_editor_property("weapon_state") == unreal.SDBWeaponState.HOLSTERED, "Holster key restores unarmed state")
    check(not player_weapons(), "Holstering removes the player's weapon actor")
    yield from tap("Gamepad_DPad_Up")
    yield from wait(3)
    check(combat.get_editor_property("selected_index") == 0, "Gamepad D-pad cycles weapon selection")
    ammo = combat.get_ammo()
    yield from tap("Gamepad_RightTrigger")
    deadline = unreal.GameplayStatics.get_time_seconds(world) + 3
    while combat.get_ammo() == ammo:
        if unreal.GameplayStatics.get_time_seconds(world) > deadline:
            raise TimeoutError("Gamepad quick tap did not fire after preparation")
        yield
    check(combat.get_ammo() == ammo - 1, "Gamepad trigger reaches fire binding")
    yield from tap("Two")
    yield from wait(3)
    yield from tap("One")
    yield from wait(3)
    check(combat.get_ammo() == ammo - 1, "Switching weapons preserves the partially used magazine")
    REPORT["passed"] = True


def tick(delta):
    try:
        if time.monotonic() - START > 180:
            raise TimeoutError("PIE test exceeded 180 seconds")
        next(TEST)
        return
    except StopIteration:
        unreal.log("SDB_WEAPONS_PIE_PASSED")
    except Exception:
        REPORT["error"] = traceback.format_exc()
        unreal.log_error(REPORT["error"])
    unreal.unregister_slate_post_tick_callback(HANDLE)
    (ROOT / ".setup" / "WeaponsPIE.json").write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    LEVEL.editor_request_end_play()


if LEVEL.is_in_play_in_editor():
    raise RuntimeError("Stop the current PIE session before starting the test")
if not globals().get("REUSE_CURRENT_LEVEL", False):
    LEVEL.load_level("/Game/Maps/L_SDB_Integration")
TEST = run()
HANDLE = unreal.register_slate_post_tick_callback(tick)
LEVEL.editor_request_begin_play()
