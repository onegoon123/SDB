"""Fit the existing GASP traversal surfaces to the SDB passenger vehicles."""

import unreal as u


ROOT = "/Game/Vehicles"
SURFACE = f"{ROOT}/Shared/Traversal/BP_SDBVehicleTraversalSurface"
BODY = f"{ROOT}/Shared/Traversal/BP_SDBVehicleTraversalBody"
GASP_BLOCK = "/Game/Levels/LevelPrototyping/LevelBlock_Traversable"
LIB = u.BlueprintEditorLibrary
ASSETS = u.EditorAssetLibrary
SUBOBJECTS = u.get_engine_subsystem(u.SubobjectDataSubsystem)
DATA = u.SubobjectDataBlueprintFunctionLibrary
STOPPED_SPEED_CM_PER_SECOND = 45.0

# The chassis is +X forward. Dimensions are in centimeters relative to VehicleMesh.
# Hood front X, height and side ledge rear X, followed by roof rear X, front X and height.
FITS = {
    "Sedan": (240, 113, 125, -145, 48, 167),
    "SportSedan": (268, 95, 125, -147, 34, 152),
    "Pickup": (270, 127, 145, -105, 59, 183),
    "CompactVan": (248, 112, 172, -192, 73, 185),
    "Coupe": (245, 113, 125, -164, 48, 175),
    "SportsCar": (230, 83, 112, -96, 17, 137),
    "Hatchback": (225, 90, 112, -125, 37, 143),
    "PoliceSedan": (268, 95, 125, -147, 34, 153),
    "Taxi": (274, 95, 125, -147, 34, 153),
}


def asset_class(path):
    result = ASSETS.load_blueprint_class(path)
    if not result:
        raise RuntimeError(f"Could not load Blueprint class {path}")
    return result


def blueprint(path, parent):
    existing = u.load_asset(path) if ASSETS.does_asset_exist(path) else None
    if existing:
        if LIB.get_blueprint_parent_class(existing) != parent:
            raise RuntimeError(f"Unexpected Blueprint parent for {path}")
        return existing, False
    folder, name = path.rsplit("/", 1)
    factory = u.BlueprintFactory()
    factory.set_editor_property("parent_class", parent)
    result = u.AssetToolsHelpers.get_asset_tools().create_asset(name, folder, u.Blueprint, factory)
    if not result:
        raise RuntimeError(f"Could not create {path}")
    return result, True


def compile_and_save(bp):
    if not LIB.compile_blueprint(bp) or not ASSETS.save_loaded_asset(bp, False):
        raise RuntimeError(f"Could not compile and save {bp.get_path_name()}")


def connect(value, destination):
    ok = destination.set_pin_value(value) if isinstance(value, str) else value.try_create_connection(destination)
    if not ok:
        raise RuntimeError(f"Could not wire pin {destination.get_pin_name()} from {value}")


def node(graph, function, position, **inputs):
    call = graph.add_call_function_node("/Script/Engine." + function)
    if not call:
        raise RuntimeError(f"Could not add {function}")
    LIB.set_node_pos(call, u.IntPoint(*position))
    for pin, value in inputs.items():
        connect(value, call.find_input_pin(pin))
    return call


def then(graph, execute, function, position, **inputs):
    call = node(graph, function, position, **inputs)
    connect(execute, call.find_execute_pin())
    return call.find_output_pin("then")


def branch(graph, execute, condition, position):
    test = graph.add_branch_node()
    LIB.set_node_pos(test, u.IntPoint(*position))
    connect(execute, test.find_execute_pin())
    connect(condition, test.find_input_pin("Condition"))
    return test.find_output_pin("then"), test.find_output_pin("else")


def event(bp, graph, name, position):
    found = graph.find_event_node(name)
    if not found:
        found = LIB.add_event_override(bp, name, u.IntPoint(*position))
    LIB.set_node_pos(found, u.IntPoint(*position))
    return found.find_output_pin("then")


