"""Build the combat arena, including the four unobstructed opening encounters."""

import math
import sys
import time

import unreal as u


MAP = "/Game/Maps/L_SDB_CombatArena"
MATERIALS = "/Game/Combat/Materials"
OWNER_TAG = "SDB.CombatArena"
RIFLE_START = "SDB.RifleEnemyStart"
PISTOL_START = "SDB.PistolEnemyStart"
SEDAN = "/Game/Vehicles/Sedan/BP_SDBSedan"

# Keep the lanes in the player's field of view without putting parked cars in
# a continuous row across the arena. All distances are in centimetres.
PLAYER = (-1210, 0)
PISTOL = (-425, -640)
RIFLES = ((-90, -580), (15, 385), (-165, 800))
COVER = (  # label, centre X/Y, yaw, width
    ("D", -320, -310, -19, 158),
    ("E", 580, 10, 0, 198),
    ("F", 910, 294, 0, 198),
)
LOW = (("Left", -756, -412, -42, 168), ("Right", -483, 565, 38, 240))
VEHICLE_COVER = (
    ("A", (1100, -615), 0),
    ("B", (-320, 60), 90),
    ("C", (1450, 570), -90),
)


def configure_cover_navigation(actors):
    nav_null = u.load_class(None, "/Script/NavigationSystem.NavArea_Null")
    if not nav_null:
        raise RuntimeError("Could not load the blocked navigation area")
    placed = {actor.get_actor_label(): actor for actor in actors.get_all_level_actors()
              if actor.actor_has_tag(OWNER_TAG)}
    for label, _, _ in VEHICLE_COVER:
        vehicle = placed[f"Arena sedan {label}"]
        guard, = (component for component in vehicle.get_components_by_class(u.BoxComponent)
                  if component.get_name() == "PedestrianCollision")
        name = f"Arena sedan {label} navigation"
        center = guard.get_world_location()
        extent = guard.get_scaled_box_extent() + u.Vector(12, 12, 45)
        volume = placed.get(name)
        if volume is None:
            volume = actors.spawn_actor_from_class(u.NavModifierVolume, center, u.Rotator())
            if not volume:
                raise RuntimeError(f"Could not place {name}")
            volume.set_actor_label(name)
            volume.set_editor_property("tags", [u.Name(OWNER_TAG)])
        if not isinstance(volume, u.NavModifierVolume):
            raise RuntimeError(f"Unexpected actor named {name}")
        volume.get_editor_property("root_component").set_mobility(u.ComponentMobility.MOVABLE)
        volume.set_actor_rotation(u.Rotator(), False)
        volume.set_actor_scale3d(u.Vector(1, 1, 1))
        _, brush_extent = volume.get_actor_bounds(False)
        if min(brush_extent.x, brush_extent.y, brush_extent.z) <= 0:
            raise RuntimeError(f"{name} has no brush")
        volume.set_actor_scale3d(u.Vector(extent.x / brush_extent.x, extent.y / brush_extent.y,
                                         extent.z / brush_extent.z))
        volume.set_actor_location_and_rotation(center, guard.get_world_rotation(), False, False)
        volume.set_area_class(nav_null)
        keep = u.AttachmentRule.KEEP_WORLD
        if volume.get_attach_parent_actor() != vehicle and not volume.attach_to_actor(
                vehicle, "None", keep, keep, keep, False):
            raise RuntimeError(f"Could not attach {name}")


def update_cover_navigation():
    level = u.get_editor_subsystem(u.LevelEditorSubsystem)
    editor = u.get_editor_subsystem(u.UnrealEditorSubsystem)
    if level.is_in_play_in_editor() or u.EditorLoadingAndSavingUtils.get_dirty_map_packages():
        raise RuntimeError("Stop PIE and save pending map edits before updating cover navigation")
    world = editor.get_editor_world()
    if world.get_path_name().split(".", 1)[0] != MAP and not level.load_level(MAP):
        raise RuntimeError(f"Could not open {MAP}")
    configure_cover_navigation(u.get_editor_subsystem(u.EditorActorSubsystem))
    u.SystemLibrary.execute_console_command(editor.get_editor_world(), "BUILDPATHS")
    if not level.save_current_level():
        raise RuntimeError("Could not save the arena cover navigation")
    u.log("SDB_ARENA_COVER_NAVIGATION_SAVED")


