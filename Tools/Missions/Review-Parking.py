"""Verify both sides of the parking area with the active mission in Hanbit PIE."""
from pathlib import Path
import json, math, time, traceback, runpy
import unreal as u
m=runpy.run_path(str(Path(__file__).with_name('Setup-Geumhwa.py')),run_name='route')
data,ed,pose=m['data'],m['ed'],m['pose']
le=u.get_editor_subsystem(u.LevelEditorSubsystem)
lib=u.EditorLoadingAndSavingUtils
assert not ed.get_game_world()
stages={s['id']:s for s in data['stages']}
for approach,stop in [('Drive','Park'),('Safe','Stop')]:
    assert stages[approach]['point']==stages[stop]['point']
    assert stages[approach]['radius']==5000 and stages[stop]['radius']==5300
assert not lib.get_dirty_content_packages() and not lib.get_dirty_map_packages()
gs=u.GameplayStatics
out=m['root']/'.setup/HanbitDemoStudy/UE840/Parking'
out.mkdir(parents=True,exist_ok=True)
perf=u.get_default_object(u.load_class(None,'/Script/UnrealEd.EditorPerformanceSettings'))
throttle=perf.get_editor_property('bThrottleCPUWhenNotForeground')
view=ed.get_level_viewport_camera_info()
report={'passed':False,'visits':[],'samples':{}}
game=None
started=time.monotonic()
def note(name):
    report['current']=name
    (out/'parking.json').write_text(json.dumps(report,indent=2),encoding='utf8')
def pause(t):
    until=gs.get_time_seconds(game)+t
    while gs.get_time_seconds(game)<until:yield
def play():
    global game
    le.editor_request_begin_play()
    while not ed.get_game_world():yield
    game=ed.get_game_world()
    while gs.get_time_seconds(game)<4 or not gs.get_player_pawn(game,0):yield
    pc=gs.get_player_controller(game,0)
    pawn=pc.get_controlled_pawn()
    wp=u.get_world_subsystem(game,u.WorldPartitionSubsystem)
    live=pc.get_component_by_class(u.SDBMissionComponent)
    driver=pc.get_editor_property('vehicle_driver')
    def stage():return str(live.current_stage())
    def check(name):
        report['visits'].append(stage())
        note(name)
        assert stage()==name,(name,stage())
    def action():
        send=u.SDBWeaponEditorLibrary.send_test_key
        send(pc,'F',True)
        yield
        send(pc,'F',False)
        yield from pause(4.3)
    note('meet')
    pawn.set_actor_location(pose('Meet'),False,True)
    yield from pause(.7)
    check('Meet')
    live.skip_scene()
    yield from pause(1.)
    check('Board')
    cars=gs.get_all_actors_of_class(game,u.SDBDrivableVehicle)
    sedan=min(cars,key=lambda c:(c.get_actor_location()-pose('StationCar')).length())
    target=u.MathLibrary.transform_location(sedan.get_actor_transform(),sedan.get_editor_property('driver_door')+u.Vector(0,-30,115))
    pawn.set_actor_location_and_rotation(target,sedan.get_actor_rotation(),False,True)
    pc.set_control_rotation(sedan.get_actor_rotation())
    yield from pause(1.)
    yield from action()
    report['driver']=str(driver.state)
    check('Drive')
    assert driver.vehicle==sedan
    body=sedan.get_component_by_class(u.SkeletalMeshComponent)
    def distance():
        v=sedan.get_actor_location()-pose('Club')
        return round(math.hypot(v.x,v.y)*.01,2)
    # Sample the same road on each side of the arrival radius without a city-wide drive.
    for meters,expected in [(61,'Drive'),(51,'Drive'),(49,'Park')]:
        note('travel '+str(meters))
        yaw=data['club']['yaw']
        target=pose('Club')+u.Vector(meters*100*math.cos(math.radians(yaw)),meters*100*math.sin(math.radians(yaw)),45)
        def place():
            sedan.set_actor_location_and_rotation(target,u.Rotator(yaw=yaw),False,True)
            body.set_physics_linear_velocity(u.Vector())
            body.set_physics_angular_velocity_in_degrees(u.Vector())
        place()
        yield
        until=gs.get_time_seconds(game)+1
        while not wp.is_all_streaming_completed() or gs.get_time_seconds(game)<until:
            place()
            yield
        place()
        yield from pause(1.6)
        report['samples'][meters]=[distance(),stage(),sedan.get_actor_location().to_tuple()]
        assert abs(distance()-meters)<1,(meters,distance())
        check(expected)
    yield from action()
    report['afterExit']=[distance(),stage(),str(driver.state)]
    check('Front')
    assert 48<distance()<50
    for goal,expect in [('Front','Front'),('FrontInside','Till'),('Till','Cross')]:
        pawn.set_actor_location_and_rotation(pose(goal),u.Rotator(yaw=data['club']['yaw']-90),False,True)
        yield from pause(.5)
        check(expect)
    report['passed']=True
def run():
    try:
        for step in play():
            if time.monotonic()-started>145:raise TimeoutError(report['current'])
            yield step
    except Exception:report['error']=traceback.format_exc()
    if game and ed.get_game_world()==game:le.editor_request_end_play()
    while game and ed.get_game_world()==game:yield
    ed.set_level_viewport_camera_info(*view)
    note('done')
def tick(dt):
    try:
        next(job)
        return
    except StopIteration:pass
    except Exception:
        report['error']=traceback.format_exc()
        note('error')
    perf.set_editor_property('bThrottleCPUWhenNotForeground',throttle)
    u.unregister_slate_post_tick_callback(handle)
note('start')
perf.set_editor_property('bThrottleCPUWhenNotForeground',False)
job=run()
handle=u.register_slate_post_tick_callback(tick)
