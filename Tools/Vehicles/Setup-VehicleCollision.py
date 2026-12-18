"""Bake each vehicle's simple Chaos shapes for pawn-only queries. Run outside PIE."""
from pathlib import Path
import runpy
import unreal as u

TOOLS = Path(__file__).resolve().parent
FLEET = runpy.run_path(str(TOOLS / "Setup-FleetDamage.py"))
TRAVERSAL = runpy.run_path(str(TOOLS / "Setup-VehicleTraversal.py"))
COLLISION = u.GeometryScript_Collision
ASSETS = u.EditorAssetLibrary
LIB = u.BlueprintEditorLibrary
NAME = "WalkingHull"
NAMES = ["Sedan"] + [c["name"] for c in (*FLEET["VARIANTS"]["VARIANTS"], *FLEET["DATA"]["FLEET"])]


def bake(name, chassis):
    # The vendor physics assets already have a low-cost, chassis-local body.
    # Copy only its simple shapes. A separate query body avoids pushing Chaos.
    shapes = COLLISION.get_simple_collision_from_component(chassis)
    count = COLLISION.get_simple_collision_shape_count(shapes)
    if not 1 <= count <= 4:
        raise RuntimeError(f"{name}: unexpected number of chassis primitives: {count}")
    path = f"/Game/Vehicles/{name}/Collision/SM_{name}_WalkingHull"
    if ASSETS.does_asset_exist(path):
        asset = u.load_asset(path)
        if COLLISION.get_simple_collision_from_static_mesh(asset).export_text() == shapes.export_text():
            return asset
    else:
        mesh = u.new_object(u.DynamicMesh)
        u.GeometryScript_Primitives.append_simple_collision_shapes(
            mesh, u.GeometryScriptPrimitiveOptions(), u.Transform(), shapes,
            u.GeometryScriptSimpleCollisionTriangulationOptions())
        assert mesh.get_triangle_count() > 0
        options = u.GeometryScriptCreateNewStaticMeshAssetOptions(
            enable_collision=True, collision_mode=u.CollisionTraceFlag.CTF_USE_SIMPLE_AS_COMPLEX)
        asset, result = u.GeometryScript_NewAssetUtils.create_new_static_mesh_asset_from_mesh(mesh, path, options)
        if not asset or result != u.GeometryScriptOutcomePins.SUCCESS:
            raise RuntimeError(path)
    COLLISION.set_simple_collision_of_static_mesh(shapes, asset, u.GeometryScriptSetSimpleCollisionOptions())
    assert COLLISION.get_simple_collision_shape_count(COLLISION.get_simple_collision_from_static_mesh(asset)) == count
    FLEET["SETUP"]["save"](asset)
    return asset


def install(name):
    bp = u.load_asset(f"/Game/Vehicles/{name}/BP_SDB{name}")
    part, _ = FLEET["subobjects"](bp)
    asset = bake(name, part("VehicleMesh"))
    hull = part(NAME, u.StaticMeshComponent.static_class())
    hull.modify()
    hull.set_editor_property("static_mesh", asset)
    hull.set_editor_property("mobility", u.ComponentMobility.MOVABLE)
    for key in ("visible", "cast_shadow", "generate_overlap_events", "can_ever_affect_navigation",
                "affect_distance_field_lighting", "affect_dynamic_indirect_lighting"):
        hull.set_editor_property(key, False)
    hull.set_editor_property("hidden_in_game", True)
    hull.set_collision_object_type(u.CollisionChannel.ECC_VEHICLE)
    hull.set_collision_enabled(u.CollisionEnabled.QUERY_ONLY)
    hull.set_collision_response_to_all_channels(u.CollisionResponseType.ECR_IGNORE)
    hull.set_collision_response_to_channel(u.CollisionChannel.ECC_PAWN, u.CollisionResponseType.ECR_BLOCK)
    # Retain the box dimensions used by the native high-speed impact sweep.
    guard = part("PedestrianCollision")
    guard.modify()
    guard.set_collision_enabled(u.CollisionEnabled.NO_COLLISION)
    guard.set_collision_response_to_all_channels(u.CollisionResponseType.ECR_IGNORE)
    TRAVERSAL["compile_and_save"](bp)
    u.log("SDB_WALKING_HULL_SAVED " + name)


def run():
    if u.get_editor_subsystem(u.UnrealEditorSubsystem).get_game_world():
        raise RuntimeError("Stop PIE first")
    if any(p.get_name().startswith("/Game/Vehicles/") for p in u.EditorLoadingAndSavingUtils.get_dirty_content_packages()):
        raise RuntimeError("Unsaved vehicle changes")
    for name in NAMES:
        install(name)
    TRAVERSAL["install_classes"]()


if __name__ == "__main__":
    run()