def configure_surface(bp):
    if not LIB.add_member_variable(bp, "AdjustPedestrianGuard", LIB.pin_type_from_text("Boolean")):
        raise RuntimeError("Could not add the body surface's guard setting")
    LIB.set_blueprint_variable_instance_editable(bp, "AdjustPedestrianGuard", True)
    graph = u.BlueprintGraphEditor.get_graph_editor_by_name(bp, "EventGraph")
    begin = event(bp, graph, "ReceiveBeginPlay", (0, 0))
    mesh = node(graph, "Actor.GetComponentByClass", (0, 220),
                ComponentClass="/Script/Engine.StaticMeshComponent").find_output_pin("ReturnValue")
    begin = then(graph, begin, "Actor.SetActorHiddenInGame", (280, 0), bNewHidden="true")
    begin = then(graph, begin, "PrimitiveComponent.SetCollisionEnabled", (570, 0), self=mesh,
                 NewType="QueryOnly")
    begin = then(graph, begin, "PrimitiveComponent.SetCollisionResponseToAllChannels", (870, 0), self=mesh,
                 NewResponse="ECR_Ignore")
    # Oversized ledge probes are for GASP traversal only. WalkingHull supports the capsule.
    then(graph, begin, "PrimitiveComponent.SetCollisionResponseToChannel", (1190, 0),
         self=mesh, Channel="ECC_GameTraceChannel1", NewResponse="ECR_Block")

    tick = event(bp, graph, "ReceiveTick", (0, 650))
    vehicle = node(graph, "Actor.GetParentActor", (0, 950)).find_output_pin("ReturnValue")
    valid = node(graph, "KismetSystemLibrary.IsValid", (250, 825), Object=vehicle).find_output_pin("ReturnValue")
    tick, _ = branch(graph, tick, valid, (485, 650))
    velocity = node(graph, "Actor.GetVelocity", (250, 1000), self=vehicle).find_output_pin("ReturnValue")
    speed_sq = node(graph, "KismetMathLibrary.VSizeSquared", (490, 1000), A=velocity).find_output_pin("ReturnValue")
    stopped = node(graph, "KismetMathLibrary.Less_DoubleDouble", (710, 1010), A=speed_sq,
                   B=str(STOPPED_SPEED_CM_PER_SECOND ** 2)).find_output_pin("ReturnValue")
    up = node(graph, "Actor.GetActorUpVector", (250, 1190), self=vehicle).find_output_pin("ReturnValue")
    tilt = node(graph, "KismetMathLibrary.BreakVector", (490, 1190), InVec=up).find_output_pin("Z")
    upright = node(graph, "KismetMathLibrary.Greater_DoubleDouble", (710, 1190), A=tilt,
                   B="0.8").find_output_pin("ReturnValue")
    available = node(graph, "KismetMathLibrary.BooleanAND", (930, 1050), A=stopped,
                     B=upright).find_output_pin("ReturnValue")
    active = node(graph, "Actor.GetActorEnableCollision", (930, 900)).find_output_pin("ReturnValue")
    changed = node(graph, "KismetMathLibrary.NotEqual_BoolBool", (1160, 930), A=active,
                   B=available).find_output_pin("ReturnValue")
    update, _ = branch(graph, tick, changed, (1380, 650))
    update = then(graph, update, "Actor.SetActorEnableCollision", (1600, 650), bNewActorEnableCollision=available)
    adjusts_guard = graph.add_get_member_variable_node("AdjustPedestrianGuard")
    LIB.set_node_pos(adjusts_guard, u.IntPoint(1600, 900))
    update, _ = branch(graph, update, adjusts_guard.find_output_pin("AdjustPedestrianGuard"), (1920, 650))
    guard = node(graph, "Actor.GetComponentByClass", (1690, 1100), self=vehicle,
                 ComponentClass="/Script/Engine.BoxComponent").find_output_pin("ReturnValue")
    enable, disable = branch(graph, update, available, (2150, 650))
    for i, (exec_pin, response) in enumerate(((enable, "ECR_Ignore"), (disable, "ECR_Block"))):
        then(graph, exec_pin, "PrimitiveComponent.SetCollisionResponseToChannel", (2410, 650 + 190 * i),
             self=guard, Channel="ECC_Pawn", NewResponse=response)


