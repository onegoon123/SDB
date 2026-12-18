"""Run from the Unreal Editor Python console; does not save assets."""

import json
import math
import runpy
from pathlib import Path

import unreal


engine_version = unreal.SystemLibrary.get_engine_version()
if not engine_version.startswith(("5.8.", "5.9.")):
    raise RuntimeError(f"Expected Unreal Engine 5.8 or 5.9, got {engine_version}")

default_map = "/Game/Levels/DefaultLevel"
map_registered = unreal.EditorAssetLibrary.does_asset_exist(default_map)
if not map_registered:
    raise RuntimeError(f"Sample startup map was not registered: {default_map}")

integration_map = "/Game/Maps/L_SDB_Integration"
if not unreal.EditorAssetLibrary.does_asset_exist(integration_map):
    raise RuntimeError(f"Project integration map missing: {integration_map}")

library = unreal.BlueprintEditorLibrary
controller_path = "/Game/Core/BP_SDBPlayerController"
mode_path = "/Game/Core/BP_SDBGameMode"
pawn_path = "/Game/Characters/Player/BP_SDBPlayerCharacter"
controller_blueprint = unreal.load_asset(controller_path)
expected_parent = "/Script/SDB.SDBPlayerController"
if library.get_blueprint_parent_class(controller_blueprint).get_path_name() != expected_parent:
    raise RuntimeError("Project Blueprint controller is not connected to its native C++ parent.")
for blueprint_path in (controller_path, mode_path, pawn_path):
    if not library.compile_blueprint(unreal.load_asset(blueprint_path)):
        raise RuntimeError(f"Blueprint compile failed: {blueprint_path}")
mode_class = unreal.EditorAssetLibrary.load_blueprint_class(mode_path)
mode_defaults = unreal.get_default_object(mode_class)
if mode_defaults.get_editor_property("player_controller_class") != unreal.EditorAssetLibrary.load_blueprint_class(controller_path):
    raise RuntimeError("Saved GameMode controller reference is incorrect.")
if mode_defaults.get_editor_property("default_pawn_class") != unreal.EditorAssetLibrary.load_blueprint_class(pawn_path):
    raise RuntimeError("Saved GameMode pawn reference is incorrect.")
level_editor = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
editor = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
world = editor.get_editor_world()
if not world or world.get_path_name().split(".", 1)[0] != integration_map:
    if unreal.EditorLoadingAndSavingUtils.get_dirty_map_packages() or not level_editor.load_level(integration_map):
        raise RuntimeError("Could not load the saved integration map. Save any pending map edits first.")
    world = editor.get_editor_world()
if world.get_world_settings().get_editor_property("default_game_mode") != mode_class:
    raise RuntimeError("Saved integration level GameMode reference is incorrect.")

vehicle_path = "/Game/Vehicles/Sedan/BP_SDBSedan"
vehicle_blueprint = unreal.load_asset(vehicle_path)
if not vehicle_blueprint or not library.compile_blueprint(vehicle_blueprint):
    raise RuntimeError("The project sedan Blueprint did not compile.")
vehicle_class = unreal.EditorAssetLibrary.load_blueprint_class(vehicle_path)
vehicles = [actor for actor in unreal.GameplayStatics.get_all_actors_of_class(world, vehicle_class)
            if actor.actor_has_tag("SDB.DrivableSedan")]
if len(vehicles) != 1:
    raise RuntimeError("Expected one saved drivable sedan in the integration level.")
vehicle = vehicles[0]
vehicle_mesh = vehicle.get_component_by_class(unreal.SkeletalMeshComponent)
vehicle_movement = vehicle.get_component_by_class(unreal.ChaosWheeledVehicleMovementComponent)
if not vehicle_mesh.get_editor_property("skeletal_mesh_asset") or not vehicle_mesh.get_editor_property("anim_class"):
    raise RuntimeError("The sedan's model or wheel animation is missing.")
wheels = vehicle_movement.get_editor_property("wheel_setups")
if len(wheels) != 4 or any(not wheel.get_editor_property("wheel_class") or
                           vehicle_mesh.get_bone_index(wheel.get_editor_property("bone_name")) < 0 for wheel in wheels):
    raise RuntimeError("The sedan's Chaos wheel references or bone names are invalid.")

vehicle_setup = runpy.run_path(str(Path(__file__).resolve().parents[1] / "Vehicles" / "Setup-VehicleVariants.py"))
roll_tuning = runpy.run_path(str(Path(__file__).resolve().parents[1] / "Vehicles" / "Setup-VehicleRoll.py"))["TUNING"]


