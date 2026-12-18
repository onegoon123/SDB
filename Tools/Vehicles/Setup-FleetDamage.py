"""Generate damage meshes and configure the existing Blueprint damage component on the fleet."""

import math
import runpy
from pathlib import Path

import unreal as u


TOOLS = Path(__file__).resolve().parent
VARIANTS = runpy.run_path(str(TOOLS / "Setup-VehicleVariants.py"))
DATA = runpy.run_path(str(TOOLS / "VehicleFleet.py"))
DAMAGE = runpy.run_path(str(TOOLS / "Setup-SedanDamage.py"))
SETUP = DAMAGE["SETUP"]
ASSETS = u.EditorAssetLibrary
V = u.Vector
REGION = u.SDBVehicleDamageRegion
CRACKED = DAMAGE["CRACKED_GLASS"]
FX_FIELDS = ("warning_effect", "engine_flame_effect", "explosion_effect", "explosion_visual_scale",
             "wreck_ember_effect", "wreck_smoke_effect", "wreck_effects_duration", "scorched_paint")
TUNING_FIELDS = ("disable_drive_damage", "minimum_crash_delta_kmh", "crash_damage_per_kmh", "shot_damage_multiplier",
                 "engine_smoke_duration", "explosion_delay", "blast_radius", "blast_damage", "vehicle_chain_radius",
                 "vehicle_blast_damage", "occupant_blast_damage")


def subobjects(blueprint):
    subsystem = u.get_engine_subsystem(u.SubobjectDataSubsystem)
    data = u.SubobjectDataBlueprintFunctionLibrary
    handles = {}
    for handle in subsystem.k2_gather_subobject_data_for_blueprint(blueprint):
        item = data.get_data(handle)
        component = data.get_object_for_blueprint(item, blueprint)
        name = str(data.get_variable_name(item))
        if isinstance(component, u.SkeletalMeshComponent) and component.get_name() == "VehicleMesh":
            name = "VehicleMesh"
        handles[name] = handle

    def component(name, kind=None):
        if name not in handles:
            params = u.AddNewSubobjectParams(parent_handle=handles["VehicleMesh"], new_class=kind,
                                             blueprint_context=blueprint, skip_mark_blueprint_modified=True)
            handle, reason = subsystem.add_new_subobject(params)
            if str(reason) or not subsystem.rename_subobject(handle, u.Text(name)):
                raise RuntimeError(f"Could not create {name} in {blueprint.get_name()}: {reason}")
            handles[name] = handle
        return data.get_object_for_blueprint(data.get_data(handles[name]), blueprint)

    return component, tuple(name for name in handles if name.startswith("SM_Wheel_"))


def deform(mesh, region, depth, wreck, side_sign):
    u.GeometryScript_MeshRepair.compact_mesh(mesh)
    _, vectors, gaps = mesh.get_all_vertex_positions(False)
    if gaps:
        raise RuntimeError("Fleet damage needs compact vertex IDs")
    points = u.GeometryScript_List.convert_vector_list_to_array(vectors)
    box = mesh.get_mesh_bounding_box()
    size = box.max - box.min
    smooth = DAMAGE["smooth"]
    moved = 0
    for index, point in enumerate(points):
        along = (point.x - box.min.x) / max(1, size.x)
        up = (point.z - box.min.z) / max(1, size.z)
        across = (point.y - box.min.y) / max(1, size.y)
        if region in (REGION.FRONT, REGION.REAR):
            front = region == REGION.FRONT
            end = along if front else 1.0 - along
            weight = smooth((end - 0.40) / 0.60) * (1.0 - 0.55 * smooth((up - 0.35) / 0.55))
            weight *= 0.84 + 0.16 * math.cos(across * math.tau * 2)
            x = depth * weight * (-1 if front else 1)
            fold = (depth * 0.78 * smooth((end - 0.62) / 0.22) * math.sin(math.pi * across) ** 2 *
                    math.exp(-((up - 0.45) / 0.22) ** 2)) if wreck and front else 0.0
            shift = V(x, 0, fold - depth * weight * 0.19)
        else:
            weight = math.sin(math.pi * along) ** 2 * (1.0 - 0.72 * smooth((up - 0.37) / 0.52))
            shift = V(0, -side_sign * depth * weight, -depth * weight * 0.12)
        if shift.length() > 0.03:
            points[index] = point + shift
            moved += 1
    if not moved:
        raise RuntimeError(f"No damaged vertices for {region}")
    mesh.set_all_mesh_vertex_positions(u.GeometryScript_List.convert_array_to_vector_list(points))
    mesh.recompute_normals(u.GeometryScriptCalculateNormalsOptions())


def damaged_mesh(base, output, label, stage, region, split=None, depth=0, glass=False, side=0):
    name = f"SM_{label}_{stage}"
    cracked = SETUP["required"](CRACKED) if glass and stage in ("Crushed", "Wreck") else None
    if ASSETS.does_asset_exist(output + name):
        asset = SETUP["required"](output + name)
        if cracked and not split:
            slots = [index for index, material in enumerate(DAMAGE["mesh_materials"](asset)) if material != cracked]
            for index in slots:
                asset.set_material(index, cracked)
            if slots:
                SETUP["save"](asset)
        return asset
    mesh = DAMAGE["read_mesh"](base)
    if split:
        DAMAGE["cut_half"](mesh, split, minimum_triangles=1)
    if depth:
        deform(mesh, region, depth, stage == "Wreck", side)
    materials = DAMAGE["DOORS"]["section_materials"](base)
    if cracked:
        materials = [cracked if not split or is_window(material) else material for material in materials]
    return DAMAGE["DOORS"]["mesh_asset"](mesh, name, materials, output=output)


