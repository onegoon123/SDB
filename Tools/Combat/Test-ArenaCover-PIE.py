"""Test every armed NPC together from the arena's saved starts, with the default camera."""
import json
from pathlib import Path
import time
import traceback
import unreal as u

G = u.GameplayStatics
LEVEL = u.get_editor_subsystem(u.LevelEditorSubsystem)
EDITOR = u.get_editor_subsystem(u.UnrealEditorSubsystem)
OUT = Path(u.Paths.project_dir()).resolve().parent / ".setup"
E = u.SDBEnemyState
report = {"passed": False, "enemies": {}}
deadline = time.monotonic() + 60


def run():
    while not EDITOR.get_game_world():
        yield
    world = EDITOR.get_game_world()
    pc = G.get_player_controller(world, 0)
    player = pc.get_controlled_pawn()
    # Leave player and all brains in place for the entire encounter.
    player.set_editor_property("can_be_damaged", False)
    groups = "ViewDistance AntiAliasing Shadow GlobalIllumination Reflection PostProcess Texture Effects Foliage Shading Landscape"
    report["groups"] = {n: u.SystemLibrary.get_console_variable_int_value("sg." + n + "Quality") for n in groups.split()}
    assert set(report["groups"].values()) == {2}
    actors = [a for a in G.get_all_actors_of_class(world, u.Actor) if a.actor_has_tag("SDB.CombatArena")]
    starts = [a for a in actors if a.actor_has_tag("SDB.PistolEnemyStart") or a.actor_has_tag("SDB.RifleEnemyStart")]
    report["player"] = player.get_actor_location().to_tuple()
    enemies = []
    for pawn in G.get_all_actors_of_class(world, u.Pawn):
        brain = pawn.get_component_by_class(u.SDBEnemyComponent)
        if not brain:
            continue
        start = min(starts, key=lambda a: (a.get_actor_location() - pawn.get_actor_location()).length())
        name = start.get_actor_label()
        rec = report["enemies"][name] = dict(start=pawn.get_actor_location().to_tuple(), states=[], shots=[], covered=0)
        enemies.append((pawn, brain, pawn.get_controller().get_component_by_class(u.SDBWeaponComponent), rec))
    assert len(enemies) == len(report["enemies"]) == 4
    photos = [(0.45, "start"), (3.05, "cover"), (4.28, "peek"), (5.85, "return"), (7.28, "repeat")]
    while (t := G.get_time_seconds(world)) < 9.0:
        if photos and t > photos[0][0]:
            _, label = photos.pop(0)
            path = OUT / f"ArenaCover-{label}.png"
            u.SystemLibrary.execute_console_command(world, f'HighResShot 1440x810 filename="{path.as_posix()}"', pc)
        for pawn, brain, weapon, rec in enemies:
            pos = pawn.get_actor_location()
            state = brain.get_enemy_state()
            key = str(state).split(".")[-1].split(":")[0]
            if not rec["states"] or key != rec["states"][-1][1]:
                rec["states"].append([round(t, 2), key, round(pos.x), round(pos.y)])
            if state == E.IN_COVER:
                rec["low"] = brain.is_low_cover()
                rec.setdefault("arrived", round(t, 2))
                waist = pos - u.Vector(0, 0, 22)
                hit = u.SystemLibrary.line_trace_single(world, waist, player.get_actor_location(), u.TraceTypeQuery.ECC_VISIBILITY,
                                                        False, [pawn, player], u.DrawDebugTrace.NONE, True)
                if hit:
                    component = hit.to_tuple()[10]
                    if isinstance(component, u.PrimitiveComponent):
                        rec["cover"] = component.get_owner().get_actor_label()
            if weapon.shots_fired > len(rec["shots"]):
                rec["shots"].append([round(t, 2), key])
                rec["covered"] += int(state == E.IN_COVER)
        yield
    for name, rec in report["enemies"].items():
        assert "arrived" in rec and rec["arrived"] < 4, name
        assert rec["shots"] and rec["shots"][0][1] == "IN_COVER", name
        assert rec["covered"] >= (2 if "pistol" in name else 3), name
    assert len({rec["cover"] for rec in report["enemies"].values()}) == 4
    assert any(rec["cover"] == "Arena sedan B" for rec in report["enemies"].values())
    assert any(not rec["low"] for rec in report["enemies"].values())
    report["passed"] = True


def tick(_dt):
    try:
        if time.monotonic() > deadline:
            raise TimeoutError("Arena test timed out")
        next(scenario)
        return
    except StopIteration:
        pass
    except Exception:
        report["error"] = traceback.format_exc()
        u.log_error(report["error"])
    u.unregister_slate_post_tick_callback(handle)
    (OUT / "ArenaCoverPIE.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    if LEVEL.is_in_play_in_editor():
        LEVEL.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


assert not LEVEL.is_in_play_in_editor()
assert EDITOR.get_editor_world().get_package().get_name() == "/Game/Maps/L_SDB_CombatArena"
u.EditorPythonScripting.set_keep_python_script_alive(True)
scenario = run()
handle = u.register_slate_post_tick_callback(tick)
LEVEL.editor_request_begin_play()