def check_roll_wheels(name, setups, directory):
    strength, damping = roll_tuning[name]
    for i, setup in enumerate(setups):
        axle = ("Front", "Rear", "Axle3")[i // 2]
        wheel = setup.get_editor_property("wheel_class")
        path = f"{directory}/CVW_SDB{name}{axle}"
        if wheel != unreal.EditorAssetLibrary.load_blueprint_class(path):
            raise RuntimeError(f"Expected {path} at {setup.get_editor_property('bone_name')}")
        defaults = unreal.get_default_object(wheel)
        if (abs(defaults.get_editor_property("rollbar_scaling") - strength) > 0.0001 or
                abs(defaults.get_editor_property("suspension_damping_ratio") - damping) > 0.0001):
            raise RuntimeError(f"Incorrect saved suspension settings on {path}")


check_roll_wheels("Sedan", wheels, "/Game/Vehicles/Sedan")
pawn_channel = unreal.CollisionChannel.ECC_PAWN
walking_mesh = unreal.load_object(None, f"{pawn_path}.BP_SDBPlayerCharacter_C:SkeletalMesh_GEN_VARIABLE")
if (not isinstance(walking_mesh, unreal.SkeletalMeshComponent) or
        walking_mesh.get_collision_response_to_channel(unreal.CollisionChannel.ECC_VEHICLE) !=
        unreal.CollisionResponseType.ECR_IGNORE):
    raise RuntimeError("The saved player mesh can still transfer standing contact forces to vehicles.")
pedestrian = next((box for box in vehicle.get_components_by_class(unreal.BoxComponent)
                   if box.get_name() == "PedestrianCollision"), None)
walk_hull = next((part for part in vehicle.get_components_by_class(unreal.StaticMeshComponent)
                  if part.get_name() == "WalkingHull"), None)
if (not pedestrian or pedestrian.get_attach_parent() != vehicle_mesh or
        pedestrian.get_collision_enabled() != unreal.CollisionEnabled.NO_COLLISION or
        not walk_hull or walk_hull.get_attach_parent() != vehicle_mesh or
        walk_hull.get_collision_enabled() != unreal.CollisionEnabled.QUERY_ONLY or
        walk_hull.get_collision_response_to_channel(pawn_channel) != unreal.CollisionResponseType.ECR_BLOCK or
        not walk_hull.get_editor_property("hidden_in_game") or
        vehicle_mesh.get_collision_response_to_channel(pawn_channel) != unreal.CollisionResponseType.ECR_IGNORE or
        vehicle_mesh.get_collision_response_to_channel(unreal.CollisionChannel.ECC_WORLD_STATIC) != unreal.CollisionResponseType.ECR_BLOCK):
    raise RuntimeError("The sedan's pedestrian collision must block walking without pushing the physics body.")
ragdoll = unreal.new_object(unreal.SkeletalMeshComponent)
ragdoll.set_collision_profile_name("Ragdoll")
if (ragdoll.get_collision_response_to_channel(unreal.CollisionChannel.ECC_VEHICLE) != unreal.CollisionResponseType.ECR_BLOCK or
        vehicle_mesh.get_collision_response_to_channel(unreal.CollisionChannel.ECC_PHYSICS_BODY) != unreal.CollisionResponseType.ECR_BLOCK):
    raise RuntimeError("The sedan chassis and the ragdoll physics bodies must block each other.")
impact_runtime_loaded = hasattr(unreal, "SDBVehicleImpactRecoveryComponent")
if impact_runtime_loaded:
    minimum = vehicle.get_editor_property("minimum_impact_speed_kmh")
    maximum = vehicle.get_editor_property("full_damage_impact_speed_kmh")
    if not 0 < minimum < maximum or vehicle.get_editor_property("minimum_impact_damage") <= 0:
        raise RuntimeError("The sedan's pedestrian impact tuning is invalid.")
steering = vehicle_movement.get_editor_property("steering_setup").get_editor_property("steering_curve")
steering_curve = steering.get_editor_property("external_curve")
if (not vehicle_movement.get_editor_property("enable_center_of_mass_override") or
        (vehicle_movement.get_editor_property("center_of_mass_override") -
         unreal.Vector(*vehicle_setup["SETUP"]["SEDAN_CENTER_CM"])).length() > 0.01 or not steering_curve or
        not 0 < steering_curve.get_float_value(50) < steering_curve.get_float_value(0)):
    raise RuntimeError("The sedan is missing its handling setup or speed-dependent steering curve.")
visual_names = {
    "SM_Frame", "SM_All_Trans", "SM_Brake_Pad_L", "SM_Brake_Pad_R",
    "SM_Wheel_Front_L", "SM_Wheel_Front_R", "SM_Wheel_Rear_L", "SM_Wheel_Rear_R",
    "DriverFrontDoor", "DriverFrontDoorGlass", "PassengerFrontDoor", "PassengerFrontDoorGlass",
}
visuals = {mesh.get_name(): mesh for mesh in vehicle.get_components_by_class(unreal.StaticMeshComponent)}
for name in sorted(visual_names):
    part = visuals.get(name)
    if (not part or not part.get_editor_property("static_mesh") or not part.get_editor_property("visible") or
            part.get_editor_property("hidden_in_game")):
        raise RuntimeError(f"The saved sedan is missing the visible render component {name}.")
    if name.startswith(("SM_Wheel_", "SM_Brake_Pad_")):
        center, _, _ = unreal.SystemLibrary.get_component_bounds(part)
        if part.get_attach_parent() != vehicle_mesh or not 80 < (center - vehicle.get_actor_location()).length() < 225:
            raise RuntimeError(f"The sedan's render component {name} is missing its editor wheel placement.")
for seat, side in (("Driver", -1), ("Passenger", 1)):
    door = visuals[seat + "FrontDoor"]
    glass = visuals[seat + "FrontDoorGlass"]
    if (door.get_attach_parent() != vehicle_mesh or glass.get_attach_parent() != door or
            door.get_editor_property("relative_location").y * side < 60 or
            door.get_collision_enabled() != unreal.CollisionEnabled.NO_COLLISION or
            glass.get_collision_enabled() != unreal.CollisionEnabled.NO_COLLISION):
        raise RuntimeError(f"The saved sedan is missing a correctly mounted {seat.lower()} door and window.")

damage_components = vehicle.get_components_by_class(unreal.SDBVehicleDamageComponent)
if len(damage_components) != 1 or not all(visuals.get(name) for name in ("DamageFrontBody", "DamageFrontGlass")):
    raise RuntimeError("Expected one saved sedan damage component.")
sedan_damage = damage_components[0]
damage_visuals = sedan_damage.get_editor_property("visuals")


def saved_window_count(damage, parts, label):
    panes = damage.get_editor_property("window_panes")
    parents = {str(pane.get_editor_property("parent_component")) for pane in panes}
    meshes = [pane.get_editor_property("mesh") for pane in panes]
    occluders = damage.get_editor_property("window_occluders")
    if (parents != {"SM_All_Trans", "DriverFrontDoorGlass", "PassengerFrontDoorGlass"} or
            not parents.issubset(parts) or any(not mesh for mesh in meshes) or len(set(meshes)) != len(meshes) or
            {str(name) for name in occluders.keys()} != {"SM_Frame", "DriverFrontDoor", "PassengerFrontDoor"} or
            not all(damage.get_editor_property(field) for field in ("combined_window_materials", "hidden_window_material",
                                                                    "window_break_effect"))):
        raise RuntimeError(f"{label}: missing individual window panes, parent components, materials, or effects")
    for mesh in (*meshes, *occluders.values()):
        body = mesh.get_editor_property("body_setup") if mesh else None
        if (not body or not body.get_editor_property("double_sided_geometry") or
                body.get_editor_property("collision_trace_flag") != unreal.CollisionTraceFlag.CTF_USE_SIMPLE_AND_COMPLEX):
            raise RuntimeError(f"{label}: {mesh} lacks its two-sided weapon collision")
    return len(meshes)


window_runtime_loaded = hasattr(unreal, "SDBVehicleWindowPane")
sedan_window_count = saved_window_count(sedan_damage, visuals, "Sedan") if window_runtime_loaded else 0
for field in ("warning_effect", "engine_flame_effect", "explosion_effect", "wreck_ember_effect", "wreck_smoke_effect",
              "scorched_paint"):
    if not sedan_damage.get_editor_property(field):
        raise RuntimeError(f"The saved sedan damage component is missing {field}.")
if (not 0 < sedan_damage.get_editor_property("shot_damage_multiplier") < 0.55 or
        not 0 < sedan_damage.get_editor_property("engine_smoke_duration") < sedan_damage.get_editor_property("explosion_delay")):
    raise RuntimeError("The saved sedan is missing increased bullet resistance or the staged engine fire fuse.")
if hasattr(sedan_damage, "get_engine_shot_damage_multiplier"):
    rifle_damage = unreal.load_asset("/Game/Weapons/Rifle/DA_Rifle").get_editor_property("damage")
    damage_per_hit = rifle_damage * sedan_damage.get_engine_shot_damage_multiplier()
    if damage_per_hit <= 0 or math.ceil(sedan_damage.get_editor_property("disable_drive_damage") / damage_per_hit) != 45:
        raise RuntimeError("The saved sedan and rifle no longer require 45 engine hits.")
wheel_names = {name for name in visuals if name.startswith("SM_Wheel_")}
if len(damage_visuals) != 8 + len(wheel_names):
    raise RuntimeError("Expected eight body and glass profiles and four burst tire profiles.")
if not unreal.MaterialEditingLibrary.has_material_usage(
        sedan_damage.get_editor_property("scorched_paint"), unreal.MaterialUsage.MATUSAGE_NANITE):
    raise RuntimeError("The saved burnt material is missing Nanite usage.")
explosion = sedan_damage.get_editor_property("explosion_effect")
if (explosion.get_name() != "NS_SDBVehicleExplosion"
        or sedan_damage.get_editor_property("explosion_visual_scale") <= 1
        or sedan_damage.get_editor_property("blast_radius") <= 450
        or sedan_damage.get_editor_property("vehicle_chain_radius") <= 0
        or sedan_damage.get_editor_property("vehicle_blast_damage") <= sedan_damage.get_editor_property("disable_drive_damage")):
    raise RuntimeError("Missing the larger sedan blast and vehicle chain settings.")
for visual in damage_visuals:
    name = str(visual.get_editor_property("mesh_component"))
    component = visuals.get(name)
    if name in wheel_names:
        wreck_mesh = visual.get_editor_property("wreck_mesh")
        tire_hit = visual.get_editor_property("tire_hit_mesh")
        if (not wreck_mesh or not wreck_mesh.get_name().endswith("_BurstWreck") or
                not tire_hit or not tire_hit.get_name().endswith("_TireHit") or
                visual.get_editor_property("dented_mesh") or visual.get_editor_property("crushed_mesh")):
            raise RuntimeError(f"Invalid burst tire profile: {name}.")
        continue
    if (not component or component.get_collision_enabled() != unreal.CollisionEnabled.NO_COLLISION or
            not visual.get_editor_property("crushed_mesh") or not visual.get_editor_property("wreck_mesh")):
        raise RuntimeError(f"Invalid saved sedan damage visual: {name}.")
    if not name.endswith("DoorGlass") and not visual.get_editor_property("dented_mesh"):
        raise RuntimeError(f"Missing sedan dent stage: {name}.")
    if name in ("SM_Frame", "DamageFrontBody", "DriverFrontDoor", "PassengerFrontDoor") and not (
            visual.get_editor_property("scorch_material_slots")):
        raise RuntimeError(f"Missing sedan dent stage or scorch material slots: {name}.")

if any(actor.actor_has_tag("SDB.PartnerStart") for actor in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.TargetPoint)):
    raise RuntimeError("An obsolete player spawn marker remains in the integration map.")
