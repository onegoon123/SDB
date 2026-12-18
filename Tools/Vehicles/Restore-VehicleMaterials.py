"""Restore City Sample section materials on the existing generated vehicle meshes."""

import json
import runpy
from pathlib import Path

import unreal as u


TOOLS = Path(__file__).resolve().parent
FLEET = runpy.run_path(str(TOOLS / "Setup-FleetDamage.py"))
DAMAGE = FLEET["DAMAGE"]
DOORS = DAMAGE["DOORS"]
VARIANTS = FLEET["VARIANTS"]
SETUP = DAMAGE["SETUP"]
REPORT = TOOLS.parent.parent / ".setup" / "VehicleMaterialRepair.json"
PROFILE_FIELDS = ("dented_mesh", "crushed_mesh", "wreck_mesh")
PROFILE_PROPERTIES = ("region", "mesh_component", *PROFILE_FIELDS, "tire_hit_mesh", "scorch_material_slots")


def materials_for_part(source, split, replace=None):
    mesh = DAMAGE["read_mesh"](source)
    if split:
        DAMAGE["cut_half"](mesh, split, minimum_triangles=1)
    materials = DOORS["section_materials"](source)
    if replace:
        materials = [replace(material) for material in materials]
    _, compact = u.GeometryScript_Materials.compact_material_i_ds(mesh, materials)
    return list(compact)


def material_path(material):
    return material.get_path_name() if material else None


def restore_scorch_slots(blueprint, damage, sedan, verify):
    profiles = [{field: profile.get_editor_property(field) for field in PROFILE_PROPERTIES}
                for profile in damage.get_editor_property("visuals")]
    changed = False
    for profile in profiles:
        name = str(profile["mesh_component"])
        material_slots = DAMAGE["mesh_materials"](profile["wreck_mesh"])
        parents = [DAMAGE["material_parent_name"](material) for material in material_slots]
        if name in ("SM_All_Trans", "DamageFrontGlass"):
            scorch = [index for index, parent in enumerate(parents) if parent.startswith("m_veh_glass")
                      and (sedan or not FLEET["is_window"](material_slots[index]))]
        elif sedan and (name in ("SM_Frame", "DamageFrontBody") or name.endswith("FrontDoor")):
            scorch = [index for index, parent in enumerate(parents) if parent in ("m_veh_carpaint", "m_veh_light")]
        else:
            continue
        if scorch != list(profile["scorch_material_slots"]):
            if verify:
                raise RuntimeError(f"{blueprint.get_name()}: wrong soot slots on {name}")
            profile["scorch_material_slots"] = scorch
            changed = True
    if changed:
        damage.set_editor_property("visuals", [u.SDBVehicleDamageVisual(**profile) for profile in profiles])
        if not u.BlueprintEditorLibrary.compile_blueprint(blueprint):
            raise RuntimeError(f"Could not compile {blueprint.get_name()}")
        component, _ = FLEET["subobjects"](blueprint)
        restore_scorch_slots(blueprint, component("VehicleDamage"), sedan, verify=True)
        SETUP["save"](blueprint)


