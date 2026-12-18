"""Bake transparent side views from the equipped SDB meshes in the Unreal Editor."""
from pathlib import Path
import struct
import zlib
import unreal as u

root = Path(__file__).resolve().parents[2]
source = root / "Game/SourceArt/HUD"
source.mkdir(parents=True, exist_ok=True)
actors = u.get_editor_subsystem(u.EditorActorSubsystem)
world = u.get_editor_subsystem(u.UnrealEditorSubsystem).get_editor_world()
render = u.RenderingLibrary
width, height = 512, 256


def png_chunk(kind, data):
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))


def capture(mesh, path):
    origin = u.Vector(0, 0, 15000)
    bounds = mesh.get_bounds()
    center, extent = origin + bounds.origin, bounds.box_extent
    spawned = []
    target = render.create_render_target2d(world, width, height, u.TextureRenderTargetFormat.RTF_RGBA16F)
    try:
        model = actors.spawn_actor_from_class(u.SkeletalMeshActor, origin, transient=True)
        spawned.append(model)
        component = model.get_component_by_class(u.SkeletalMeshComponent)
        component.set_skeletal_mesh_asset(mesh)
        component.set_forced_lod(1)
        camera = actors.spawn_actor_from_class(u.SceneCapture2D, center + u.Vector(0, 300, 0),
                                               u.Rotator(yaw=-90), transient=True)
        spawned.append(camera)
        view = camera.get_component_by_class(u.SceneCaptureComponent2D)
        view.set_editor_property("capture_every_frame", False)
        view.set_editor_property("capture_on_movement", False)
        view.set_editor_property("projection_type", u.CameraProjectionMode.ORTHOGRAPHIC)
        view.set_editor_property("ortho_width", 2.12 * max(extent.x, extent.z * width / height))
        view.set_editor_property("primitive_render_mode", u.SceneCapturePrimitiveRenderMode.PRM_USE_SHOW_ONLY_LIST)
        view.show_only_actor_components(model)
        view.set_editor_property("texture_target", target)
        view.set_editor_property("capture_source", u.SceneCaptureSource.SCS_SCENE_COLOR_HDR)
        view.set_editor_property("show_flag_settings", [
            u.EngineShowFlagsSetting(show_flag_name=flag, enabled=False)
            for flag in ("Fog", "Atmosphere", "DynamicShadows", "GlobalIllumination")])
        view.capture_scene()
        pixels = render.read_render_target_raw(world, target, False)
        view.set_editor_property("texture_target", None)
    finally:
        for actor in reversed(spawned):
            actors.destroy_actor(actor)
        render.release_render_target2d(target)

    def channel(value):
        x = max(0, value) * 18
        return round(255 * (x / (1 + x)) ** (1 / 2.2))

    # SceneColor HDR carries inverse opacity in A.
    raw = bytearray()
    filled = 0
    for i, pixel in enumerate(pixels):
        if i % width == 0:
            raw.append(0)
        if pixel.a >= .5:
            raw.extend(b"\0\0\0\0")
        else:
            filled += 1
            raw.extend((channel(pixel.r), channel(pixel.g), channel(pixel.b), 255))
    if not .02 < filled / (width * height) < .8:
        raise RuntimeError(f"Invalid alpha for {mesh.get_name()}: {filled} opaque pixels")
    header = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + png_chunk(b"IHDR", header) +
                     png_chunk(b"IDAT", zlib.compress(raw, 9)) + png_chunk(b"IEND", b""))


if u.get_editor_subsystem(u.LevelEditorSubsystem).is_in_play_in_editor():
    raise RuntimeError("Stop PIE before baking HUD textures.")
destination = "/Game/UI/Weapons"
names = ("Pistol", "Rifle", "Shotgun")
dirty = {pkg.get_name() for pkg in u.EditorLoadingAndSavingUtils.get_dirty_content_packages()}
for name in names:
    if f"/Game/Weapons/{name}/DA_{name}" in dirty or destination + "/T_HUD_" + name in dirty:
        raise RuntimeError(f"Unsaved changes in {name} definition or texture.")
selection = actors.get_selected_level_actors()
try:
    for name in names:
        definition = u.load_asset(f"/Game/Weapons/{name}/DA_{name}")
        path = source / f"T_HUD_{name}.png"
        capture(definition.get_editor_property("weapon_mesh"), path)
finally:
    actors.set_selected_level_actors(selection)

for name in names:
    task = u.AssetImportTask()
    task.set_editor_property("filename", str(source / f"T_HUD_{name}.png"))
    task.set_editor_property("destination_path", destination)
    task.set_editor_property("automated", True)
    task.set_editor_property("replace_existing", True)
    u.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
    texture, = task.get_objects()
    if not isinstance(texture, u.Texture2D) or texture.get_name() != f"T_HUD_{name}":
        raise RuntimeError(f"Could not import the HUD image for {name}.")
    texture.set_editor_property("compression_settings", u.TextureCompressionSettings.TC_EDITOR_ICON)
    texture.set_editor_property("lod_group", u.TextureGroup.TEXTUREGROUP_UI)
    texture.set_editor_property("srgb", True)
    texture.set_editor_property("never_stream", True)
    if not u.EditorAssetLibrary.save_loaded_asset(texture, False):
        raise RuntimeError(f"Could not save {texture.get_name()}.")
    definition = u.load_asset(f"/Game/Weapons/{name}/DA_{name}")
    if definition.get_editor_property("HUDIcon") != texture:
        definition.set_editor_property("HUDIcon", texture)
        if not u.EditorAssetLibrary.save_loaded_asset(definition, False):
            raise RuntimeError(f"Could not save {definition.get_name()}.")