enemy_starts = [actor for actor in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.TargetPoint)
                if actor.actor_has_tag("SDB.EnemyStart")]
rifle_enemy_starts = [actor for actor in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.TargetPoint)
                      if actor.actor_has_tag("SDB.RifleEnemyStart")]
if not enemy_starts or not rifle_enemy_starts or not unreal.SDBEnemyComponent.static_class() or not unreal.SDBHealthComponent.static_class():
    raise RuntimeError("Expected saved melee and rifle starts and the native enemy and health components.")
navigation_volumes = [actor for actor in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.NavMeshBoundsVolume)
                      if actor.actor_has_tag("SDB.IntegrationNavigation")]
if len(navigation_volumes) != 1 or navigation_volumes[0].get_actor_bounds(False)[1].x < 6000:
    raise RuntimeError("Expected a saved navigation volume covering the enemy starts.")
event_graph, = [graph for graph in library.list_graphs(controller_blueprint) if graph.get_name() == "EventGraph"]
graph_editor = unreal.BlueprintGraphEditor.get_graph_editor(event_graph)
sample_switch, = [node for node in graph_editor.list_all_nodes()
                  if node.get_node_title() == "EnhancedInputAction IA_NextPawn"]
if sample_switch.find_output_pin("Triggered").list_connected_pins():
    raise RuntimeError("The project controller can still trigger the GASP sample Pawn cycle.")

