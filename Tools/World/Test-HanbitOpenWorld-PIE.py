"""Drive the city bus from the station, across streamed blocks and the river, in PIE."""
import bisect
import json
import math
import runpy
import time
import traceback
from pathlib import Path
import unreal as u

district=globals().get("district","HanbitOpenWorld")
MAP="/Game/Maps/L_SDB_"+district
editor=u.get_editor_subsystem(u.UnrealEditorSubsystem)
level=u.get_editor_subsystem(u.LevelEditorSubsystem)
monitor=globals().get("drive_monitor")
out=monitor.out if monitor else Path(__file__).resolve().parents[2]/".setup"/district
out.mkdir(parents=True,exist_ok=True)
result={"passed":False}
render="-nullrhi" not in u.SystemLibrary.get_command_line().lower()
streets=runpy.run_path(str(Path(__file__).with_name(globals().get("layout_file","HanbitStreets.py"))))
east=[(0,0)]+streets["centreline"](streets["EAST"])
east_x=[p[0] for p in east]
finish_x_cm=globals().get("finish_x_m",1040)*100
bend_x_cm=globals().get("bend_x_m",420)*100
bridge_x_cm=globals().get("bridge_x_m",770)*100


def road_y(x):
    i=max(1,min(len(east)-1,bisect.bisect_right(east_x,x)))
    a,b=east[i-1],east[i]
    return a[1]+(x-a[0])*(b[1]-a[1])/(b[0]-a[0])


def until(condition,limit,message):
    deadline=time.monotonic()+limit
    while not condition():
        if time.monotonic()>deadline: raise RuntimeError(message)
        yield


def pause(seconds):
    end=time.monotonic()+seconds
    yield from until(lambda:time.monotonic()>=end,seconds+20,"Editor timer stalled")


def capture(game,pc,name):
    if not render: return
    path=out/(name+".png")
    before=path.stat().st_mtime_ns if path.exists() else 0
    u.SystemLibrary.execute_console_command(game,f'HighResShot 1280x720 filename="{path.as_posix()}"',pc)
    yield from until(lambda:path.exists() and path.stat().st_mtime_ns!=before,45,"Missing viewport image "+name)


