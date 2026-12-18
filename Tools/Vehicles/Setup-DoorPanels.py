"""Rebuild front door skins, trim, chassis halves and their damage stages in place."""
from pathlib import Path
import runpy
import unreal as u

TOOLS = Path(__file__).resolve().parent
FLEET = runpy.run_path(str(TOOLS / "Setup-FleetDamage.py"))
VARIANTS = FLEET["VARIANTS"]
DAMAGE = FLEET["DAMAGE"]
WINDOWS = runpy.run_path(str(TOOLS / "Setup-VehicleWindows.py"))
REGION = FLEET["REGION"]
CONFIGS = {c["name"]: c for c in FLEET["DATA"]["FLEET"]}
MODELS = ("CompactVan", "Hatchback", "Coupe")


def replace(mesh, name, materials, output, material_action=None):
    asset = FLEET["SETUP"]["required"](output + name)
    _, slots = u.GeometryScript_Materials.compact_material_i_ds(mesh, materials)
    options = u.GeometryScriptCopyMeshToAssetOptions(
        replace_materials=True, new_materials=list(slots), enable_recompute_tangents=True, emit_transaction=False)
    count = mesh.get_triangle_count()
    _, outcome = u.GeometryScript_AssetUtils.copy_mesh_to_static_mesh(
        mesh, asset, options, u.GeometryScriptMeshWriteLOD(lod_index=0))
    if not count or outcome != u.GeometryScriptOutcomePins.SUCCESS:
        raise RuntimeError(asset.get_path_name())
    if DAMAGE["mesh_materials"](asset) != list(slots):
        raise RuntimeError("Material mismatch on " + asset.get_path_name())
    FLEET["SETUP"]["save"](asset)
    mesh.reset()
    return asset


def rebuild(name):
    cfg = CONFIGS[name]
    folder = f"/Game/Vehicles/{name}/"
    bp = u.load_asset(folder + "BP_SDB" + name)
    part, _ = FLEET["subobjects"](bp)
    x, y, z = cfg["hinge"]
    pivots = {"Driver": u.Vector(x, -y, z), "Passenger": u.Vector(x, y, z)}
    base, left, right = VARIANTS["split_variant_doors"](
        cfg, folder + "Doors/", pivots, part("SM_Frame"), "SM_Frame", "Body", True, writer=replace)
    output = folder + "Damage/"
    scale = max(.8, min(1.5, cfg["extent"][0] / 245))
    for label, source, region, half, side, depths in (
        ("FrontBody", base, REGION.FRONT, "Front", 0, (14, 34, 62)),
        ("RearBody", base, REGION.REAR, "Rear", 0, (13, 31, 46)),
        ("DriverFrontDoor", left, REGION.DRIVER_SIDE, None, -1, (8, 18, 29)),
        ("PassengerFrontDoor", right, REGION.PASSENGER_SIDE, None, 1, (8, 18, 29)),
    ):
        materials = VARIANTS["DOORS"]["section_materials"](source)
        for stage, depth in zip(("Intact", "Dented", "Crushed", "Wreck"), (0, *depths)):
            if not half and not depth:
                continue
            mesh = DAMAGE["read_mesh"](source)
            if half:
                DAMAGE["cut_half"](mesh, half, minimum_triangles=1)
            if depth:
                FLEET["deform"](mesh, region, depth * (scale if half else 1), stage == "Wreck", side)
            replace(mesh, f"SM_{label}_{stage}", materials, output)
    for label, source in (("Fixed", base), ("DriverDoor", left), ("PassengerDoor", right)):
        replace(WINDOWS["occlusion_geometry"](source), "SM_WindowOccluder_" + label, [None], folder + "Windows/")
    VARIANTS["align_panel_hinges"](bp, cfg)
    if not u.BlueprintEditorLibrary.compile_blueprint(bp):
        raise RuntimeError(name)
    FLEET["SETUP"]["save"](bp)
    u.log("SDB_DOOR_PANELS_SAVED " + name)


def run():
    if u.get_editor_subsystem(u.UnrealEditorSubsystem).get_game_world():
        raise RuntimeError("Stop PIE first")
    if any(p.get_name().startswith("/Game/Vehicles/") for p in u.EditorLoadingAndSavingUtils.get_dirty_content_packages()):
        raise RuntimeError("Unsaved vehicle changes")
    for name in MODELS:
        rebuild(name)


if __name__ == "__main__":
    run()
