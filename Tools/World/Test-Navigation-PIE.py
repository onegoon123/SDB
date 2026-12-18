"""Run in a dedicated rendered Hanbit editor. An older DLL can only pass the baseline."""
import heapq
import json
import math
from pathlib import Path
import re
import time
import traceback
import unreal as u

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / ".setup"
ED = u.get_editor_subsystem(u.UnrealEditorSubsystem)
LEVEL = u.get_editor_subsystem(u.LevelEditorSubsystem)
G, V = u.GameplayStatics, u.Vector
REPORT = dict(native=hasattr(u, "SDBNavigationComponent"), checks=[], passed=False, baseline_passed=False)


def check(condition, label):
    if not condition:
        raise AssertionError(label)
    REPORT["checks"].append(label)


def until(predicate, label, timeout=18):
    deadline = time.monotonic() + timeout
    while not predicate():
        if time.monotonic() > deadline:
            raise AssertionError(label)
        yield


def survey():
    # Independent reference for the route distance assertions, including data outside loaded cells.
    data = (ROOT / "Game/Source/SDB/Private/World/HanbitRoads.inl").read_text()
    def table(name):
        rows = data.split(name + "[] = {")[1].split("};")[0]
        return [tuple(map(int, row.split(","))) for row in re.findall(r"\{([^{}]+)\}", rows)]

    points, links = table("Points"), table("Links")
    graph = [[] for _ in points]
    for a, b, half, street in links:
        length = math.dist(points[a], points[b])
        assert length > 0 and half > 0
        REPORT["longest_edge_cm"] = max(REPORT.get("longest_edge_cm", 0), round(length, 1))
        graph[a].append((b, length))
        graph[b].append((a, length))
    goal = points.index((24500, 24700))
    cost, queue = {goal: 0}, [(0, goal)]
    while queue:
        value, i = heapq.heappop(queue)
        if cost[i] < value:
            continue
        for j, length in graph[i]:
            candidate = value + length
            if candidate < cost.get(j, math.inf):
                cost[j] = candidate
                heapq.heappush(queue, (candidate, j))
    check(len(cost) == len(points), "Every road sample connects to the test pin")
    REPORT.update(nodes=len(points), links=len(links), station_m=cost[points.index((0, 0))] / 100)
    check(abs(REPORT["station_m"] - 492) < .1, "Station to loop via the surveyed roads is 492 m")