def material(name, color, roughness):
    path = MATERIALS + "/" + name
    if u.EditorAssetLibrary.does_asset_exist(path):
        return u.load_asset(path)
    asset = u.AssetToolsHelpers.get_asset_tools().create_asset(name, MATERIALS, u.Material, u.MaterialFactoryNew())
    if not asset:
        raise RuntimeError(f"Could not create {path}")
    library = u.MaterialEditingLibrary
    tint = library.create_material_expression(asset, u.MaterialExpressionConstant3Vector, -280, 0)
    tint.set_editor_property("constant", u.LinearColor(*color, 1))
    surface = library.create_material_expression(asset, u.MaterialExpressionConstant, -280, 120)
    surface.set_editor_property("r", roughness)
    library.connect_material_property(tint, "", u.MaterialProperty.MP_BASE_COLOR)
    library.connect_material_property(surface, "", u.MaterialProperty.MP_ROUGHNESS)
    library.recompile_material(asset)
    if not u.EditorAssetLibrary.save_loaded_asset(asset):
        raise RuntimeError(f"Could not save {path}")
    return asset


def place_pistol_start(actors):
    matches = [actor for actor in actors.get_all_level_actors() if actor.actor_has_tag(PISTOL_START)]
    if len(matches) == 1 and isinstance(matches[0], u.TargetPoint):
        return False
    if matches:
        raise RuntimeError("Expected a single TargetPoint for the arena pistol start")
    marker = actors.spawn_actor_from_class(u.TargetPoint, u.Vector(*PISTOL, 106), u.Rotator(yaw=180))
    if not marker:
        raise RuntimeError("Could not place the arena pistol start")
    marker.set_actor_label("Arena pistol start")
    marker.set_editor_property("tags", [u.Name(OWNER_TAG), u.Name(PISTOL_START)])
    return True


def add_pistol_start():
    level = u.get_editor_subsystem(u.LevelEditorSubsystem)
    editor = u.get_editor_subsystem(u.UnrealEditorSubsystem)
    if level.is_in_play_in_editor() or u.EditorLoadingAndSavingUtils.get_dirty_map_packages():
        raise RuntimeError("Stop PIE and save pending map edits before adding the pistol start")
    world = editor.get_editor_world()
    if not world or world.get_path_name().split(".", 1)[0] != MAP:
        if not level.load_level(MAP):
            raise RuntimeError(f"Could not open {MAP}")
    world = editor.get_editor_world()

    def save_start():
        if place_pistol_start(u.get_editor_subsystem(u.EditorActorSubsystem)):
            u.SystemLibrary.execute_console_command(world, "BUILDPATHS")
            if not level.save_current_level():
                raise RuntimeError("Could not save the pistol start and arena navigation")
        u.log(f"SDB_ARENA_PISTOL_START_SAVED {MAP}")

    if not u.NavigationSystemV1.is_navigation_being_built_or_locked(world):
        save_start()
        return

    deadline = time.monotonic() + 45
    u.EditorPythonScripting.set_keep_python_script_alive(True)

    def after_navigation(_delta):
        if time.monotonic() < deadline and u.NavigationSystemV1.is_navigation_being_built_or_locked(world):
            return
        u.unregister_slate_post_tick_callback(handle)
        try:
            if time.monotonic() >= deadline:
                raise RuntimeError("Arena navigation did not finish loading")
            if editor.get_editor_world() != world or level.is_in_play_in_editor():
                raise RuntimeError("The arena changed while its navigation was loading")
            save_start()
        finally:
            u.EditorPythonScripting.set_keep_python_script_alive(False)

    handle = u.register_slate_post_tick_callback(after_navigation)