def run():
    if editor.get_game_world() or u.EditorLoadingAndSavingUtils.get_dirty_map_packages():
        raise RuntimeError("Save the open level and finish PIE before testing")
    if editor.get_editor_world().get_path_name().split(".")[0]!=MAP and not level.load_level(MAP):
        raise RuntimeError("Could not open Hanbit world")
    level.editor_request_begin_play()
    yield from until(lambda:editor.get_game_world() is not None,120,"PIE did not start")
    game=editor.get_game_world()
    yield from until(lambda:u.GameplayStatics.get_player_controller(game,0) is not None,60,"Missing controller")
    pc=u.GameplayStatics.get_player_controller(game,0)
    yield from until(lambda:pc.get_controlled_pawn() is not None,60,"Missing player")
    pawn=pc.get_controlled_pawn()
    mover=pawn.get_component_by_class(u.CharacterMoverComponent)
    yield from until(mover.is_on_ground,60,"Station stair collision missing")
    p=pawn.get_actor_location()
    if abs(p.x+2125)>100 or abs(p.y+1140)>100: raise RuntimeError("Wrong station spawn "+str(p))
    key=lambda k,on:u.SDBWeaponEditorLibrary.send_test_key(pc,k,on)
    key("W",True)
    try:
        yield from until(lambda:pawn.get_actor_location().x>-1860,20,"Station stairs blocked")
    finally:
        key("W",False)
    yield from pause(1)
    yield from capture(game,pc,"Station")
    cars=u.GameplayStatics.get_all_actors_of_class(game,u.SDBDrivableVehicle)
    if len(cars)!=4: raise RuntimeError("Incomplete fleet")
    bus,=[a for a in cars if a.actor_has_tag("SDB.Station.CityBus")]
    # Stage the pawn at the bus door. The bus runs the entire test on its own wheels.
    door=bus.get_editor_property("driver_door")
    pawn.set_actor_location(u.MathLibrary.transform_location(bus.get_actor_transform(),door+u.Vector(0,30,105)),False,True)
    yield from pause(1)
    key("F",True)
    yield
    key("F",False)
    driver=pc.get_editor_property("vehicle_driver")
    yield from until(lambda:driver.get_editor_property("state")==u.SDBVehicleDriverState.DRIVING,25,"Bus entry failed")
    if monitor:
        yield from monitor.start(game,pc,bus)
    start=bus.get_actor_location()
    active=set()
    frames=[]
    passed_bridge=False
    captured_bend=False
    minimum_y=start.y
    distance_cm=0
    previous=start
    timeout=time.monotonic()+240
    best=start.x
    progress=time.monotonic()
    try:
        while bus.get_actor_location().x<finish_x_cm:
            p=bus.get_actor_location()
            distance_cm+=math.hypot(p.x-previous.x,p.y-previous.y)
            previous=p
            minimum_y=min(minimum_y,p.y)
            if p.x>best+100:
                best,progress=p.x,time.monotonic()
            if time.monotonic()>timeout or time.monotonic()-progress>18 or abs(p.y/100-road_y(p.x/100))>7.2 or abs(p.z)>230:
                raise RuntimeError("Bus left or stopped on the arterial at "+str(p))
            heading=math.degrees(math.atan2((road_y(p.x/100+16)+3.2)*100-p.y,1600))
            error=(heading-bus.get_actor_rotation().yaw+180)%360-180
            speed=bus.get_velocity().length()
            wanted=set()
            if speed<1100: wanted.add("W")
            if speed>1290: wanted.add("S")
            if error>2.4: wanted.add("D")
            if error<-2.4: wanted.add("A")
            for k in active-wanted: key(k,False)
            for k in wanted-active: key(k,True)
            active=wanted
            if not captured_bend and p.x>=bend_x_cm:
                if not monitor:yield from capture(game,pc,"BendDrive")
                captured_bend=True
            if not passed_bridge and p.x>=bridge_x_cm:
                if not monitor:yield from capture(game,pc,"BridgeDrive")
                passed_bridge=True
            now=time.perf_counter()
            yield
            frames.append((time.perf_counter()-now)*1000)
            if monitor:monitor.sample(p,speed,frames[-1])
    finally:
        for k in active: key(k,False)
        if monitor:monitor.stop()
    finish=bus.get_actor_location()
    distance_cm+=math.hypot(finish.x-previous.x,finish.y-previous.y)
    if minimum_y>-7700: raise RuntimeError("Bus did not follow riverside bend")
    key("SpaceBar",True)
    try:
        yield from until(lambda:bus.get_velocity().length()<30,15,"Bus brake failed")
    finally:
        key("SpaceBar",False)
    if monitor:yield from monitor.finish()
    yield from capture(game,pc,"EastBank")
    frames.sort()
    result.update(passed=True,station_exit=True,boarded="CityBus",crossed_bridge=passed_bridge,
                  passed_curve=True,southernmost_y_m=round(minimum_y*.01,1),
                  continuous_drive_m=round(distance_cm*.01,1),stopped_on_east_bank=True,
                  editor_frame_p50_ms=round(frames[len(frames)//2],1),
                  editor_frame_p95_ms=round(frames[int(len(frames)*.95)],1))


def tick(dt):
    try:
        next(test)
        return
    except StopIteration: pass
    except Exception:
        result["error"]=traceback.format_exc()
        u.log_error(result["error"])
    (out/"pie.json").write_text(json.dumps(result,indent=2))
    u.unregister_slate_post_tick_callback(handle)
    level.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


test=run()
u.EditorPythonScripting.set_keep_python_script_alive(True)
handle=u.register_slate_post_tick_callback(tick)