def is_window(material):
    parent = DAMAGE["material_parent_name"](material)
    return "windshield" in parent or "window" in parent or "glass_clear" in parent


def build_profile(base, output, label, name, region, depths, split=None, glass=False, side=0):
    stages = {stage: damaged_mesh(base, output, label, stage, region, split, depth, glass, side)
              for stage, depth in zip(("Dented", "Crushed", "Wreck"), depths)}
    scorch_slots = [index for index, material in enumerate(DAMAGE["mesh_materials"](stages["Wreck"]))
                    if DAMAGE["material_parent_name"](material).startswith("m_veh_glass") and not is_window(material)]
    return u.SDBVehicleDamageVisual(region=region, mesh_component=name, dented_mesh=stages["Dented"],
                                    crushed_mesh=stages["Crushed"], wreck_mesh=stages["Wreck"],
                                    scorch_material_slots=scorch_slots)


def read_wheel(source, name):
    materials = DAMAGE["mesh_materials"](source)
    rubber = [index for index, material in enumerate(materials)
              if DAMAGE["material_parent_name"](material) == "m_veh_tire"]
    if len(rubber) != 1:
        raise RuntimeError(f"{source.get_name()} ({name}): expected one rubber material slot")
    return DAMAGE["read_mesh"](source, use_section_materials=False), materials, rubber[0]


def configure(config, shared):
    path = VARIANTS["variant_path"](config)
    blueprint = SETUP["required"](path)
    component, wheels = subobjects(blueprint)
    output = path.rsplit("/", 1)[0] + "/Damage/"
    chassis = path.rsplit("/", 1)[0] + "/Doors/"
    kind = config["name"]
    size = config["extent"]
    length_scale = max(0.8, min(1.5, size[0] / 245))
    visuals = []
    for root, base_name, front_name, glass in (("SM_Frame", "SM_Body", "DamageFrontBody", False),
                                               ("SM_All_Trans", "SM_Glass", "DamageFrontGlass", True)):
        original = SETUP["required"](chassis + base_name)
        rear = component(root)
        front = component(front_name, u.StaticMeshComponent.static_class())
        for transform in ("relative_location", "relative_rotation", "relative_scale3d"):
            front.set_editor_property(transform, rear.get_editor_property(transform))
        for section, mesh_component, name, region in (("Front", front, front_name, REGION.FRONT),
                                                       ("Rear", rear, root, REGION.REAR)):
            label = f"{section}{'Glass' if glass else 'Body'}"
            intact = damaged_mesh(original, output, label, "Intact", region, split=section)
            mesh_component.set_editor_property("static_mesh", intact)
            mesh_component.set_editor_property("mobility", u.ComponentMobility.MOVABLE)
            mesh_component.set_collision_profile_name("NoCollision")
            depths = tuple(depth * length_scale for depth in ((14, 34, 62) if section == "Front" else (13, 31, 46)))
            visuals.append(build_profile(original, output, label, name, region, depths, split=section, glass=glass))

    for seat, side in (("Driver", -1), ("Passenger", 1)):
        side = 1 if config.get("bus") else side
        region = REGION.DRIVER_SIDE if side < 0 else REGION.PASSENGER_SIDE
        for glass in (False, True):
            name = seat + "FrontDoor" + ("Glass" if glass else "")
            original = component(name).get_editor_property("static_mesh")
            depth = (3, 8, 14) if glass else (8, 18, 29)
            visuals.append(build_profile(original, output, name, name, region, depth, glass=glass, side=side))

    if len(wheels) != config.get("wheel_count", 4):
        raise RuntimeError(f"{kind}: wheel mesh count does not match the Chaos setup")
    for name in wheels:
        wheel = component(name).get_editor_property("static_mesh")
        options = dict(output=output.rstrip("/"), vehicle=kind, read_wheel=read_wheel)
        visuals.append(u.SDBVehicleDamageVisual(mesh_component=name,
            wreck_mesh=DAMAGE["burst_wheel_mesh"](wheel, name, **options),
            tire_hit_mesh=DAMAGE["tire_hit_mesh"](wheel, name, **options)))

    damage = component("VehicleDamage", u.SDBVehicleDamageComponent.static_class())
    damage.set_editor_property("visuals", visuals)
    for field in (*FX_FIELDS, *TUNING_FIELDS):
        damage.set_editor_property(field, shared.get_editor_property(field))
    # The bus houses its engine at the back. Cab-over trucks use the engine behind the front grille.
    x = -size[0] * 0.86 if config.get("bus") else size[0] * (0.88 if kind in ("TractorTruck", "HeavyTruck") else 0.66)
    z = 95 if config.get("bus") else config["guard_center"][2] + 23
    damage.set_editor_property("effect_offset", V(x, 0, z))
    if not u.BlueprintEditorLibrary.compile_blueprint(blueprint):
        raise RuntimeError(f"Could not compile the damage setup for {kind}")
    SETUP["save"](blueprint)
    u.log(f"SDB_FLEET_DAMAGE_SAVED {kind}: {len(visuals)} profiles")


def setup():
    if u.get_editor_subsystem(u.UnrealEditorSubsystem).get_game_world():
        raise RuntimeError("Stop PIE before configuring the vehicle fleet")
    sedan, _ = subobjects(SETUP["required"](SETUP["VEHICLE"]))
    shared = sedan("VehicleDamage")
    for config in (*VARIANTS["VARIANTS"], *DATA["FLEET"]):
        configure(config, shared)


if __name__ == "__main__":
    setup()