controller_defaults = unreal.get_default_object(unreal.EditorAssetLibrary.load_blueprint_class(controller_path))
vehicle_shake = controller_defaults.get_editor_property("vehicle_explosion_shake")
if not vehicle_shake or vehicle_shake.get_name() != "CS_Explosion_01_C":
    raise RuntimeError("The project controller is missing the vehicle explosion camera shake.")
camera_manager_path = "/Game/Core/BP_SDBPlayerCameraManager"
camera_manager = unreal.load_asset(camera_manager_path)
if (not camera_manager or not library.compile_blueprint(camera_manager) or
        controller_defaults.get_editor_property("player_camera_manager_class") !=
        unreal.EditorAssetLibrary.load_blueprint_class(camera_manager_path)):
    raise RuntimeError("The project controller is missing the vehicle camera manager.")
camera_variables = set(map(str, library.list_member_variable_names(camera_manager, False)))
if not {"SmoothedVehicleHeading", "VehicleYawFollowSpeed", "VehicleCameraDistance",
        "VehicleReturnDelay", "VehicleReturnSeconds", "VehicleChasePitch"} <= camera_variables:
    raise RuntimeError("The vehicle camera is missing its heading follow or auto-return settings.")
if not isinstance(controller_defaults.get_editor_property("vehicle_driver"), unreal.SDBVehicleDriverComponent):
    raise RuntimeError("Project PlayerController lacks the native vehicle driver component.")
definitions = controller_defaults.get_editor_property("weapon_definitions")
if len(definitions) != 3:
    raise RuntimeError("Expected three saved native weapon definitions.")
for definition in definitions:
    icon = definition.get_editor_property("HUDIcon")
    expected = "/Game/UI/Weapons/T_HUD_" + definition.get_name().removeprefix("DA_")
    if not icon or icon.get_path_name().split(".")[0] != expected or icon.blueprint_get_size_x() != 512 or icon.blueprint_get_size_y() != 256:
        raise RuntimeError(f"Invalid weapon HUD texture for {definition.get_name()}")
overlay_path = "/Game/Weapons/Shared/ABP_SDBWeaponOverlay"
overlay_bp = unreal.load_asset(overlay_path)
if not overlay_bp or not library.compile_blueprint(overlay_bp):
    raise RuntimeError("Weapon post-process adapter did not compile.")
if controller_defaults.get_editor_property("weapon_overlay_class") != unreal.EditorAssetLibrary.load_blueprint_class(overlay_path):
    raise RuntimeError("Controller post-process class reference is incorrect.")
# Python's generated type can still point at the previous transient class after Live Coding.
hud_class = unreal.find_object(None, "/Script/SDB.SDBWeaponHUD")
if not hud_class or mode_defaults.get_editor_property("hud_class") != hud_class:
    raise RuntimeError("Native weapon HUD reference is incorrect.")
