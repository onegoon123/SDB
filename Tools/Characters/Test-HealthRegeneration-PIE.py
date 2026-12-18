"""Run in L_SDB_Integration outside PIE. Only the temporary play world takes damage."""

import json
from pathlib import Path
import time
import traceback

import unreal as u


EDITOR = u.get_editor_subsystem(u.UnrealEditorSubsystem)
LEVEL = u.get_editor_subsystem(u.LevelEditorSubsystem)
G = u.GameplayStatics
OUTPUT = Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir())).parent / ".setup/HealthRegenerationPIE.json"
report = dict(passed=False, samples=[])


def run():
    LEVEL.editor_request_begin_play()
    while not (world := EDITOR.get_game_world()) or G.get_time_seconds(world) < 2:
        yield
    player = G.get_player_pawn(world, 0)
    health = player.get_component_by_class(u.SDBHealthComponent)
    enemy = next(p for p in G.get_all_actors_of_class(world, u.Pawn)
                 if p.get_component_by_class(u.SDBEnemyComponent))
    npc = enemy.get_component_by_class(u.SDBHealthComponent)
    maximum = health.get_max_health()
    assert health.get_health() == maximum
    G.apply_damage(enemy, 10, None, None, None)
    assert npc.get_health() == npc.get_max_health() - 10

    def hit(fraction):
        before = health.get_health()
        G.apply_damage(player, fraction * maximum, None, None, None)
        assert abs(health.get_health() - (before - fraction * maximum)) < .001
        return G.get_time_seconds(world), health.get_health()

    def sample(seconds):
        while G.get_time_seconds(world) - start < seconds:
            yield
        elapsed = G.get_time_seconds(world) - start
        actual = health.get_health()
        expected = min(maximum, initial + maximum * max(0, elapsed - 10) / 30)
        report["samples"].append(dict(seconds=elapsed, hp=actual, expected=expected, npc=npc.get_health()))
        assert npc.get_health() == npc.get_max_health() - 10, "NPC regenerated"
        if seconds < 10:
            assert elapsed < 10 and actual == initial, "Delay interrupted or sample missed"
        elif expected == maximum:
            assert actual == maximum, "Health did not stop at maximum"
        else:
            assert abs(actual - expected) < maximum * .005, "Unexpected recovery rate"

    start, initial = hit(.2)
    yield from sample(5)
    start, initial = hit(.3)
    yield from sample(9.8)
    yield from sample(10.5)
    yield from sample(16)
    start, initial = hit(.2)
    yield from sample(9.8)
    yield from sample(17.5)
    yield from sample(25.5)
    yield from sample(27)
    report["passed"] = True


def tick(_delta):
    try:
        if time.monotonic() > deadline:
            raise TimeoutError("Health regeneration PIE timed out")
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


assert not LEVEL.is_in_play_in_editor() and EDITOR.get_editor_world().get_name() == "L_SDB_Integration"
u.EditorPythonScripting.set_keep_python_script_alive(True)
deadline = time.monotonic() + 150
scenario = run()
handle = u.register_slate_post_tick_callback(tick)
