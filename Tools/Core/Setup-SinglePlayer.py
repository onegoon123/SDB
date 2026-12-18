"""Keep one playable character and shared enemy navigation in the integration map."""

import unreal


MAP_PATH = "/Game/Maps/L_SDB_Integration"
CONTROLLER_PATH = "/Game/Core/BP_SDBPlayerController"
NAV_TAG = "SDB.IntegrationNavigation"

level = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
editor = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
saving = unreal.EditorLoadingAndSavingUtils
if level.is_in_play_in_editor():
    raise RuntimeError("Stop Play In Editor before configuring single-player gameplay.")

world = editor.get_editor_world()
is_integration_map = world is not None and world.get_path_name().split(".", 1)[0] == MAP_PATH
if any(package.get_name() == CONTROLLER_PATH for package in saving.get_dirty_content_packages()):
    raise RuntimeError("Save the project controller's pending edits before configuring single-player gameplay.")
if saving.get_dirty_map_packages():
    raise RuntimeError("Save the editor's pending map edits before configuring single-player gameplay.")
if not is_integration_map:
    if not level.load_level(MAP_PATH):
        raise RuntimeError(f"Could not open {MAP_PATH}.")
    world = editor.get_editor_world()

library = unreal.BlueprintEditorLibrary
controller = unreal.load_asset(CONTROLLER_PATH)
graph, = [g for g in library.list_graphs(controller) if g.get_name() == "EventGraph"]
graph_editor = unreal.BlueprintGraphEditor.get_graph_editor(graph)
next_pawn, = [node for node in graph_editor.list_all_nodes()
              if node.get_node_title() == "EnhancedInputAction IA_NextPawn"]
trigger = next_pawn.find_output_pin("Triggered")
if trigger.list_connected_pins() and not trigger.break_pin_links():
    raise RuntimeError("Could not disable the GASP demo Pawn change in the project controller.")
# Re-serialize the Blueprint defaults to drop exports for removed native subobjects.
if not library.compile_blueprint(controller) or not unreal.EditorAssetLibrary.save_loaded_asset(controller, False):
    raise RuntimeError("Could not compile and save the project controller.")

actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)


# Migrate existing maps once. Never remove generic target points or the shared NavMesh.
changed = False
for marker in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.TargetPoint):
    if marker.actor_has_tag("SDB.PartnerStart"):
        if not actors.destroy_actor(marker):
            raise RuntimeError("Could not remove the obsolete spawn marker.")
        changed = True

volumes = [actor for actor in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.NavMeshBoundsVolume)
           if actor.actor_has_tag(NAV_TAG) or actor.actor_has_tag("SDB.PartnerNavigation")]
if len(volumes) > 1:
    raise RuntimeError("Multiple integration navigation volumes.")
if volumes:
    nav = volumes[0]
else:
    nav = actors.spawn_actor_from_class(unreal.NavMeshBoundsVolume, unreal.Vector(0, 0, 240))
    _, extent = nav.get_actor_bounds(False)
    if min(extent.x, extent.y, extent.z) <= 0:
        raise RuntimeError("Navigation volume was spawned without brush geometry.")
    nav.set_actor_scale3d(unreal.Vector(9800 / extent.x, 9800 / extent.y, 650 / extent.z))
if not nav.actor_has_tag(NAV_TAG) or nav.actor_has_tag("SDB.PartnerNavigation"):
    tags = [tag for tag in nav.get_editor_property("tags") if str(tag) not in (NAV_TAG, "SDB.PartnerNavigation")]
    nav.set_editor_property("tags", tags + [unreal.Name(NAV_TAG)])
    nav.set_actor_label("SDB Integration Navigation")
    changed = True
if changed and not level.save_current_level():
    raise RuntimeError("Could not save the integration map.")

unreal.log("SDB_SINGLE_PLAYER_SETUP_PASSED")