def keep_surfaces_out_of_the_rider_list(bp):
    graph = u.BlueprintGraphEditor.get_graph_editor_by_name(bp, "EventGraph")
    refs = {str(LIB.get_node_reference(n)): n for n in graph.list_all_nodes()}
    if any(ref.rsplit(".", 1)[-1] == "K2_DetachFromActor" for ref in refs):
        return False

    # The child component owns the surface's lifetime. Detached surfaces keep
    # their transform in step with it without appearing in GetAttachedActors.
    begin = graph.find_event_node("ReceiveBeginPlay").find_output_pin("then")
    begin_next, = begin.list_connected_pins()
    begin.break_pin_links()
    detached = then(graph, begin, "Actor.K2_DetachFromActor", (265, -225),
                    LocationRule="KeepWorld", RotationRule="KeepWorld", ScaleRule="KeepWorld")
    connect(detached, begin_next)

    condition, = refs["KismetSystemLibrary.IsValid"].find_output_pin("ReturnValue").list_connected_pins()
    valid = condition.get_owning_node().find_output_pin("then")
    tick_next, = valid.list_connected_pins()
    valid.break_pin_links()
    mount = node(graph, "Actor.GetParentComponent", (285, 780)).find_output_pin("ReturnValue")
    transform = node(graph, "SceneComponent.K2_GetComponentToWorld", (550, 780),
                     self=mount).find_output_pin("ReturnValue")
    synchronized = then(graph, valid, "Actor.K2_SetActorTransform", (820, 620), NewTransform=transform,
                        bSweep="false", bTeleport="true")
    connect(synchronized, tick_next)
    return True


def migrate_walk_blocking(surface):
    graph = u.BlueprintGraphEditor.get_graph_editor_by_name(surface, "EventGraph")
    changed = False
    for call in graph.list_all_nodes():
        if not str(LIB.get_node_reference(call)).endswith("SetCollisionResponseToChannel"):
            continue
        response = call.find_input_pin("NewResponse")
        if call.find_input_pin("Channel").get_pin_value() == "ECC_Pawn" and response.get_pin_value() == "ECR_Block":
            connect("ECR_Ignore", response)
            changed = True
    return changed


def install_classes():
    surface, created = blueprint(SURFACE, asset_class(GASP_BLOCK))
    if created:
        configure_surface(surface)
        keep_surfaces_out_of_the_rider_list(surface)
        if not LIB.compile_blueprint(surface):
            raise RuntimeError(f"Could not compile {SURFACE}")
        defaults = u.get_default_object(asset_class(SURFACE))
        defaults.modify()
        defaults.set_actor_enable_collision(False)
        defaults.set_editor_property("hidden", True)
    defaults = u.get_default_object(asset_class(SURFACE))
    inherits_level_colors = defaults.get_editor_property("UseLevelVisualsColor")
    if inherits_level_colors:
        defaults.modify()
        defaults.set_editor_property("UseLevelVisualsColor", False)
    presentation_changed = hide_surface_geometry(surface)
    attachment_changed = not created and keep_surfaces_out_of_the_rider_list(surface)
    collision_changed = migrate_walk_blocking(surface)
    if created or presentation_changed or inherits_level_colors or attachment_changed or collision_changed:
        compile_and_save(surface)
    body, created = blueprint(BODY, asset_class(SURFACE))
    defaults = u.get_default_object(asset_class(BODY))
    if created or defaults.get_editor_property("AdjustPedestrianGuard"):
        defaults.modify()
        defaults.set_editor_property("AdjustPedestrianGuard", False)
        compile_and_save(body)
    return asset_class(BODY), asset_class(SURFACE)


def parts(bp):
    return {str(DATA.get_variable_name(DATA.get_data(handle))):
            (handle, DATA.get_object_for_blueprint(DATA.get_data(handle), bp))
            for handle in SUBOBJECTS.k2_gather_subobject_data_for_blueprint(bp)}


def hide_surface_geometry(bp):
    changed = False
    for name, (_, component) in parts(bp).items():
        if not isinstance(component, u.SceneComponent):
            continue
        if component.get_path_name().split(".", 1)[0] != SURFACE:
            raise RuntimeError(f"Missing project-owned component override for {name}")
        if component.get_editor_property("mobility") != u.ComponentMobility.MOVABLE:
            component.modify()
            component.set_mobility(u.ComponentMobility.MOVABLE)
            changed = True
        if isinstance(component, (u.StaticMeshComponent, u.TextRenderComponent)):
            if component.get_editor_property("visible") or component.get_editor_property("can_ever_affect_navigation"):
                component.modify()
                component.set_editor_property("visible", False)
                component.set_editor_property("can_ever_affect_navigation", False)
                changed = True
    return changed