hud = unreal.get_default_object(hud_class)
# Door prompts are projected vector glyphs. Only the reticle and hit marker still use HUD textures.
for field, texture in (("CrosshairTexture", "T_CH001"), ("HitMarkerTexture", "T_HM_002")):
    icon = hud.get_editor_property(field)
    if not isinstance(icon, unreal.Texture2D) or icon.get_name() != texture:
        raise RuntimeError(f"Invalid weapon HUD texture for {field}")
target_skeleton = unreal.load_asset("/Game/Characters/Mannequins/Meshes/SK_Mannequin")
transfer = unreal.load_asset("/Game/Vehicles/Shared/Animations/SDB_AS_Switch_Passenger_To_Driver")
if (not isinstance(transfer, unreal.AnimSequence) or transfer.get_editor_property("skeleton") != target_skeleton
        or transfer.get_editor_property("enable_root_motion") or transfer.get_editor_property("force_root_lock")
        or transfer.get_play_length() <= 0):
    raise RuntimeError("The passenger-to-driver transfer must use the GASP skeleton and retain authored motion.")
shared_clip = "/Game/Vehicles/Shared/Animations/SDB_AS_"
seated = runpy.run_path(str(Path(__file__).resolve().parents[1] / "Vehicles" / "Setup-SeatedPistol.py"))
for name in seated["NAMES"]:
    clip = unreal.load_asset(shared_clip + "Pistol_" + name)
    if (not isinstance(clip, unreal.AnimSequence) or clip.get_editor_property("skeleton") != target_skeleton
            or clip.get_play_length() <= 0 or clip.get_editor_property("enable_root_motion")):
        raise RuntimeError(f"Invalid vehicle pistol animation: {name}")
cross = unreal.load_asset(shared_clip + "Switch_Driver_To_Passenger")
if not cross or cross.get_editor_property("skeleton") != target_skeleton:
    raise RuntimeError("Missing carjacking seat transfer")
for side, suffix in (("Driver", ""), ("Passenger", "_Passenger")):
    stem = shared_clip + "Jack_Vehicle" + suffix
    attacker, victim = [unreal.load_asset(stem + role) for role in ("_Attacker", "_Victim")]
    if (any(not seq or seq.get_editor_property("skeleton") != target_skeleton for seq in (attacker, victim))
            or abs(attacker.get_play_length() - victim.get_play_length()) > .01
            or not unreal.AnimationLibrary.does_curve_exist(attacker, "SDB_" + side + "DoorDegrees",
                                                            unreal.RawCurveTrackTypes.RCT_FLOAT)):
        raise RuntimeError(f"Invalid {side} carjacking pair or door curve")
