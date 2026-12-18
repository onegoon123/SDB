"""Run in L_SDB_CombatArena outside PIE. Only the disposable play world is changed."""

import json
from pathlib import Path
import time
import traceback

import unreal as u


EDITOR = u.get_editor_subsystem(u.UnrealEditorSubsystem)
LEVEL = u.get_editor_subsystem(u.LevelEditorSubsystem)
G = u.GameplayStatics
VIS = u.CollisionChannel.ECC_VISIBILITY
OUTPUT = Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir())).parent / ".setup/HitZonesPIE.json"
report = dict(passed=False, traces={}, shots=[])


def mesh(pawn):
    return next(m for m in pawn.get_components_by_class(u.SkeletalMeshComponent)
                if m.get_name().startswith("SkeletalMesh"))


def health(pawn):
    return pawn.get_component_by_class(u.SDBHealthComponent)


def run():
    LEVEL.editor_request_begin_play()
    while not (world := EDITOR.get_game_world()) or G.get_time_seconds(world) < 1.5:
        yield
    player = G.get_player_pawn(world, 0)
    pc = G.get_player_controller(world, 0)
    definitions = pc.get_editor_property("weapon_definitions")
    enemies = [p for p in G.get_all_actors_of_class(world, u.Pawn)
               if p.get_component_by_class(u.SDBEnemyComponent)]
    assert len(enemies) >= 4 and len(definitions) == 3
    native = hasattr(health(player), "get_bullet_damage")
    report["native_loaded"] = native
    if not native:
        # Preview just the collision changes on an older module. Never simulate the damage rule.
        for npc in enemies:
            capsule = npc.get_component_by_class(u.CapsuleComponent)
            capsule.set_collision_response_to_channel(VIS, u.CollisionResponseType.ECR_IGNORE)
            mesh(npc).set_collision_response_to_channel(VIS, u.CollisionResponseType.ECR_BLOCK)
        for _ in range(4):
            yield

    def trace(npc, point):
        axis = npc.get_actor_forward_vector() * 65
        return u.SDBVehicleDamageComponent.trace_weapon(world, point - axis, point + axis, player, None)

    subject = enemies[3]
    body = mesh(subject)
    for start, end, group in (("head", None, "head"), ("spine_05", None, "spine"),
                              ("upperarm_l", "lowerarm_l", "arm"), ("thigh_r", "calf_r", "thigh")):
        point = body.get_socket_location(start)
        if end:
            point = (point + body.get_socket_location(end)) * .5
        hit = trace(subject, point).to_tuple()
        bone = str(hit[11])
        report["traces"][start] = bone
        assert hit[10] == body and group in bone, (start, bone)

    for definition, npc in zip(definitions, enemies):
        base = definition.get_editor_property("damage")
        target = health(npc)
        assert target.get_health() == target.get_max_health()
        hit = trace(npc, mesh(npc).get_socket_location("head") + u.Vector(0, 0, 4))
        assert hit.to_tuple()[10] == mesh(npc) and str(hit.to_tuple()[11]) == "head"
        amount = target.get_bullet_damage(base, hit.to_tuple()[11]) if native else base
        G.apply_point_damage(npc, amount, npc.get_actor_forward_vector(), hit, pc, player, None)
        report["shots"].append(dict(asset=definition.get_name(), base=base, remaining=target.get_health()))
        if native:
            assert not target.is_alive() and mesh(npc).is_simulating_physics("pelvis")
        else:
            assert target.get_health() == target.get_max_health() - base

    player_hp = health(player)
    before = player_hp.get_health()
    amount = player_hp.get_bullet_damage(10, "head") if native else 10
    G.apply_point_damage(player, amount, u.Vector(1, 0, 0), u.HitResult(bone_name=u.Name("head")), None, None, None)
    report["player_damage"] = before - player_hp.get_health()
    assert report["player_damage"] == 10 and player_hp.is_alive()
    if native:
        target = health(subject)
        for bone, damage in (("neck_01", 20), ("spine_03", 20), ("pelvis", 20), ("None", 20),
                             ("upperarm_l", 14), ("lowerarm_r", 14), ("hand_r", 10),
                             ("thigh_r", 16), ("calf_l", 16), ("foot_l", 10)):
            assert abs(target.get_bullet_damage(20, bone) - damage) < .001, bone
            assert player_hp.get_bullet_damage(20, bone) == 20, bone
        assert target.get_bullet_damage(0, "head") == 0
        report["passed"] = True
    else:
        report["collision_preview_and_baseline_passed"] = True


def tick(_delta):
    try:
        if time.monotonic() > deadline:
            raise TimeoutError("Hit zone PIE timed out")
        next(scenario)
        return
    except StopIteration:
        pass
    except Exception:
        report["error"] = traceback.format_exc()
        u.log_error(report["error"])
    u.unregister_slate_post_tick_callback(handle)
    OUTPUT.parent.mkdir(parents=True, exist_ok=True)
    OUTPUT.write_text(json.dumps(report, indent=2), encoding="utf-8")
    if LEVEL.is_in_play_in_editor():
        LEVEL.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


assert not LEVEL.is_in_play_in_editor() and EDITOR.get_editor_world().get_name() == "L_SDB_CombatArena"
u.EditorPythonScripting.set_keep_python_script_alive(True)
deadline = time.monotonic() + 90
scenario = run()
handle = u.register_slate_post_tick_callback(tick)
