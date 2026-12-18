"""Assemble the rest of the City Sample fleet in the SDB integration level."""

import runpy
import sys
from pathlib import Path

import unreal as u


TOOLS_DIR = Path(__file__).resolve().parent
VARIANTS = runpy.run_path(str(TOOLS_DIR / "Setup-VehicleVariants.py"))
FLEET = runpy.run_path(str(TOOLS_DIR / "VehicleFleet.py"))
MAP = VARIANTS["SETUP"]["MAP"]


def editor_world():
    level = u.get_editor_subsystem(u.LevelEditorSubsystem)
    editors = u.get_editor_subsystem(u.UnrealEditorSubsystem)
    if level.is_in_play_in_editor() or u.EditorLoadingAndSavingUtils.get_dirty_map_packages():
        raise RuntimeError("Run outside PIE with a saved map.")
    world = editors.get_editor_world()
    if not world or world.get_path_name().split(".", 1)[0] != MAP:
        world = u.EditorLoadingAndSavingUtils.load_map(MAP)
    if not world:
        raise RuntimeError("Could not open the integration map.")
    return world


def find_tag(actors, tag):
    matches = [actor for actor in actors if actor.actor_has_tag(tag)]
    if len(matches) > 1:
        raise RuntimeError(f"Expected a unique {tag} actor.")
    return matches[0] if matches else None


def trailer_coupling(actors, tractor):
    source = u.EditorAssetLibrary.load_blueprint_class(
        "/Game/Vehicles/CitySampleVehicles/vehicle08_Truck/BP_vehicle08_Truck")
    sample = actors.spawn_actor_from_class(source, u.Vector(0, 0, -5000), u.Rotator(), True)
    if not sample:
        raise RuntimeError("Could not inspect the City Sample tractor's coupling.")
    try:
        mount, = (component for component in sample.get_components_by_class(u.SceneComponent)
                  if component.get_name() == "Trailer_Hitch")
        local = u.MathLibrary.inverse_transform_location(sample.get_actor_transform(), mount.get_world_location())
        return u.MathLibrary.transform_location(tractor.get_actor_transform(), local)
    finally:
        actors.destroy_actor(sample)


def place_trailer():
    actors = u.get_editor_subsystem(u.EditorActorSubsystem)
    existing = actors.get_all_level_actors()
    tractor = find_tag(existing, "SDB.DrivableTractorTruck")
    if not tractor:
        raise RuntimeError("Place the SDB tractor before setting up the trailer.")
    mesh = tractor.get_component_by_class(u.SkeletalMeshComponent)
    trailer_tag = FLEET["TRAILER_TAG"]
    trailer_class = u.EditorAssetLibrary.load_blueprint_class(FLEET["TRAILER_SOURCE"])
    trailer = find_tag(existing, trailer_tag)
    hitch = find_tag(existing, FLEET["HITCH_TAG"])
    if (not trailer_class or bool(trailer) != bool(hitch) or
            (trailer and (trailer.get_class() != trailer_class or not isinstance(hitch, u.PhysicsConstraintActor)))):
        raise RuntimeError("The existing tractor trailer pair has unexpected types or a missing hitch.")
    coupling = trailer_coupling(actors, tractor)
    # The vendor trailer is authored about the tractor origin with a 16.5 cm ride-height offset.
    origin = tractor.get_actor_location() + u.Vector(0, 0, 16.5)
    heading = tractor.get_actor_rotation()
    if not trailer:
        trailer = actors.spawn_actor_from_class(trailer_class, origin, heading)
        hitch = actors.spawn_actor_from_class(u.PhysicsConstraintActor, coupling, heading)
        if not trailer or not hitch:
            raise RuntimeError("Could not place the tractor trailer and its fifth wheel.")
        trailer.set_actor_label("SDB Tractor Trailer")
        trailer.set_editor_property("tags", [u.Name(trailer_tag)])
        trailer.set_editor_property("auto_possess_player", u.AutoReceiveInput.DISABLED)
        hitch.set_actor_label("SDB Fifth Wheel")
        hitch.set_editor_property("tags", [u.Name(FLEET["HITCH_TAG"])])
    else:
        trailer.set_actor_location_and_rotation(origin, heading, False, True)
        hitch.set_actor_location_and_rotation(coupling, heading, False, True)

    constraint = hitch.get_component_by_class(u.PhysicsConstraintComponent)
    trailer_mesh = trailer.get_component_by_class(u.SkeletalMeshComponent)
    constraint.set_editor_property("constraint_actor1", tractor)
    constraint.set_editor_property("constraint_actor2", trailer)
    constraint.set_constrained_components(mesh, "None", trailer_mesh, "None")
    constraint.set_disable_collision(True)
    locked = u.LinearConstraintMotion.LCM_LOCKED
    constraint.set_linear_x_limit(locked, 0)
    constraint.set_linear_y_limit(locked, 0)
    constraint.set_linear_z_limit(locked, 0)
    limited = u.AngularConstraintMotion.ACM_LIMITED
    constraint.set_angular_swing1_limit(limited, 78)
    constraint.set_angular_swing2_limit(limited, 15)
    constraint.set_angular_twist_limit(limited, 10)


def setup():
    world = editor_world()
    VARIANTS["place_variants"](world, FLEET["FLEET"])
    place_trailer()
    if not u.get_editor_subsystem(u.LevelEditorSubsystem).save_current_level():
        raise RuntimeError("Could not save the integration fleet.")
    runpy.run_path(str(TOOLS_DIR / "Setup-VehicleCamera.py"), run_name="__main__")
    u.log("SDB_VEHICLE_FLEET_SAVED")


def setup_heavy_vehicle_balance():
    editor_world()
    configs = [variant for variant in FLEET["FLEET"] if variant["name"] in FLEET["HEAVY_VEHICLES"]]
    paths = [VARIANTS["variant_path"](variant) for variant in configs]
    dirty = {package.get_name() for package in u.EditorLoadingAndSavingUtils.get_dirty_content_packages()}
    if not dirty.isdisjoint(paths):
        raise RuntimeError("Save pending edits to the heavy vehicle Blueprints before changing their balance.")
    for variant, path in zip(configs, paths):
        blueprint = VARIANTS["required"](path)
        defaults = u.get_default_object(u.EditorAssetLibrary.load_blueprint_class(path))
        movement = defaults.get_component_by_class(u.ChaosWheeledVehicleMovementComponent)
        blueprint.modify()
        movement.modify()
        VARIANTS["set_center_of_mass"](movement, variant["center"])
        if not u.BlueprintEditorLibrary.compile_blueprint(blueprint):
            raise RuntimeError(f"Could not compile {path}")
        VARIANTS["save"](blueprint)
    u.log("SDB_HEAVY_VEHICLE_BALANCE_SAVED")


if __name__ == "__main__":
    if "--heavy-balance-only" in sys.argv:
        setup_heavy_vehicle_balance()
    else:
        setup()