saved_variants = {}
fleet = runpy.run_path(str(Path(__file__).resolve().parents[1] / "Vehicles" / "VehicleFleet.py"))
variants = (*vehicle_setup["VARIANTS"], *fleet["FLEET"])
for config in variants:
    name, source, mass = (config[field] for field in ("name", "source", "mass"))
    wheel_count = config.get("wheel_count", 4)
    directory = f"/Game/Vehicles/{name}"
    path = f"{directory}/BP_SDB{name}"
    blueprint = unreal.load_asset(path)
    if (not blueprint or library.get_blueprint_parent_class(blueprint) != unreal.SDBDrivableVehicle.static_class() or
            not library.compile_blueprint(blueprint)):
        raise RuntimeError(f"Invalid vehicle Blueprint: {path}")
    cls = unreal.EditorAssetLibrary.load_blueprint_class(path)
    matches = [actor for actor in unreal.GameplayStatics.get_all_actors_of_class(world, cls)
               if actor.actor_has_tag("SDB.Drivable" + name)]
    if len(matches) != 1:
        raise RuntimeError(f"Expected one saved {name} in the integration level.")
    variant = matches[0]
    mesh = variant.get_component_by_class(unreal.SkeletalMeshComponent)
    chassis = mesh.get_editor_property("skeletal_mesh_asset")
    source_class = unreal.EditorAssetLibrary.load_blueprint_class(f"/Game/Vehicles/CitySampleVehicles/{source}/BP_{source}")
    source_mesh = unreal.get_default_object(source_class).get_component_by_class(unreal.SkeletalMeshComponent)
    movement = variant.get_component_by_class(unreal.ChaosWheeledVehicleMovementComponent)
    wheel_setups = movement.get_editor_property("wheel_setups")
    if (not chassis or chassis != source_mesh.get_editor_property("skeletal_mesh_asset") or
            mesh.get_editor_property("anim_class") != source_mesh.get_editor_property("anim_class") or
            movement.get_editor_property("mass") != mass or len(wheel_setups) != wheel_count or
            any(not wheel.get_editor_property("wheel_class") or
                mesh.get_bone_index(wheel.get_editor_property("bone_name")) < 0 for wheel in wheel_setups)):
        raise RuntimeError(f"Invalid chassis, mass or wheel setup: {path}")
    check_roll_wheels(name, wheel_setups, directory)
    center = movement.get_editor_property("center_of_mass_override")
    if (not movement.get_editor_property("enable_center_of_mass_override") or
            (center - unreal.Vector(*config["center"])).length() > 0.01):
        raise RuntimeError(f"Incorrect saved center of mass: {path}")
    parts = {part.get_name(): part for part in variant.get_components_by_class(unreal.StaticMeshComponent)}
    required_parts = visual_names - {"SM_Brake_Pad_L", "SM_Brake_Pad_R"}
    if wheel_count == 6:
        required_parts |= {"SM_Wheel_Axel3_L", "SM_Wheel_Axel3_R"}
    for part_name in sorted(required_parts):
        part = parts.get(part_name)
        if (not part or not part.get_editor_property("static_mesh") or not part.get_editor_property("visible") or
                part.get_editor_property("hidden_in_game")):
            raise RuntimeError(f"{name}: missing visible {part_name}")
    for seat, side in (("Driver", -1), ("Passenger", 1)):
        if config.get("bus"):
            side = 1
        door = parts[seat + "FrontDoor"]
        glass = parts[seat + "FrontDoorGlass"]
        if (door.get_attach_parent() != mesh or glass.get_attach_parent() != door or
                door.get_editor_property("relative_location").y * side < 60):
            raise RuntimeError(f"{name}: invalid {seat.lower()} hinge")
    for field in ("enter_animation", "drive_animation", "exit_animation", "passenger_enter_animation",
                  "passenger_idle_animation", "passenger_exit_animation", "jump_exit_animation"):
        clip = variant.get_editor_property(field)
        if config.get("bus") and field == "jump_exit_animation" and clip is None:
            continue
        if (not clip or not clip.get_path_name().startswith(directory + "/Animations/") or
                clip.get_editor_property("skeleton") != target_skeleton or clip.get_editor_property("enable_root_motion")):
            raise RuntimeError(f"{name}: invalid {field}")
    for field in ("face_down_get_up", "face_up_get_up"):
        if not variant.get_editor_property(field) or variant.get_editor_property(field) != vehicle.get_editor_property(field):
            raise RuntimeError(f"{name}: missing shared {field}")
    damage_profiles = variant.get_components_by_class(unreal.SDBVehicleDamageComponent)
    if len(damage_profiles) != 1:
        raise RuntimeError(f"{name}: expected one saved damage component")
    damage = damage_profiles[0]
    for field in ("warning_effect", "engine_flame_effect", "explosion_effect", "scorched_paint", "blast_radius",
                  "vehicle_chain_radius", "vehicle_blast_damage", "shot_damage_multiplier", "explosion_delay",
                  "engine_smoke_duration", "blast_damage", "occupant_blast_damage"):
        if damage.get_editor_property(field) != sedan_damage.get_editor_property(field):
            raise RuntimeError(f"{name}: {field} differs from the shared damage setup")
    profiles = {str(profile.get_editor_property("mesh_component")): profile
                for profile in damage.get_editor_property("visuals")}
    body_parts = ("SM_Frame", "DamageFrontBody", "SM_All_Trans", "DamageFrontGlass", "DriverFrontDoor",
                  "DriverFrontDoorGlass", "PassengerFrontDoor", "PassengerFrontDoorGlass")
    for part_name in body_parts:
        profile = profiles.get(part_name)
        if (not profile or not parts.get(part_name) or
                not all(profile.get_editor_property(stage) for stage in ("dented_mesh", "crushed_mesh", "wreck_mesh"))):
            raise RuntimeError(f"{name}: missing damage meshes for {part_name}")
        if part_name.endswith("DoorGlass"):
            for stage in ("crushed_mesh", "wreck_mesh"):
                glass_slots = profile.get_editor_property(stage).get_editor_property("static_materials")
                if not glass_slots or any(not slot.get_editor_property("material_interface").get_name().endswith("_Fractured")
                                          for slot in glass_slots):
                    raise RuntimeError(f"{name}: missing cracked glass on {part_name}")
    wheels = {part_name for part_name in parts if part_name.startswith("SM_Wheel_")}
    if len(wheels) != wheel_count or len(profiles) != len(body_parts) + wheel_count or any(
            not profiles.get(wheel) or not profiles[wheel].get_editor_property("tire_hit_mesh") or
            not profiles[wheel].get_editor_property("wreck_mesh") for wheel in wheels):
        raise RuntimeError(f"{name}: missing tire hit or wreck meshes")
    saved_variants[name] = {"source": source, "mass_kg": mass, "wheel_count": len(wheel_setups)}
    if window_runtime_loaded:
        saved_variants[name]["window_count"] = saved_window_count(damage, parts, name)
    saved_variants[name]["center_of_mass_cm"] = [center.x, center.y, center.z]

tractor, = (actor for actor in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.SDBDrivableVehicle)
            if actor.actor_has_tag("SDB.DrivableTractorTruck"))
trailer_class = unreal.EditorAssetLibrary.load_blueprint_class(fleet["TRAILER_SOURCE"])
trailer, = (actor for actor in unreal.GameplayStatics.get_all_actors_of_class(world, trailer_class)
            if actor.actor_has_tag(fleet["TRAILER_TAG"]))
