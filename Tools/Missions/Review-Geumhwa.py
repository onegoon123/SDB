"""PIE content rehearsal. Run with a clean Hanbit level and no other PIE session."""
from pathlib import Path
import unreal as u
import runpy,json,traceback,time
module=runpy.run_path(str(Path(__file__).with_name('Setup-Geumhwa.py')),run_name='settings')
data,pose,ed,aa,load,assets=[module[k] for k in ('data','pose','ed','aa','load','assets')]
scenes={s['id']:load(s['sequence'].split('.')[0]) for s in data['stages'] if 'sequence' in s}
partner_class=assets.load_blueprint_class(data['partner'].split('.')[0])
le=u.get_editor_subsystem(u.LevelEditorSubsystem)
gs=u.GameplayStatics
out=Path(globals().get('output',u.Paths.project_saved_dir()+'MissionReview'))
out.mkdir(parents=True,exist_ok=True)
status=out/'Review.json'
report={'shots':[]}
def update(state):
    report['state']=state
    status.write_text(json.dumps(report,ensure_ascii=False,indent=2),encoding='utf-8')
def pause(seconds):
    end=gs.get_time_seconds(game)+seconds
    while gs.get_time_seconds(game)<end:yield
def rehearsal():
    global game
    le.editor_request_begin_play()
    while not ed.get_game_world():yield
    game=ed.get_game_world()
    while gs.get_time_seconds(game)<4 or not gs.get_player_pawn(game,0):yield
    pawn=gs.get_player_pawn(game,0)
    pc=gs.get_player_controller(game,0)
    if hasattr(u,'SDBMissionComponent'):
        live=pc.get_component_by_class(u.SDBMissionComponent)
        if live:live.set_component_tick_enabled(False)
    streaming=u.get_world_subsystem(game,u.WorldPartitionSubsystem)
    def place(p,yaw):
        rot=u.Rotator(yaw=yaw)
        pawn.set_actor_location_and_rotation(p,rot,False,True)
        pc.set_control_rotation(rot)
    def jump(p,yaw):
        place(p,yaw)
        yield from pause(1.3)
        while not streaming.is_all_streaming_completed():yield
        place(p,yaw)
        yield from pause(.75)
    def snap(name):
        path=out/(name+'.png')
        old=path.stat().st_mtime if path.exists() else 0
        u.SystemLibrary.execute_console_command(game,f'HighResShot 1600x900 filename="{path.as_posix()}"',pc)
        while not path.exists() or path.stat().st_mtime==old:yield
        report['shots'].append(name)
        update(name)
    cast=gs.get_all_actors_of_class(game,partner_class)
    report['partner']=len(cast)
    def board(key):
        cars=gs.get_all_actors_with_tag(game,'M01.Review.'+key)
        if not cars:
            report[key]='missing'
            return
        car=cars[0]
        driver=pc.get_editor_property('vehicle_driver')
        door=car.get_editor_property('driver_door')
        target=u.MathLibrary.transform_location(car.get_actor_transform(),door+u.Vector(0,-30,115))
        place(target,car.get_actor_rotation().yaw)
        yield from pause(1.)
        send=u.SDBWeaponEditorLibrary.send_test_key
        send(pc,'F',True)
        yield
        send(pc,'F',False)
        yield from pause(3.8)
        report[key]=[str(driver.state),list(car.get_actor_location().to_tuple()),str(driver.vehicle==car)]
        yield from snap(key)
        if driver.state==u.SDBVehicleDriverState.DRIVING:
            send(pc,'F',True)
            yield
            send(pc,'F',False)
            yield from pause(3.6)
            report[key].append(str(driver.state))
    for s in data['stages']:
        if 'sequence' not in s or (globals().get("vault_only") and s['id']!='Escape'):continue
        name=s['id']
        update(name)
        loc=pose(s['point'])
        if name=='End':loc.z+=90
        yield from jump(loc,90)
        if cast:
            at=s.get('partnerPoint','Jun')
            angle=data['points'][at][3]+(0 if at in data['worldPoints'] else data['club']['yaw'])
            cast[0].set_actor_location_and_rotation(pose(at) if name!='End' else loc+u.Vector(108,0,-88),u.Rotator(yaw=angle if name!='End' else 180),False,True)
        report[name]=list(pawn.get_actor_location().to_tuple())
        seq=scenes[name]
        player,actor=u.LevelSequencePlayer.create_level_sequence_player(game,seq,u.MovieSceneSequencePlaybackSettings())
        player.play()
        for i,shot in enumerate(data['scenes'][s['scene']]):
            while player.is_playing() and player.get_current_time().time.frame_number.value < (shot['at']+.55)*30:yield
            assert player.get_active_camera_component(),name
            yield from snap(name+str(i))
        player.stop()
        actor.destroy_actor()
        yield from pause(.35)
        if name=='Meet':yield from board('StationCar')
        if name=='Escape':
            yaw=data['club']['yaw']+90
            yield from jump(module['point']([-14.43,7.95,1.08]),yaw)
            yield from snap('Hurdle')
            key=u.SDBWeaponEditorLibrary.send_test_key
            key(pc,'W',True)
            deadline=gs.get_time_seconds(game)+3
            while (pawn.get_actor_location()-pose('Hurdle')).length()>171 and gs.get_time_seconds(game)<deadline:yield
            report['takeoff']=list(u.MathLibrary.inverse_transform_location(module['frame'],pawn.get_actor_location()).to_tuple())
            key(pc,'SpaceBar',True)
            yield from pause(.46)
            key(pc,'SpaceBar',False)
            yield from pause(1.18)
            key(pc,'W',False)
            yield from pause(.45)
            report['vault']=list(u.MathLibrary.inverse_transform_location(module['frame'],pawn.get_actor_location()).to_tuple())
            yield from snap('Over')
            yield from board('EscapeCar')
    assert report['partner']==1
    assert report['vault'][1]>-340,report['vault']
    for k in (['EscapeCar'] if globals().get('vault_only') else ['StationCar','EscapeCar']):
        assert 'DRIVING' in report[k][0] and report[k][2]=='True' and 'ON_FOOT' in report[k][-1],report[k]
    report['passed']=True
    le.editor_request_end_play()
    while ed.get_game_world():yield
previews=[]
def run():
    try:
        for asset,key,yaw in [('partner','Jun',-80),('vehicle','StationCar',180),('vehicle','EscapeCar',data['club']['yaw'])]:
            cls=assets.load_blueprint_class(data[asset].split('.')[0])
            preview=aa.spawn_actor_from_class(cls,pose(key),u.Rotator(yaw=yaw),False)
            assert preview
            previews.append(preview)
            preview.tags=list(preview.tags)+['M01.Review.'+key]
        yield from rehearsal()
    except Exception:
        report['error']=traceback.format_exc()
    if ed.get_game_world():le.editor_request_end_play()
    while ed.get_game_world():yield
    for a in previews:
        if u.SystemLibrary.is_valid(a):aa.destroy_actor(a)
    update('done')
def tick(dt):
    try:next(work);return
    except StopIteration:pass
    except Exception:
        report['error']=traceback.format_exc()
        update('error')
    u.unregister_slate_post_tick_callback(handle)
update('start')
work=run()
handle=u.register_slate_post_tick_callback(tick)
