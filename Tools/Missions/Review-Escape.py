"""PIE traversal rehearsal. Start at the guard, walk the authored route, then board the escape car."""
from pathlib import Path
import json, math, time, traceback, runpy
import unreal as u
m=runpy.run_path(str(Path(__file__).with_name('Setup-Geumhwa.py')),run_name='route')
data,ed,aa,pose,point,frame,assets=[m[k] for k in ('data','ed','aa','pose','point','frame','assets')]
le=u.get_editor_subsystem(u.LevelEditorSubsystem)
lib=u.EditorLoadingAndSavingUtils
assert not ed.get_game_world()
original_dirty={p.get_name() for p in lib.get_dirty_content_packages()}
assert not lib.get_dirty_map_packages()
assert not original_dirty or (globals().get('allow_fab_imports') and
                              all(p.startswith('/Game/Fab/') for p in original_dirty))
gs=u.GameplayStatics
out=m['root']/'.setup/HanbitDemoStudy/UE840/Runout'
if globals().get('alley_only'):out=out/'Alley'
out.mkdir(parents=True,exist_ok=True)
perf=u.get_default_object(u.load_class(None,'/Script/UnrealEd.EditorPerformanceSettings'))
throttle=perf.get_editor_property('bThrottleCPUWhenNotForeground')
view=ed.get_level_viewport_camera_info()
report={'passed':False,'walk':{},'angles':{},'shots':[]}
car=game=None
started=time.monotonic()
def note(name):
    report['current']=name
    (out/'route.json').write_text(json.dumps(report,indent=2),encoding='utf8')
def pause(t):
    until=gs.get_time_seconds(game)+t
    while gs.get_time_seconds(game)<until:yield