hitch, = (actor for actor in unreal.GameplayStatics.get_all_actors_of_class(world, unreal.PhysicsConstraintActor)
          if actor.actor_has_tag(fleet["HITCH_TAG"]))
joint = hitch.get_component_by_class(unreal.PhysicsConstraintComponent)
if (joint.get_editor_property("constraint_actor1") != tractor or
        joint.get_editor_property("constraint_actor2") != trailer or trailer.get_attach_parent_actor()):
    raise RuntimeError("The fifth wheel must connect the tractor to an independent trailer.")
trailer_movement = trailer.get_component_by_class(unreal.ChaosWheeledVehicleMovementComponent)
if len(trailer_movement.get_editor_property("wheel_setups")) != 6:
    raise RuntimeError("The saved trailer does not have six Chaos wheels.")
saved_variants["TractorTrailer"] = {"wheel_count": 6, "tow_vehicle": tractor.get_actor_label()}
for field in ("enter_animation", "drive_animation", "exit_animation",
              "passenger_enter_animation", "passenger_idle_animation", "passenger_exit_animation"):
    clip = vehicle.get_editor_property(field)
    if not clip:
        raise RuntimeError(f"The sedan's {field} is missing from the saved vehicle.")
    if clip.get_editor_property("skeleton") != target_skeleton or clip.get_editor_property("enable_root_motion"):
        raise RuntimeError(f"The sedan's {field} is not a compatible vehicle-space GASP animation: {clip.get_path_name()}")
jump = unreal.load_asset("/Game/Vehicles/Shared/Animations/SDB_AS_Jump_from_the_Car")
if (not jump or jump.get_editor_property("skeleton") != target_skeleton or
        jump.get_editor_property("enable_root_motion") or
        not unreal.AnimationLibrary.does_curve_exist(jump, "SDB_DriverDoorDegrees", unreal.RawCurveTrackTypes.RCT_FLOAT)):
    raise RuntimeError("The sedan's jump animation is missing its GASP skeleton or door curve.")
jump_runtime_loaded = hasattr(unreal.SDBVehicleDriverState, "JUMPING_OUT")
if jump_runtime_loaded and vehicle.get_editor_property("jump_exit_animation") != jump:
    raise RuntimeError("The sedan does not reference the fitted jump exit animation.")
ragdoll_runtime_loaded = hasattr(unreal.SDBVehicleDriverState, "GETTING_UP")
for property_name, suffix in (("face_down_get_up", "F"), ("face_up_get_up", "B")):
    path = "/Game/Characters/UEFN_Mannequin/Animations/Ragdoll/AM_M_ragdoll_getup_stand_" + suffix
    get_up = unreal.load_asset(path)
    if (not isinstance(get_up, unreal.AnimMontage) or get_up.get_editor_property("skeleton") != target_skeleton or
            [str(track.get_editor_property("slot_name")) for track in get_up.get_editor_property("slot_anim_tracks")] != ["DefaultSlot"]):
        raise RuntimeError(f"Invalid GASP recovery montage: {path}")
    if ragdoll_runtime_loaded and vehicle.get_editor_property(property_name) != get_up:
        raise RuntimeError(f"The sedan does not reference the GASP recovery montage for {property_name}.")
mannequin = unreal.load_asset("/Game/Characters/UEFN_Mannequin/Meshes/SKM_UEFN_Mannequin")
if not mannequin or not mannequin.get_editor_property("physics_asset"):
    raise RuntimeError("The GASP mannequin is missing its ragdoll physics asset.")
for definition in definitions:
    for field in ("idle_animation", "aim_animation", "equip_animation", "fire_animation", "reload_animation"):
        sequence = definition.get_editor_property(field)
        if not sequence or sequence.get_editor_property("skeleton") != target_skeleton:
            raise RuntimeError(f"Invalid retargeted sequence: {definition.get_name()}.{field}")
        if sequence.get_editor_property("enable_root_motion"):
            raise RuntimeError("Upper-body weapon sequences must not provide root motion.")
    if definition.get_editor_property("fire_animation").get_editor_property("additive_anim_type") != unreal.AdditiveAnimationType.AAT_ROTATION_OFFSET_MESH_SPACE:
        raise RuntimeError("Weapon fire must retain mesh-space additive animation data.")
for definition, model_name in ((definitions[0], "SK_SDB_PolicePistol"), (definitions[1], "SK_SDB_AR4"),
                               (definitions[2], "SK_SDB_Model12")):
    model = definition.get_editor_property("weapon_mesh")
    model_path = f"/Game/Weapons/{definition.get_name().removeprefix('DA_')}/Meshes/{model_name}.{model_name}"
    if not model or model.get_path_name() != model_path or not model.get_editor_property("skeleton"):
        raise RuntimeError(f"{definition.get_name()} is missing its saved fitted model {model_name}.")
    materials = model.get_editor_property("materials")
    if not materials or any(not slot.get_editor_property("material_interface") for slot in materials):
        raise RuntimeError(f"{model_name} is missing a render material.")
    if model_name == "SK_SDB_PolicePistol" and any(not unreal.MaterialEditingLibrary.has_material_usage(
            slot.get_editor_property("material_interface"), unreal.MaterialUsage.MATUSAGE_SKELETAL_MESH)
            for slot in materials):
        raise RuntimeError(f"{model_name} has a finish that cannot render on its skeletal mesh.")