def run():
    survey()
    if "-renderoffscreen" in u.SystemLibrary.get_command_line().lower():
        u.SystemLibrary.execute_console_command(ED.get_editor_world(), "LevelEditor.ToggleImmersive")
        ready = time.monotonic() + 2
        yield from until(lambda: time.monotonic() >= ready, "Viewport did not settle")
    LEVEL.editor_request_begin_play()
    yield from until(ED.get_game_world, "No PIE world", 55)
    world = ED.get_game_world()
    now = lambda: G.get_time_seconds(world)
    yield from until(lambda: now() > 5 and G.get_player_pawn(world, 0), "Station did not load", 60)
    pc = G.get_player_controller(world, 0)
    u.SystemLibrary.execute_console_command(world, "DisableAllScreenMessages", pc)
    pawn = pc.get_controlled_pawn()
    driver = pc.get_editor_property("vehicle_driver")
    nav = pc.get_component_by_class(u.SDBNavigationComponent) if REPORT["native"] else None
    check(not REPORT["native"] or nav, "Controller components present for this module")
    key = lambda k, down: u.SDBWeaponEditorLibrary.send_test_key(pc, k, down)
    states = u.SDBVehicleDriverState

    def wait(seconds):
        end = now() + seconds
        yield from until(lambda: now() > end, "Game time stalled")

    def tap(k):
        key(k, True)
        yield
        key(k, False)
        yield

    def photo(name):
        # Let Slate paint the new state even while game time is paused.
        for _ in range(3):
            yield
        path = OUT / f"Navigation{name}-{time.time_ns()}.png"
        u.SystemLibrary.execute_console_command(world, f"Shot ShowUI -nosuffix filename={path.as_posix()}", pc)
        yield from until(path.exists, "Missing " + name)
        REPORT[name] = path.name

    pawn.set_actor_location(V(-2125, -1140, 130), False, True)
    yield from wait(1.5)
    sedans = lambda: G.get_all_actors_with_tag(world, "SDB.Station.Sedan")
    yield from until(sedans, "Station sedan absent")
    car = sedans()[0]
    car.set_actor_location_and_rotation(V(10500, 180, 36), u.Rotator(), False, True)
    car.get_component_by_class(u.SkeletalMeshComponent).set_physics_linear_velocity(V())
    yield from wait(.8)
    if nav:
        yield from tap("M")
        check(nav.map_open and G.is_game_paused(world), "M pauses the world and opens the map")
        yield from tap("MouseScrollUp")
        u.SDBWeaponEditorLibrary.send_test_axis(pc, "MouseX", u.Vector2D(150, 0))
        yield from photo("Map")
        yield from tap("Enter")
        check(nav.has_destination and not nav.map_open and not G.is_game_paused(world), "Keyboard sets a pin and resumes")
        yield from tap("Gamepad_Special_Left")
        for _ in range(2):
            yield from tap("Gamepad_RightShoulder")
        yield from photo("Neighborhood")
        yield from tap("Gamepad_FaceButton_Left")
        check(nav.map_open and not nav.has_destination, "Gamepad clears the pin")
        yield from tap("Gamepad_FaceButton_Right")
        yield from tap("M")
        u.SDBWeaponEditorLibrary.send_test_axis(pc, "MouseX", u.Vector2D(80, 0))
        yield from tap("LeftMouseButton")
        check(nav.has_destination and nav.destination.x > 20000 and not nav.map_open,
              "Mouse movement and click select a pin east of the station")
        yield from tap("M")
        yield from tap("RightMouseButton")
        check(not nav.has_destination and nav.map_open, "Right click clears the destination")
        yield from tap("M")
        nav.set_destination(V(0, 0, 0))
        check(nav.has_destination and not nav.is_guiding() and nav.remaining_meters == 0, "Walking has a pin only")
    yield from photo("Walk")
    if nav:
        nav.set_destination(V(24500, 24700, 0))
        yield from tap("M")
        yield from photo("WalkMap")
        yield from tap("M")

    def board():
        door = car.get_editor_property("driver_door")
        where = u.MathLibrary.transform_location(car.get_actor_transform(), door + V(0, -30, 115))
        pawn.set_actor_location(where, False, True)
        pc.set_control_rotation(u.Rotator(yaw=car.get_actor_rotation().yaw, pitch=-6))
        yield from wait(1.)
        yield from tap("F")
        if nav:
            check(driver.state == states.ENTERING and not nav.is_guiding(), "No guidance when entering")
        yield from until(lambda: driver.state == states.DRIVING, "Boarding failed")
        yield from wait(.35)

    yield from board()
    if nav:
        check(nav.is_guiding() and abs(nav.remaining_meters - 387) < 3, "Guidance starts with the expected distance")
        REPORT["start_m"] = round(nav.remaining_meters, 1)
        yield from tap("M")
        yield from photo("Route")
        for _ in range(2):
            yield from tap("MouseScrollUp")
        yield from photo("Turn")
        yield from tap("M")
        # Move 40 map units north at 4x, then confirm with the gamepad.
        nav.set_destination(V(19123, 0, 0))
        yield from tap("M")
        for _ in range(2):
            yield from tap("MouseScrollUp")
        u.SDBWeaponEditorLibrary.send_test_axis(pc, "MouseY", u.Vector2D(40, 0))
        yield from tap("Gamepad_FaceButton_Bottom")
        check((nav.destination - V(19123, -3600, 0)).length() < 1 and not nav.map_open,
              "Pin stays at the exact off-road cursor position")
        check(nav.is_guiding() and (nav.driving_goal - V(19123, 0, 0)).length() < 1,
              "Closest stop is inside the road segment, not at a sampled node")
        REPORT["pin_offset_m"] = round((nav.destination - nav.driving_goal).length() / 100, 1)
        REPORT["approach_m"] = round(nav.remaining_meters, 1)
        check(abs(nav.remaining_meters - (19123 - car.get_actor_location().x) / 100) < .5,
              "The off-road gap is excluded from driving distance")
        yield from photo("Approach")
        yield from tap("M")
        for _ in range(3):
            yield from tap("MouseScrollUp")
        # Move the crosshair away so the screenshot shows whether a second pin appears.
        u.SDBWeaponEditorLibrary.send_test_axis(pc, "MouseX", u.Vector2D(138, 0))
        yield from photo("FreePin")
        yield from tap("M")
        check((nav.destination - V(19123, -3600, 0)).length() < 1,
              "Moving the cursor without confirming leaves the original pin in place")
        nav.set_destination(V(24500, 24700, 0))
    yield from photo("Drive")
    start = car.get_actor_location()
    key("W", True)
    yield from wait(2.3)
    key("W", False)
    key("SpaceBar", True)
    yield from until(lambda: car.get_velocity().length() < 30, "Car did not stop")
    key("SpaceBar", False)
    REPORT["driven_m"] = round((car.get_actor_location() - start).length() / 100, 2)
    check(REPORT["driven_m"] > 3, "Station sedan travelled on the route")
    if nav:
        check(nav.is_guiding() and nav.remaining_meters < 385, "Remaining distance decreases")
        REPORT["remaining_m"] = round(nav.remaining_meters, 1)
    yield from wait(.5)
    yield from tap("F")
    if nav:
        check(not nav.is_guiding(), "Guidance stops immediately on exit")
    yield from until(lambda: driver.state == states.ON_FOOT, "Could not leave vehicle")
    yield from wait(.8)
    yield from photo("Exit")
    REPORT["baseline_passed"] = True
    if not nav:
        REPORT["skipped"] = "Loaded editor DLL predates SDBNavigationComponent"
        return
    check(nav.has_destination and not nav.is_guiding() and nav.remaining_meters == 0, "Exit preserves only the pin")
    yield from board()
    check(nav.is_guiding(), "Re-entering resumes the trip")
    yield from photo("Resumed")
    # A wrong turn onto the station crossing should replace the eastbound route.
    # From 120 m along that street, the remaining trip is 127 m + 245 m.
    car.set_actor_location_and_rotation(V(-180, 12000, 36), u.Rotator(yaw=90), False, True)
    car.get_component_by_class(u.SkeletalMeshComponent).set_physics_linear_velocity(V())
    # The previous route can also be within 3 m of 372. Allow the 10 Hz refresh
    # to run before sampling, then compare against the vehicle's actual position.
    yield from wait(.8)
    expected = 492 - car.get_actor_location().y / 100
    check(nav.is_guiding() and abs(nav.remaining_meters - expected) < 1, "Route follows the station crossing")
    check(nav.has_destination and (nav.destination - V(24500, 24700, 0)).length() < 1,
          "Changing roads updates guidance without moving the pin")
    REPORT["detour_m"] = round(nav.remaining_meters, 1)
    yield from photo("Detour")
    nav.set_destination(V(0, 13800, 0))
    check(nav.is_guiding() and nav.remaining_meters > 12, "Local destination starts outside arrival radius")
    key("W", True)
    try:
        yield from until(lambda: not nav.has_destination, "Driving to the pin did not trigger arrival", 8)
    finally:
        key("W", False)
    key("SpaceBar", True)
    REPORT["arrival_range_m"] = round(math.dist((car.get_actor_location().x, car.get_actor_location().y),
                                                (0, 13800)) / 100, 1)
    check(not nav.has_destination and not nav.is_guiding(), "Arrival ends guidance and clears pin")
    yield from wait(.15)
    yield from photo("Arrival")
    yield from until(lambda: car.get_velocity().length() < 30, "Car did not stop at the on-road pin")
    key("SpaceBar", False)
    pin = V(-4500, 17500, 0)
    nav.set_destination(pin)
    check(nav.is_guiding() and (nav.driving_goal - V(0, 17500, 0)).length() < 1,
          "New off-road destination replaces previous arrival")
    key("W", True)
    try:
        yield from until(lambda: not nav.is_guiding(), "Passing the nearest road point did not finish", 12)
    finally:
        key("W", False)
    key("SpaceBar", True)
    pos = car.get_actor_location()
    REPORT["stop_range_m"] = round(math.dist((pos.x, pos.y), (0, 17500)) / 100, 1)
    check(REPORT["stop_range_m"] <= 10.5 and nav.has_destination and (nav.destination - pin).length() < 1,
          "Nearby arrival ends at the road and preserves the original pin")
    yield from photo("Nearby")
    yield from until(lambda: car.get_velocity().length() < 30, "Car did not stop near the pin")
    key("SpaceBar", False)
    yield from wait(.5)
    check(not nav.is_guiding() and nav.remaining_meters == 0, "Nearby arrival does not restart")
    yield from tap("F")
    yield from until(lambda: driver.state == states.ON_FOOT, "Could not leave vehicle near pin")
    yield from wait(.65)
    check(nav.has_destination and not nav.is_guiding() and (nav.destination - pin).length() < 1,
          "Walking after nearby arrival keeps the exact pin without directions")
    yield from photo("PinWalk")
    nav.clear_destination()
    check(not nav.has_destination, "The retained off-road pin can be cleared")
    REPORT["passed"] = True


def tick(_dt):
    try:
        next(test)
        return
    except StopIteration:
        pass
    except Exception:
        REPORT["error"] = traceback.format_exc()
        u.log_error(REPORT["error"])
    u.unregister_slate_post_tick_callback(handle)
    (OUT / "NavigationPIE.json").write_text(json.dumps(REPORT, indent=2), encoding="utf-8")
    if LEVEL.is_in_play_in_editor():
        if ED.get_game_world():
            u.SystemLibrary.execute_console_command(ED.get_game_world(), "EnableAllScreenMessages")
        LEVEL.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


assert not LEVEL.is_in_play_in_editor()
assert ED.get_editor_world().get_package().get_name() == "/Game/Maps/L_SDB_HanbitOpenWorld"
OUT.mkdir(exist_ok=True)
u.EditorPythonScripting.set_keep_python_script_alive(True)
test = run()
handle = u.register_slate_post_tick_callback(tick)
