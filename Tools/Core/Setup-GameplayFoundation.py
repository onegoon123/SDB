"""Create project-owned GASP integration assets using UE 5.8 editor APIs."""

import hashlib
import json
from pathlib import Path

import unreal


PROJECT = Path(unreal.Paths.project_dir()).resolve()
LIBRARY = unreal.BlueprintEditorLibrary
CONTROLLER = "/Game/Core/BP_SDBPlayerController"
GAME_MODE = "/Game/Core/BP_SDBGameMode"
PAWN = "/Game/Characters/Player/BP_SDBPlayerCharacter"
LEVEL = "/Game/Maps/L_SDB_Integration"
SAMPLE_ASSETS = ("PC_Sandbox", "GM_Sandbox", "SandboxCharacter_Mover")


def sample_hashes():
    return {
        name: hashlib.sha256((PROJECT / "Content/Blueprints" / (name + ".uasset")).read_bytes()).hexdigest()
        for name in SAMPLE_ASSETS
    }


def ensure_compiles(blueprint):
    if not LIBRARY.compile_blueprint(blueprint):
        raise RuntimeError(f"Blueprint compile failed: {blueprint.get_path_name()}")


def save(blueprint):
    ensure_compiles(blueprint)
    if not unreal.EditorAssetLibrary.save_loaded_asset(blueprint, False):
        raise RuntimeError(f"Could not save {blueprint.get_path_name()}")


def ensure_child(path, parent_path):
    parent = unreal.EditorAssetLibrary.load_blueprint_class(parent_path)
    if not parent:
        raise RuntimeError(f"Parent class missing: {parent_path}")
    if unreal.EditorAssetLibrary.does_asset_exist(path):
        blueprint = unreal.load_asset(path)
        if LIBRARY.get_blueprint_parent_class(blueprint) != parent:
            raise RuntimeError(f"Existing asset has another parent; review manually: {path}")
        ensure_compiles(blueprint)
        return blueprint, False
    blueprint = LIBRARY.create_blueprint_asset_with_parent(path, parent)
    if not blueprint:
        raise RuntimeError(f"Could not create {path}")
    save(blueprint)
    return blueprint, True


before_hashes = sample_hashes()
native_controller = unreal.load_class(None, "/Script/SDB.SDBPlayerController")
if not native_controller:
    raise RuntimeError("Build SDBEditor with the native SDBPlayerController first.")

if unreal.EditorAssetLibrary.does_asset_exist(CONTROLLER):
    controller = unreal.load_asset(CONTROLLER)
    if LIBRARY.get_blueprint_parent_class(controller) != native_controller:
        raise RuntimeError("Existing project controller has an unexpected parent; review manually.")
    ensure_compiles(controller)
else:
    controller = unreal.EditorAssetLibrary.duplicate_asset("/Game/Blueprints/PC_Sandbox", CONTROLLER)
    if not controller:
        raise RuntimeError("Could not copy the sample controller.")
    LIBRARY.reparent_blueprint(controller, native_controller)
    save(controller)

pawn, _ = ensure_child(PAWN, "/Game/Blueprints/SandboxCharacter_Mover")
game_mode, game_mode_created = ensure_child(GAME_MODE, "/Game/Blueprints/GM_Sandbox")
controller_class = unreal.EditorAssetLibrary.load_blueprint_class(CONTROLLER)
pawn_class = unreal.EditorAssetLibrary.load_blueprint_class(PAWN)
mode_class = unreal.EditorAssetLibrary.load_blueprint_class(GAME_MODE)
mode_defaults = unreal.get_default_object(mode_class)
if game_mode_created:
    mode_defaults.set_editor_property("player_controller_class", controller_class)
    mode_defaults.set_editor_property("default_pawn_class", pawn_class)
    save(game_mode)
else:
    if mode_defaults.get_editor_property("player_controller_class") != controller_class:
        raise RuntimeError("Existing GameMode controller configuration differs; review manually.")
    if mode_defaults.get_editor_property("default_pawn_class") != pawn_class:
        raise RuntimeError("Existing GameMode pawn configuration differs; review manually.")

level_editor = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
if not unreal.EditorAssetLibrary.does_asset_exist(LEVEL):
    if not level_editor.new_level(LEVEL):
        raise RuntimeError("Could not create the project integration level.")
    world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
    world.get_world_settings().set_editor_property("default_game_mode", mode_class)
    floor = actors.spawn_actor_from_class(unreal.StaticMeshActor, unreal.Vector(0, 0, -25))
    floor.set_actor_label("SDB Integration Floor")
    floor.static_mesh_component.set_static_mesh(unreal.load_asset("/Engine/BasicShapes/Cube"))
    floor.set_actor_scale3d(unreal.Vector(200, 200, 0.5))
    start = actors.spawn_actor_from_class(unreal.PlayerStart, unreal.Vector(0, 0, 110))
    start.set_actor_label("SDB Player Start")
    sun = actors.spawn_actor_from_class(unreal.DirectionalLight, unreal.Vector(0, 0, 500), unreal.Rotator(-45, -30, 0))
    sun.set_actor_label("SDB Sun")
    actors.spawn_actor_from_class(unreal.SkyAtmosphere, unreal.Vector(0, 0, 0))
    actors.spawn_actor_from_class(unreal.SkyLight, unreal.Vector(0, 0, 300))
    if not level_editor.save_current_level():
        raise RuntimeError("Could not save the project integration level.")
else:
    if not level_editor.load_level(LEVEL):
        raise RuntimeError("Could not load the existing project integration level.")
    world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
    if world.get_world_settings().get_editor_property("default_game_mode") != mode_class:
        raise RuntimeError("Existing integration level has another GameMode; review manually.")

# Prove graph creation, pin editing, wiring and compilation on an unsaved asset.
# The probe is deliberately created after saving the real integration assets.
probe_path = "/Game/Development/BP_UnsavedGraphProbe"
if unreal.EditorAssetLibrary.does_asset_exist(probe_path):
    raise RuntimeError("The temporary probe path already exists; do not overwrite it.")
probe = LIBRARY.create_blueprint_asset_with_parent(probe_path, unreal.Actor)
graph_editor = unreal.BlueprintGraphEditor.create_and_edit_function_graph(probe, "AutomationProbe")
print_node = graph_editor.add_call_function_node("/Script/Engine.KismetSystemLibrary.PrintString")
if not print_node.find_input_pin("InString").set_pin_value("SDB graph automation probe"):
    raise RuntimeError("Could not edit the Blueprint pin value.")
if not graph_editor.find_graph_entry_pin().try_create_connection(print_node.find_execute_pin()):
    raise RuntimeError("Could not connect Blueprint execution pins.")
ensure_compiles(probe)

after_hashes = sample_hashes()
if before_hashes != after_hashes:
    raise RuntimeError("A source GASP asset changed unexpectedly.")
report = {
    "native_controller": native_controller.get_path_name(),
    "controller": CONTROLLER,
    "game_mode": GAME_MODE,
    "pawn": PAWN,
    "level": LEVEL,
    "sample_assets_unchanged": True,
    "blueprints_compiled": True,
    "graph_create_edit_connect_compile": True,
    "graph_probe_saved": False,
    "gameplay_tested": False,
}
report_path = PROJECT.parent / ".setup" / "GASP" / "Integration.json"
report_path.parent.mkdir(parents=True, exist_ok=True)
report_path.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
unreal.log(f"SDB_GAMEPLAY_FOUNDATION_PASSED: {report_path}")