def fit_surface(bp, mesh_handle, components, name, actor_class, origin, size):
    if name not in components:
        params = u.AddNewSubobjectParams(parent_handle=mesh_handle, new_class=u.ChildActorComponent.static_class(),
                                         blueprint_context=bp, skip_mark_blueprint_modified=True)
        handle, failure = SUBOBJECTS.add_new_subobject(params)
        if str(failure) or not SUBOBJECTS.rename_subobject(handle, u.Text(name)):
            raise RuntimeError(f"Could not add {name}: {failure}")
        component = DATA.get_object_for_blueprint(DATA.get_data(handle), bp)
    else:
        _, component = components[name]
    if not isinstance(component, u.ChildActorComponent):
        raise RuntimeError(f"Unexpected component {name} on {bp.get_name()}")
    if (name in components and component.get_editor_property("child_actor_class") == actor_class
            and component.get_editor_property("relative_location") == origin
            and component.get_editor_property("relative_scale3d") == size / 100.0):
        return False
    component.modify()
    component.set_child_actor_class(actor_class)
    component.set_editor_property("relative_location", origin)
    component.set_editor_property("relative_scale3d", size / 100.0)
    component.set_editor_property("can_ever_affect_navigation", False)
    return True


def install_vehicle(name, classes):
    path = f"{ROOT}/{name}/BP_SDB{name}"
    bp = u.load_asset(path)
    components = parts(bp)
    mesh_handle, = [handle for handle, obj in components.values()
                    if isinstance(obj, u.SkeletalMeshComponent) and obj.get_name() == "VehicleMesh"]
    guards = [obj for _, obj in components.values() if isinstance(obj, u.BoxComponent)]
    if guards != [components["PedestrianCollision"][1]]:
        raise RuntimeError(f"{name}: expected the pedestrian guard to be the only box")
    guard = guards[0]
    center = guard.get_editor_property("relative_location")
    extent = guard.get_unscaled_box_extent()
    base = center - extent
    nose, hood, hood_side_rear, rear, front, roof = FITS[name]
    # On the cabin sides the ledge reaches past the body so GASP's clearance
    # capsule can start outside the car's existing visibility collision.
    roof_half_width = extent.y + 10.0
    body_changed = fit_surface(bp, mesh_handle, components, "TraversalHood", classes[0], base,
                               u.Vector(nose - base.x, extent.y * 2, hood - base.z))
    # Give the side clearance sweep room beyond the fenders. Keep the wider
    # ledge between the windshield and the existing front approach surface.
    hood_half_width = extent.y + 16.0
    hood_sides_changed = fit_surface(bp, mesh_handle, components, "TraversalHoodSides", classes[1],
                                     u.Vector(hood_side_rear, center.y - hood_half_width, base.z),
                                     u.Vector(nose - 12.0 - hood_side_rear, hood_half_width * 2, hood - base.z))
    roof_changed = fit_surface(bp, mesh_handle, components, "TraversalRoof", classes[1],
                               u.Vector(rear, center.y - roof_half_width, base.z),
                               u.Vector(front - rear, roof_half_width * 2, roof - base.z))
    if body_changed or hood_sides_changed or roof_changed:
        compile_and_save(bp)
    u.log(f"SDB_VEHICLE_TRAVERSAL_SAVED {name}")


def install(names):
    level = u.get_editor_subsystem(u.LevelEditorSubsystem)
    if level.is_in_play_in_editor():
        raise RuntimeError("Stop PIE before fitting vehicle traversal.")
    dirty = u.EditorLoadingAndSavingUtils.get_dirty_content_packages()
    if any(package.get_name().startswith(f"{ROOT}/") for package in dirty):
        raise RuntimeError("Save pending vehicle asset edits first.")
    classes = install_classes()
    for name in names:
        install_vehicle(name, classes)


if __name__ == "__main__":
    install(FITS)