targets=[(s['id'],pose(s['point']),s['radius']) for s in data['stages'] if s['kind']=='Walk']
if globals().get('alley_only'):targets=targets[next(i for i,t in enumerate(targets) if t[0]=='Fence'):]
report['reached']=[]
def play():
    global game,car
    cls=assets.load_blueprint_class(data['vehicle'].split('.')[0])
    car=aa.spawn_actor_from_class(cls,pose('EscapeCar'),u.Rotator(yaw=data['club']['yaw']),False)
    car.tags=list(car.tags)+['M01.Review.Car']
    le.editor_request_begin_play()
    while not ed.get_game_world():yield
    game=ed.get_game_world()
    while gs.get_time_seconds(game)<4 or not gs.get_player_pawn(game,0):yield
    pc=gs.get_player_controller(game,0)
    pawn=pc.get_controlled_pawn()
    wp=u.get_world_subsystem(game,u.WorldPartitionSubsystem)
    if hasattr(u,'SDBMissionComponent'):
        live=pc.get_component_by_class(u.SDBMissionComponent)
        if live:live.set_component_tick_enabled(False)
    def pos():
        p=u.MathLibrary.inverse_transform_location(frame,pawn.get_actor_location())
        return [round(i/100,3) for i in (p.x,-p.y,p.z)]
    def input_key(k,pressed):u.SDBWeaponEditorLibrary.send_test_key(pc,k,pressed)
    def face(yaw,pitch=-10):pc.set_control_rotation(u.Rotator(yaw=data['club']['yaw']+yaw,pitch=pitch))
    def snap(name):
        f=out/(name+'.png')
        stamp=f.stat().st_mtime_ns if f.exists() else 0
        u.SystemLibrary.execute_console_command(game,f'HighResShot 1280x720 filename="{f.as_posix()}"',pc)
        deadline=time.monotonic()+9
        while not f.exists() or f.stat().st_mtime_ns==stamp:
            assert time.monotonic()<deadline,name
            yield
        report['shots'].append(name)
    p=pose('Front')
    if globals().get('alley_only'):p=pose('Corner')
    for _ in range(2):
        pawn.set_actor_location_and_rotation(p,u.Rotator(yaw=data['club']['yaw']-90),False,True)
        face(-90)
        yield from pause(1.3)
        while not wp.is_all_streaming_completed():yield
    def tagged(tag):
        obj,=gs.get_all_actors_with_tag(game,tag)
        return obj
    doors={}
    for key in ('Front','Rear'):
        gate=tagged('SDB.Hanbit.Club840.'+key)
        doors[key]=next(c for c in gate.get_components_by_class(u.SceneComponent) if c.get_name()=='LeftHinge')
        report['angles'][key]=0
    guard=tagged('SDB.Hanbit.Club840.Guard')
    assert (guard.get_actor_location()-pose('Front')).length()<290
    assert tagged('SDB.M01.Yard')
    def walk(label,x=None,y=None,brake=1.02):
        note(label)
        target=pose(label) if x is None else point([x,y,1.])
        def distance():
            v=target-pawn.get_actor_location()
            return math.hypot(v.x,v.y)/100.
        def aim():
            r=u.MathLibrary.find_look_at_rotation(pawn.get_actor_location(),target)
            pc.set_control_rotation(u.Rotator(yaw=r.yaw,pitch=-10))
        if distance()>brake:
            aim()
            yield from pause(.18)
            deadline=time.monotonic()+15.
            input_key('W',True)
            try:
                while distance()>brake:
                    for k,c in doors.items():
                        deg=c.get_editor_property('relative_rotation').yaw
                        if abs(deg)>abs(report['angles'][k]):report['angles'][k]=round(deg,1)
                    if time.monotonic()>deadline:
                        yield from snap('Stuck')
                        raise RuntimeError((label,pos()))
                    aim()
                    yield
            finally:input_key('W',False)
            yield from pause(.55)
        report['walk'][label]=pos()
        assert distance()<1.2,(label,pos())
    def vault(label):
        x,y=data['points'][label][:2]
        note(label)
        face(90)
        yield from pause(.6)
        yield from snap(label)
        deadline=time.monotonic()+15
        input_key('W',True)
        try:
            while pos()[1]>y+1.36:
                assert time.monotonic()<deadline,(label,'approach',pos())
                yield
            peak=pos()[2]
            report[label]={'launch':pos()}
            input_key('SpaceBar',True)
            t=gs.get_time_seconds(game)
            photographed=False
            while pos()[1]>y-1.23:
                now=gs.get_time_seconds(game)-t
                if now>.20:input_key('SpaceBar',False)
                peak=max(peak,pos()[2])
                if not photographed and pos()[2]>1.42:
                    photographed=True
                    yield from snap(label+'Up')
                assert time.monotonic()<deadline,(label,'blocked',pos(),peak)
                yield
        finally:
            input_key('SpaceBar',False)
            input_key('W',False)
        yield from pause(.75)
        report[label].update(peak=peak,landing=pos())
        assert pos()[1]<y-.9 and peak>1.28 and pos()[2]<1.2,(label,report[label])
    if not globals().get('alley_only'):
        yield from snap('Guard')
        yield from walk('FrontInside')
        yield from walk('Entry',-5.5,-1.7)
        yield from walk('TurnIn',-1.09,-1.7)
        yield from walk('Hall')
        yield from walk('CounterAisle',3.31,.64)
        yield from walk('Till',5.65,.65)
        yield from walk('Office')
        yield from walk('Return',5.44,1.74)
        for key in ('ExitTurn','Service','Rear'):yield from walk(key)
        face(-90)
        yield from pause(.45)
        yield from snap('Rear')
        yield from walk('RearOutside')
        yield from walk('Yard')
        assert report['angles']['Front']<-45 and report['angles']['Rear']>45
        face(180)
        yield from pause(.5)
        yield from snap('Yard')
        yield from walk('Corner')
    yield from vault('Hurdle')
    yield from walk('Skirt',brake=.83)
    yield from walk('Align',-14.4,-1.94,.77)
    yield from vault('Fence')
    yield from walk('Lane')
    auto=tagged('M01.Review.Car')
    door=u.MathLibrary.inverse_transform_location(frame,u.MathLibrary.transform_location(auto.get_actor_transform(),auto.get_editor_property('driver_door')))
    yield from walk('Car',door.x/100,-door.y/100)
    face(0)
    yield from pause(.5)
    yield from snap('Pickup')
    input_key('F',True)
    yield
    input_key('F',False)
    yield from pause(3.7)
    driver=pc.get_editor_property('vehicle_driver')
    assert driver.vehicle==auto and driver.state==u.SDBVehicleDriverState.DRIVING
    assert len(report['reached'])==len(targets),report['reached']
    report['driving']=True
    report['passed']=True
def run():
    try:
        for step in play():
            if time.monotonic()-started>230:raise TimeoutError(report['current'])
            n=len(report['reached'])
            if game and n<len(targets):
                actor=gs.get_player_pawn(game,0)
                if actor:
                    name,target,radius=targets[n]
                    delta=target-actor.get_actor_location()
                    if math.hypot(delta.x,delta.y)<=radius and abs(delta.z)<240:
                        report['reached'].append(name)
            yield step
    except Exception:report['error']=traceback.format_exc()
    if game and ed.get_game_world()==game:le.editor_request_end_play()
    while game and ed.get_game_world()==game:yield
    if car and u.SystemLibrary.is_valid(car):aa.destroy_actor(car)
    ed.set_level_viewport_camera_info(*view)
    assert original_dirty=={p.get_name() for p in lib.get_dirty_content_packages()}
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