def setup():
    level = u.get_editor_subsystem(u.LevelEditorSubsystem)
    editor = u.get_editor_subsystem(u.UnrealEditorSubsystem)
    actors = u.get_editor_subsystem(u.EditorActorSubsystem)
    dirty = u.EditorLoadingAndSavingUtils.get_dirty_map_packages()
    if level.is_in_play_in_editor() or dirty:
        raise RuntimeError("Stop PIE and save pending level edits before switching maps")
    world = editor.get_editor_world()
    if not world or world.get_path_name().split(".", 1)[0] != MAP:
        opened = (level.load_level(MAP) if u.EditorAssetLibrary.does_asset_exist(MAP) else level.new_level(MAP))
        if not opened:
            raise RuntimeError(f"Could not open {MAP}")
        world = editor.get_editor_world()

    game_mode = u.EditorAssetLibrary.load_blueprint_class("/Game/Core/BP_SDBGameMode")
    if not game_mode:
        raise RuntimeError("The arena requires the project GameMode")
    world.get_world_settings().set_editor_property("default_game_mode", game_mode)
    cube = u.load_asset("/Engine/BasicShapes/Cube")
    floor = material("M_ArenaFloor", (.135, .160, .183), .9)
    frame = material("M_ArenaWall", (.25, .31, .35), .84)
    barrier = material("M_ArenaCover", (.075, .23, .27), .71)
    edge = material("M_ArenaMarker", (.95, .48, .08), .67)

    existing = {a.get_actor_label(): a for a in actors.get_all_level_actors() if a.actor_has_tag(OWNER_TAG)}

    def actor(cls, label, xyz, yaw=0, tags=()):
        location, rotation = u.Vector(*xyz), u.Rotator(yaw=yaw)
        placed = existing.get(label)
        if placed is None:
            placed = actors.spawn_actor_from_class(cls, location, rotation)
        else:
            placed.modify()
        expected_class = cls.static_class() if isinstance(cls, type) else cls
        if not placed or placed.get_class() != expected_class:
            raise RuntimeError(f"Could not place {label}")
        placed.set_actor_label(label)
        placed.set_actor_location_and_rotation(location, rotation, False, True)
        placed.set_editor_property("tags", [u.Name(tag) for tag in (OWNER_TAG, *tags)])
        return placed

    def block(label, position, size, finish, collision=True, yaw=0):
        placed = actor(u.StaticMeshActor, label, position, yaw)
        mesh = placed.get_component_by_class(u.StaticMeshComponent)
        mesh.set_static_mesh(cube)
        mesh.set_material(0, finish)
        mesh.set_collision_profile_name("BlockAll" if collision else "NoCollision")
        mesh.set_editor_property("can_ever_affect_navigation", collision)
        placed.set_actor_scale3d(u.Vector(*(dimensions * .01 for dimensions in size)))
        return placed

    def marker(label, x, y, yaw, depth, height, low):
        # Player-facing, non-colliding paint. Chevrons show the direction
        # of the animation as seen from the start, never a scripted AI slot.
        cos, sin = math.cos(math.radians(yaw)), math.sin(math.radians(yaw))

        def paint(part, y_offset, z_offset, size, roll, finish):
            forward = -depth / 2 - (1 if roll else .3)
            pos = (x + cos * forward - sin * y_offset, y + sin * forward + cos * y_offset, height + z_offset)
            piece = block(f"{label} {part}", pos,
                          size, finish, False, yaw)
            piece.set_actor_rotation(u.Rotator(yaw=yaw, roll=roll), False)

        if low:
            paint("panel", 0, 0, (1, 64, 44), 0, barrier)
            for sign in (-1, 1):
                paint(f"rise {sign}", 10 * sign, 0, (1, 28, 8), 35 * sign, edge)
        else:
            for sign in (-1, 1):
                paint(f"step {sign}", -41, 12 * sign, (1, 36, 9), -45 * sign, edge)

    block("Arena floor", (0, 0, -20), (3900, 2400, 40), floor)
    for x, side in ((-1970, "West"), (1970, "East")):
        block(f"{side} boundary", (x, 0, 155), (40, 2480, 310), frame)
    for y, side in ((-1220, "South"), (1220, "North")):
        block(f"{side} boundary", (0, y, 155), (3900, 40, 310), frame)
        block(f"{side} floor line", (0, y * .91, .65), (3600, 8, 1), edge, False)

    for label, x, y, yaw, width in COVER:
        block(f"Cover {label}", (x, y, 96), (84, width, 192), barrier, yaw=yaw)
        block(f"Cover {label} cap", (x, y, 194), (89, width + 5, 4), edge, False, yaw)
        if label == "D":
            marker("Cover D", x, y, yaw, 84, 117, False)

    for name, x, y, yaw, width in LOW:
        label = f"Arena screen {name}"
        block(label, (x, y, 53), (46, width, 106), frame, yaw=yaw)
        block(label + " cap", (x, y, 106), (48, width + 2, 5), edge, False, yaw)
        block(label + " base", (x, y, 8), (52, width + 6, 16), barrier, False, yaw)
        marker(label, x, y, yaw, 46, 60, True)

    sedan = u.EditorAssetLibrary.load_blueprint_class(SEDAN)
    if not sedan:
        raise RuntimeError("The arena requires the SDB sedan")
    for placed in existing.values():
        if placed.actor_has_tag("SDB.RifleCover"):
            actors.destroy_actor(placed)
    for label, (x, y), yaw in VEHICLE_COVER:
        for old_label in (f"Cover {label}", f"Cover {label} cap"):
            if old := existing.get(old_label):
                actors.destroy_actor(old)
        actor(sedan, f"Arena sedan {label}", (x, y, 12), yaw)
    configure_cover_navigation(actors)

    for name, x, y in (("Close left", 365, -445), ("Close right", 360, 780),
                       ("Far left", 1560, -305), ("Far right", 1260, 45)):
        block(f"Arena screen {name}", (x, y, 78), (105, 210, 156), frame)

    actor(u.PlayerStart, "Arena player start", (*PLAYER, 110))
    for index, (x, y) in enumerate(RIFLES, 1):
        actor(u.TargetPoint, f"Arena rifle start {index}", (x, y, 106), 180, (RIFLE_START,))

    actor(u.TargetPoint, "Arena pistol start", (*PISTOL, 106), 180, (PISTOL_START,))

    nav = actor(u.NavMeshBoundsVolume, "Arena navigation", (0, 0, 180))
    _, extent = nav.get_actor_bounds(False)
    scale = nav.get_actor_scale3d()
    if min(extent.x, extent.y, extent.z) <= 0:
        raise RuntimeError("Arena navigation volume has no brush")
    nav.set_actor_scale3d(u.Vector(1935 * scale.x / extent.x, 1185 * scale.y / extent.y, 275 * scale.z / extent.z))

    sun = actor(u.DirectionalLight, "Arena daylight", (0, 0, 500), -32)
    sun.set_actor_rotation(u.Rotator(pitch=-43, yaw=-32), False)
    sun.get_editor_property("light_component").set_editor_property("intensity", 3.4)
    actor(u.SkyAtmosphere, "Arena atmosphere", (0, 0, 0))
    sky = actor(u.SkyLight, "Arena sky fill", (0, 0, 330))
    sky.get_editor_property("light_component").set_editor_property("real_time_capture", True)

    actors.set_selected_level_actors([])
    editor.set_level_viewport_camera_info(u.Vector(-1710, 0, 590), u.Rotator(pitch=-20))
    u.SystemLibrary.execute_console_command(world, "BUILDPATHS")
    if not level.save_current_level():
        raise RuntimeError("Could not save the combat arena")
    u.log(f"SDB_COMBAT_ARENA_SAVED {MAP}")


if __name__ == "__main__":
    if "--pistol-only" in sys.argv:
        add_pistol_start()
    elif "--cover-navigation-only" in sys.argv:
        update_cover_navigation()
    else:
        setup()
