"""Author axle-specific SDB wheel defaults, inheriting each model's City Sample wheels."""
import math
import runpy
import sys
from pathlib import Path

import unreal as u


ASSETS = u.EditorAssetLibrary
LIB = u.BlueprintEditorLibrary
TOOLS = Path(__file__).resolve().parent
# Anti-roll strength, then suspension damping ratio. Retain the original springs and wheel travel.
TUNING = {
    "Sedan": (0.85, 0.70),
    "SportSedan": (0.92, 0.68),
    "Pickup": (0.78, 0.65),
    "CompactVan": (0.78, 0.68),
    "Coupe": (0.92, 0.52),
    "SportsCar": (0.95, 0.38),
    "Hatchback": (0.92, 0.36),
    "TractorTruck": (0.88, 0.65),
    "DeliveryVan": (0.95, 0.52),
    "CityBus": (0.88, 0.58),
    "HeavyTruck": (0.74, 0.78),
    "PoliceSedan": (0.88, 0.67),
    "Taxi": (0.84, 0.68),
}


def configure_wheels(name, movement, vendor_movement, directory, *, sedan_brake=None):
    wheels = list(movement.get_editor_property("wheel_setups"))
    source = vendor_movement.get_editor_property("wheel_setups")
    bones = [str(s.get_editor_property("bone_name")) for s in source]
    if (len(bones) not in (4, 6) or
            bones != [str(s.get_editor_property("bone_name")) for s in wheels]):
        raise ValueError(f"{name}: wheel bones do not match the source layout")
    strength, damping = TUNING[name]
    fields = {"rollbar_scaling": strength, "suspension_damping_ratio": damping}
    if sedan_brake is not None:
        fields["max_brake_torque"] = sedan_brake
    changed = False
    for axle, label in enumerate(("Front", "Rear", "Axle3")[:len(wheels) // 2]):
        left, right = 2 * axle, 2 * axle + 1
        parent = source[left].get_editor_property("wheel_class")
        if (bones[left][-2:] != "_l" or bones[right] != bones[left][:-1] + "r" or
                source[right].get_editor_property("wheel_class") != parent):
            raise ValueError(f"{name}: expected matching left and right wheels on axle {axle + 1}")
        asset_name = f"CVW_SDB{name}{label}"
        path = directory + "/" + asset_name
        bp = u.load_asset(path) if ASSETS.does_asset_exist(path) else None
        existing = ASSETS.load_blueprint_class(path) if bp else None
        if bp and LIB.get_blueprint_parent_class(bp) != parent:
            raise ValueError(f"{path}: unexpected parent")
        if any(wheels[i].get_editor_property("wheel_class") not in (parent, existing) for i in (left, right)):
            raise ValueError(f"{name}: unknown wheel override at {bones[left]}")
        if not bp:
            factory = u.BlueprintFactory()
            factory.set_editor_property("parent_class", parent)
            bp = u.AssetToolsHelpers.get_asset_tools().create_asset(asset_name, directory, u.Blueprint, factory)
            if not bp:
                raise RuntimeError(f"Could not create {path}")
        defaults = u.get_default_object(ASSETS.load_blueprint_class(path))
        if not existing or any(not math.isclose(defaults.get_editor_property(k), v, abs_tol=1e-5)
                               for k, v in fields.items()):
            defaults.modify()
            for key, value in fields.items():
                defaults.set_editor_property(key, value)
            if not LIB.compile_blueprint(bp) or not ASSETS.save_loaded_asset(bp, False):
                raise RuntimeError(f"Could not compile and save {path}")
        cls = ASSETS.load_blueprint_class(path)
        for i in (left, right):
            if wheels[i].get_editor_property("wheel_class") != cls:
                wheels[i].set_editor_property("wheel_class", cls)
                changed = True
    if changed:
        movement.modify()
        movement.set_editor_property("wheel_setups", wheels)
    return changed


def apply():
    variants = runpy.run_path(str(TOOLS / "Setup-VehicleVariants.py"))
    sedan = variants["SETUP"]
    fleet = runpy.run_path(str(TOOLS / "VehicleFleet.py"))["FLEET"]
    targets = [("Sedan", sedan["VEHICLE"], sedan["CITY_SEDAN"], sedan["SEDAN_CENTER_CM"])]
    targets.extend((v["name"], variants["variant_path"](v), variants["model_path"](v), v["center"])
                   for v in (*variants["VARIANTS"], *fleet))
    selected = {arg.partition("=")[2] for arg in sys.argv if arg.startswith("--vehicle=")}
    if selected - TUNING.keys():
        raise ValueError(f"Unknown vehicle: {selected - TUNING.keys()}")
    if u.get_editor_subsystem(u.LevelEditorSubsystem).is_in_play_in_editor():
        raise RuntimeError("Stop PIE before updating wheel classes")
    dirty = {p.get_name() for p in u.EditorLoadingAndSavingUtils.get_dirty_content_packages()}
    for name, path, source, center in targets:
        if selected and name not in selected:
            continue
        directory = path.rsplit("/", 1)[0]
        if path in dirty or any(p.startswith(directory + "/CVW_SDB" + name) for p in dirty):
            raise RuntimeError(f"Save pending handling edits for {name} first")
        bp = u.load_asset(path)
        movement = u.get_default_object(ASSETS.load_blueprint_class(path)).get_component_by_class(u.ChaosWheeledVehicleMovementComponent)
        vendor = u.get_default_object(ASSETS.load_blueprint_class(source))
        wheels_changed = configure_wheels(
            name, movement, vendor.get_component_by_class(u.ChaosWheeledVehicleMovementComponent),
            directory, sedan_brake=sedan["SEDAN_BRAKE_TORQUE_NM"] if name == "Sedan" else None)
        center_changed = (not movement.get_editor_property("enable_center_of_mass_override") or
                          (movement.get_editor_property("center_of_mass_override") - u.Vector(*center)).length() > 0.01)
        if center_changed:
            movement.modify()
            variants["set_center_of_mass"](movement, center)
        if wheels_changed or center_changed:
            if not LIB.compile_blueprint(bp) or not ASSETS.save_loaded_asset(bp, False):
                raise RuntimeError(f"Could not save {path}")
        u.log("SDB_ROLL_CONFIGURED " + name)


if __name__ == "__main__":
    apply()