shotgun_mesh = unreal.new_object(unreal.SkeletalMeshComponent)
shotgun_mesh.set_skeletal_mesh_asset(definitions[2].get_editor_property("weapon_mesh"))
for marker in ("b_gun_trigger", "SDB_Muzzle", "SDB_Ejection"):
    if shotgun_mesh.get_bone_index(marker) < 0:
        raise RuntimeError(f"Model 12 is missing mount point {marker}.")
shell = unreal.load_asset("/Game/Weapons/Shotgun/Meshes/SM_SDB_Model12SpentShell")
if not shell or not unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem).get_simple_collision_count(shell):
    raise RuntimeError("Model 12 casing is missing its saved physics shape.")
targets = unreal.GameplayStatics.get_all_actors_of_class(world, unreal.SDBWeaponTarget)
for definition, clip in ((definitions[1], "SDB_MF_Rifle_Jog_Fwd"), (definitions[2], "SDB_MF_Rifle_Jog_Fwd")):
    moving = definition.get_editor_property("moving_animation")
    if not moving or moving.get_path_name() != f"/Game/Weapons/Shared/Animations/{clip}.{clip}":
        raise RuntimeError("Incorrect carry animation: " + definition.get_name())
    if moving.get_editor_property("skeleton") != target_skeleton or moving.get_editor_property("additive_anim_type") != unreal.AdditiveAnimationType.AAT_NONE:
        raise RuntimeError("Carry animation must be retargeted and exported as a full pose")
    if definition.get_editor_property("idle_animation") != moving:
        raise RuntimeError("Each long gun must use its configured carry animation at rest and during movement")
for field in ("idle_animation", "moving_animation", "aim_animation", "equip_animation", "fire_animation", "reload_animation", "relaxed_carry"):
    if definitions[1].get_editor_property(field) != definitions[2].get_editor_property(field):
        raise RuntimeError("Shotgun must share rifle motion: " + field)
if not definitions[0].get_editor_property("relaxed_carry") or definitions[0].get_editor_property("moving_animation"):
    raise RuntimeError("Pistol must preserve unarmed GASP locomotion outside aiming/firing")
cover_clip = unreal.load_asset("/Game/Weapons/Pistol/Animations/SDB_Pistol_CoverAim")
if (not isinstance(cover_clip, unreal.AnimSequence) or cover_clip.get_editor_property("skeleton") != target_skeleton
        or cover_clip.get_editor_property("enable_root_motion") or abs(cover_clip.get_play_length() - 21.1) > .01):
    raise RuntimeError("Invalid NPC pistol cover performance")
if len(targets) != 3:
    raise RuntimeError("Expected three saved weapon test targets.")
runpy.run_path(str(Path(__file__).resolve().parents[1] / "Characters" / "Check-NPCProfile.py"))
weapon_effects = runpy.run_path(str(Path(__file__).resolve().parents[1] / "Weapons" / "Setup-WeaponEffects.py"))["check_assets"]()

project_directory = Path(unreal.Paths.project_dir()).resolve()
report_path = project_directory.parent / ".setup" / "EditorCheck.json"
report_path.parent.mkdir(parents=True, exist_ok=True)
report_path.write_text(
    json.dumps(
        {
            "engine_version": engine_version,
            "project_directory": str(project_directory),
            "editor_python": True,
            "default_map_registered": map_registered,
            "project_integration_map": integration_map,
            "native_controller_parent": expected_parent,
            "project_blueprints_compiled": True,
            "saved_game_mode_references_valid": True,
            "saved_level_game_mode_valid": True,
            "saved_sedan_collision_and_steering_valid": True,
            "saved_sedan_damage_references_valid": True,
            "saved_sedan_window_count": sedan_window_count,
            "saved_sedan_explosion_feedback_valid": True,
            "saved_walking_mesh_vehicle_response_valid": True,
            "saved_vehicle_variants": saved_variants,
            "vehicle_pedestrian_impact_runtime_loaded": impact_runtime_loaded,
            "saved_vehicle_camera_manager_valid": True,
            "saved_vehicle_camera_heading_follow_valid": True,
            "saved_vehicle_jump_clip_valid": True,
            "vehicle_jump_runtime_loaded": jump_runtime_loaded,
            "saved_vehicle_get_up_montages_valid": True,
            "vehicle_ragdoll_runtime_loaded": ragdoll_runtime_loaded,
            "weapon_definitions_and_retargeted_sequences_valid": True,
            "npc_pistol_cover_clip": cover_clip.get_path_name(),
            "weapon_overlay_and_hud_references_valid": True,
            "reticle_and_hit_marker_valid": True,
            "weapon_effect_assets": weapon_effects,
            "weapon_test_targets": len(targets),
            "single_player_navigation_and_controller_valid": True,
            "enemy_spawn_markers": len(enemy_starts),
            "rifle_enemy_spawn_markers": len(rifle_enemy_starts),
            "gameplay_tested": False,
        },
        indent=2,
    ),
    encoding="utf-8",
)
unreal.log(f"SDB_EDITOR_CHECK_PASSED: {report_path}")
