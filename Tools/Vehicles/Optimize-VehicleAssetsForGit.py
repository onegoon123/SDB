"""Run in Unreal Editor to reduce the restored vehicle assets for regular Git."""

from pathlib import Path

import unreal as u


CONTENT = Path(u.Paths.convert_relative_path_to_full(u.Paths.project_content_dir())) / "Vehicles/CitySampleVehicles"
ASSETS = "/Game/Vehicles/CitySampleVehicles/"
GITHUB_LIMIT = 100 * 1024 * 1024
TRUCK_MESH = "vehicle11_Truck/Mesh/SM_vehTruck_vehicle11_No_Wheel"

# One mip step across each UDIM grid. The limit applies to the full grid extent.
TEXTURES = {
    "vehicle08_Trailer/Texture/T_vehTruck_trailer01_Grime": 25600,
    "vehicle10_Bus/Texture/T_vehBus_vehicle10_AORM": 51200,
    "vehicle11_Truck/Texture/T_vehTruck_vehicle11_Grime": 40960,
}

def save(asset, file, before):
    if not u.EditorAssetLibrary.save_loaded_asset(asset):
        raise RuntimeError(f"Could not save {file.name}")
    size = file.stat().st_size
    if size > GITHUB_LIMIT:
        raise RuntimeError(f"{file.name} still exceeds the Git limit: {size} bytes")
    u.log(f"SDB optimized {file.name}: {before:,} -> {size:,} bytes")


def optimize_textures():
    for relative, target in TEXTURES.items():
        file = CONTENT / (relative + ".uasset")
        before = file.stat().st_size
        if before <= GITHUB_LIMIT:
            continue
        asset = u.load_asset(ASSETS + relative)
        if not isinstance(asset, u.Texture2D) or not asset.get_editor_property("virtual_texture_streaming"):
            raise RuntimeError(f"Expected virtual texture: {relative}")
        result = u.TextureAssetActionsBlueprintFns.resize_texture_source(asset, target)
        if result != u.TextureAssetActionsBlueprintReturn.SUCCESS:
            raise RuntimeError(f"Could not resize {relative}: {result}")
        save(asset, file, before)


def read_truck_source(mesh):
    dynamic = u.new_object(u.DynamicMesh)
    lod = u.GeometryScriptMeshReadLOD(lod_type=u.GeometryScriptLODType.SOURCE_MODEL, lod_index=0)
    _, result = u.GeometryScript_AssetUtils.copy_mesh_from_static_mesh(
        mesh, dynamic, u.GeometryScriptCopyMeshFromAssetOptions(), lod
    )
    if result != u.GeometryScriptOutcomePins.SUCCESS:
        raise RuntimeError(f"Could not read truck LOD 0: {result}")
    return dynamic


def island_signature(dynamic):
    # Setup-VehicleVariants selects the truck's door pieces by island index.
    _, islands = dynamic.split_mesh_by_components(None)
    if len(islands) != 2225:
        raise RuntimeError(f"Unexpected truck mesh island count: {len(islands)}")
    signature = []
    for island in islands:
        bounds = island.get_mesh_bounding_box()
        extents = tuple(round(getattr(point, axis), 3) for point in (bounds.min, bounds.max) for axis in "xyz")
        signature.append((island.get_triangle_count(), extents))
    return signature


def optimize_truck_mesh():
    file = CONTENT / (TRUCK_MESH + ".uasset")
    before = file.stat().st_size
    if before <= GITHUB_LIMIT:
        return
    mesh = u.load_asset(ASSETS + TRUCK_MESH)
    source = read_truck_source(mesh)
    expected = island_signature(source)
    options = u.GeometryScriptCopyMeshToAssetOptions(enable_recompute_tangents=True, emit_transaction=False)
    repacked, result = u.GeometryScript_AssetUtils.copy_mesh_to_static_mesh(
        source, mesh, options, u.GeometryScriptMeshWriteLOD(lod_index=0)
    )
    if result != u.GeometryScriptOutcomePins.SUCCESS:
        raise RuntimeError(f"Could not rewrite truck LOD 0: {result}")
    del repacked, source
    if island_signature(read_truck_source(mesh)) != expected:
        raise RuntimeError("Rewriting the truck mesh changed the door-splitting topology")
    save(mesh, file, before)


if __name__ == "__main__":
    optimize_textures()
    optimize_truck_mesh()