def restore_blueprint(blueprint, config, report, verify):
    component, _ = FLEET["subobjects"](blueprint)
    sedan = config is None
    vendor_path = SETUP["CITY_SEDAN"] if sedan else VARIANTS["model_path"](config)
    vendor, _ = FLEET["subobjects"](SETUP["required"](vendor_path))
    action = "verify" if verify else "restore"
    steps = (("SM_Frame", "Body", False), ("SM_All_Trans", "Glass", True))
    parts = {}
    for name, suffix, glass in steps:
        source = vendor(name)
        if sedan:
            body, left, right = DOORS["split_mesh"](source, name, suffix, not glass, material_action=action)
        else:
            directory = VARIANTS["variant_path"](config).rsplit("/", 1)[0] + "/Doors/"
            if config.get("bus"):
                pivots = {side: u.Vector(*coords) for side, coords in zip(("Driver", "Passenger"), config["pivots"])}
            else:
                x, y, z = config["hinge"]
                pivots = {"Driver": u.Vector(x, -y, z), "Passenger": u.Vector(x, y, z)}
            body, left, right = VARIANTS["split_variant_doors"](
                config, directory, pivots, source, name, suffix, not glass, material_action=action)
        parts[name] = body
        for side, mesh in (("Driver", left), ("Passenger", right)):
            parts[side + "FrontDoor" + ("Glass" if glass else "")] = mesh

    def restore(mesh, materials):
        if DAMAGE["mesh_materials"](mesh) != materials:
            if verify:
                raise RuntimeError(f"Incorrect section materials saved on {mesh.get_path_name()}")
            DOORS["restore_mesh_materials"](mesh, materials)
            report["changed"] += 1
        report["checked"] += 1
        return [material_path(material) for material in materials]

    fleet_cracked = SETUP["required"](DAMAGE["CRACKED_GLASS"])
    sedan_cracked = {name: SETUP["required"](DAMAGE["SEDAN_GLASS"] + suffix)
                     for name, suffix in (("m_veh_windshield", "0_Fractured"), ("m_veh_window", "2_Fractured"))} if sedan else {}
    damage = component("VehicleDamage")
    profiles = damage.get_editor_property("visuals")
    for profile in profiles:
        name = str(profile.get_editor_property("mesh_component"))
        if name.startswith("SM_Wheel_"):
            # Intact wheels already reference the original City Sample mesh and its slot order.
            wheel, source_wheel = component(name), vendor(name)
            if (wheel.get_editor_property("static_mesh") != source_wheel.get_editor_property("static_mesh") or
                    list(wheel.get_materials()) != list(source_wheel.get_materials())):
                raise RuntimeError(f"{blueprint.get_name()}: unexpected wheel mesh or materials on {name}")
            continue
        split = None
        base_name = name
        if name in ("DamageFrontBody", "DamageFrontGlass"):
            split = "Front"
            base_name = "SM_Frame" if name == "DamageFrontBody" else "SM_All_Trans"
        elif name in ("SM_Frame", "SM_All_Trans"):
            split = "Rear"
        glass = base_name.endswith("Glass") or base_name == "SM_All_Trans"
        source = parts[base_name]
        intact = materials_for_part(source, split)
        cracked = intact
        if split:
            report["intact"][name] = restore(component(name).get_editor_property("static_mesh"), intact)
        if glass and split:
            if sedan:
                # The sedan keeps clear glass through the crushed stage and uses body-colored fracture variants on the wreck.
                replace = lambda material: sedan_cracked.get(DAMAGE["material_parent_name"](material), material)
            else:
                replace = lambda material: fleet_cracked if FLEET["is_window"](material) else material
            cracked = materials_for_part(source, split, replace)
        elif glass:
            cracked = [fleet_cracked] * len(intact)

        for index, field in enumerate(PROFILE_FIELDS):
            mesh = profile.get_editor_property(field)
            if not mesh:
                continue
            use_cracked = glass and index > 0 and (not sedan or not split or index == 2)
            restore(mesh, cracked if use_cracked else intact)

    restore_scorch_slots(blueprint, damage, sedan, verify)


def run(verify=False):
    if u.get_editor_subsystem(u.UnrealEditorSubsystem).get_game_world():
        raise RuntimeError("Stop PIE before restoring vehicle materials")
    if not verify and any(package.get_name().startswith("/Game/Vehicles/")
                          for package in u.EditorLoadingAndSavingUtils.get_dirty_content_packages()):
        raise RuntimeError("Save existing vehicle asset edits before repairing their materials")
    result = {}
    for config in (None, *VARIANTS["VARIANTS"], *FLEET["DATA"]["FLEET"]):
        path = VARIANTS["variant_path"](config) if config else SETUP["VEHICLE"]
        report = {"checked": 0, "changed": 0, "intact": {}}
        restore_blueprint(SETUP["required"](path), config, report, verify)
        result[Path(path).name] = report
        u.log(f"SDB_VEHICLE_MATERIALS {'verified' if verify else 'restored'} {Path(path).name}: {report['checked']} meshes, {report['changed']} changes")
    REPORT.parent.mkdir(exist_ok=True)
    output = REPORT.with_name("VehicleMaterialVerify.json") if verify else REPORT
    output.write_text(json.dumps(result, indent=2), encoding="utf-8")


if __name__ == "__main__":
    run()
