"""Verify the station spawn, stair exit and free choice of driveable cars in Unreal PIE."""
import json
import math
import time
import traceback
from pathlib import Path
import unreal as u

MAP = "/Game/Maps/L_SDB_HanbitStation"
out = Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir())).parent / ".setup"
if "-renderoffscreen" in u.SystemLibrary.get_command_line().lower():
    out = out / "HanbitStationPIE"
out.mkdir(parents=True, exist_ok=True)
level = u.get_editor_subsystem(u.LevelEditorSubsystem)
editor = u.get_editor_subsystem(u.UnrealEditorSubsystem)
report = {"boarded": [], "passed": False}
art_review = "-cityartreview" in u.SystemLibrary.get_command_line().lower()


def until(fn, message, seconds=20):
    deadline = time.monotonic() + seconds
    while not fn():
        if time.monotonic() > deadline:
            raise RuntimeError(message)
        yield


def delay(seconds):
    end = time.monotonic() + seconds
    yield from until(lambda: time.monotonic() >= end, "PIE timer", seconds+10)


def run():
    if editor.get_editor_world().get_path_name().split(".")[0] != MAP:
        if u.EditorLoadingAndSavingUtils.get_dirty_map_packages() or not level.load_level(MAP):
            raise RuntimeError("Open saved station level first")
    level.editor_request_begin_play()
    yield from until(lambda: editor.get_game_world() is not None, "PIE did not start",90)
    world = editor.get_game_world()
    yield from until(lambda: u.GameplayStatics.get_player_controller(world,0) is not None,"Missing controller")
    pc = u.GameplayStatics.get_player_controller(world,0)
    yield from until(lambda: pc.get_controlled_pawn() is not None,"Missing pawn")
    pawn = pc.get_controlled_pawn()
    driver = pc.get_editor_property("vehicle_driver")
    key = lambda name,down: u.SDBWeaponEditorLibrary.send_test_key(pc,name,down)
    def tap(name):
        key(name,True)
        yield
        key(name,False)
    def walk_to(x,y):
        deadline = time.monotonic()+15
        key("W",True)
        try:
            while True:
                loc = pawn.get_actor_location()
                dx,dy = x-loc.x,y-loc.y
                if math.hypot(dx,dy)<65: break
                if time.monotonic()>deadline: raise RuntimeError(f"Walk blocked at {loc} toward {x},{y}")
                pc.set_control_rotation(u.Rotator(yaw=math.degrees(math.atan2(dy,dx))))
                yield
        finally:
            key("W",False)
    def capture(name):
        path = out / ("Station-" + name + ".png")
        before = path.stat().st_mtime_ns if path.exists() else 0
        u.SystemLibrary.execute_console_command(world, f'HighResShot 1100x650 filename="{path.as_posix()}"', pc)
        yield from until(lambda:path.exists() and path.stat().st_mtime_ns != before,"Missing rendered screenshot",40)
    mover = pawn.get_component_by_class(u.CharacterMoverComponent)
    yield from until(mover.is_on_ground,"Player did not settle on exit stairs",60)
    start = pawn.get_actor_location()
    report["spawn_cm"] = start.to_tuple()
    if abs(start.x+2125)>75 or abs(start.y+1140)>75:
        raise RuntimeError("Player missed station stairs")
    yield from delay(2)
    if art_review:
        frames = []
        end = time.monotonic()+3
        while time.monotonic()<end:
            previous = time.perf_counter()
            yield
            frames.append((time.perf_counter()-previous)*1000)
        frames.sort()
        report["spawn_editor_frame_ms"] = {"samples":len(frames),"median":round(frames[len(frames)//2],2),
                                           "p95":round(frames[int((len(frames)-1)*.95)],2)}
    yield from capture("OnFoot")
    key("W",True)
    try:
        yield from until(lambda: pawn.get_actor_location().x > -1860,"Could not walk out of station")
    finally:
        key("W",False)
    yield from delay(.4)
    report["landing_cm"] = pawn.get_actor_location().to_tuple()
    cars = u.GameplayStatics.get_all_actors_of_class(world,u.SDBDrivableVehicle)
    if len(cars) != 4: raise RuntimeError("Expected four freely selectable vehicles")
    for index,model in enumerate(["Hatchback","Sedan","Taxi","CityBus"]):
        car, = [c for c in cars if c.actor_has_tag("SDB.Station."+model)]
        door = car.get_editor_property("driver_door")
        approach = u.MathLibrary.transform_location(car.get_actor_transform(),door+u.Vector(0,30 if model=="CityBus" else -30,105))
        if index == 0:
            for x,y in [(-560,-1110),(-560,-2590),(approach.x,-2590),(approach.x,approach.y)]:
                yield from walk_to(x,y)
                if art_review and (x,y)==(-560,-1110):
                    pc.set_control_rotation(u.Rotator(yaw=-23,pitch=3))
                    yield from delay(.8)
                    yield from capture("Pharmacy")
            report["walked_to_alley_car"] = True
        else:
            # Give the Mover exit transition its simulation frame before relocating the test pawn.
            yield from delay(1)
            pawn.set_actor_location(approach,False,True)
            yield from delay(.6)
            if (pawn.get_actor_location()-approach).length()>175:
                pawn.set_actor_location(approach,False,True)
                yield from delay(.6)
        yield from until(lambda:mover.is_on_ground() and car.get_velocity().length()<45,model+" did not settle")
        yield from delay(.3)
        report["last_approach"] = {"model": model, "pawn_cm": pawn.get_actor_location().to_tuple(),
                                   "car_cm": car.get_actor_location().to_tuple(), "door_local_cm": door.to_tuple()}
        yield from tap("F")
        yield from until(lambda: driver.get_editor_property("state")==u.SDBVehicleDriverState.DRIVING,model+" boarding")
        yield from until(lambda:pc.get_view_target()==car,model+" chase camera",4)
        report["boarded"].append(model)
        if index == 0:
            car_start = car.get_actor_location()
            key("W",True)
            try:
                yield from until(lambda:(car.get_actor_location()-car_start).length()>450,"Vehicle did not drive")
                yield from capture("Driving")
            finally:
                key("W",False)
            key("SpaceBar",True)
            try:
                yield from until(lambda:car.get_velocity().length()<25,"Vehicle did not stop")
            finally:
                key("SpaceBar",False)
        yield from tap("F")
        yield from until(lambda:driver.get_editor_property("state")==u.SDBVehicleDriverState.ON_FOOT,model+" exit")
    report["passed"] = True


def tick(_):
    try:
        next(test)
        return
    except StopIteration:
        pass
    except Exception:
        report["error"] = traceback.format_exc()
        u.log_error(report["error"])
    u.unregister_slate_post_tick_callback(handle)
    (out/"StationDistrictPIE.json").write_text(json.dumps(report,indent=2),encoding="utf-8")
    level.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


if level.is_in_play_in_editor():
    raise RuntimeError("Stop the current PIE session first")
u.EditorPythonScripting.set_keep_python_script_alive(True)
test = run()
handle = u.register_slate_post_tick_callback(tick)
