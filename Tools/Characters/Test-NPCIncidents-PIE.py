"""Hanbit PIE smoke test for civilian response and free-roam Geumhwa. No saved map edits."""
from pathlib import Path
import math
import json
import time
import traceback
import unreal as u

ed = u.get_editor_subsystem(u.UnrealEditorSubsystem)
level = u.get_editor_subsystem(u.LevelEditorSubsystem)
g = u.GameplayStatics
root = Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir())).parent
out = root / '.setup'
data = json.loads((root / 'Game/Content/Missions/Geumhwa/Mission.json').read_text(encoding='utf-8-sig'))
report = dict(passed=False, checks=[])


def check(ok, name):
    assert ok, name
    report['checks'].append(name)


def until(fn, limit=50):
    deadline=time.monotonic()+limit
    while not fn():
        if time.monotonic()>deadline:
            raise TimeoutError('Timed out after ' + str(report['checks']))
        yield


def run():
    level.editor_request_begin_play()
    yield from until(ed.get_game_world)
    world=ed.get_game_world()
    now=lambda: g.get_time_seconds(world)
    yield from until(lambda: g.get_player_pawn(world,0) and now()>4)
    pc=g.get_player_controller(world,0)
    player=pc.get_controlled_pawn()
    wanted=pc.get_component_by_class(u.SDBWantedComponent)
    actors=lambda tag: g.get_all_actors_with_tag(world,tag)
    pedestrians=lambda: [c for c in actors('SDB.Hanbit.Citizen') if not c.get_attach_parent_actor()]
    def wait(t):
        end=now()+t
        yield from until(lambda: now()>=end)

    def photo(name):
        dest=out/('NPC-'+name+'-'+str(time.time_ns())+'.png')
        u.SystemLibrary.execute_console_command(world,'Shot ShowUI -nosuffix filename='+dest.as_posix(),pc)
        yield from until(dest.exists,12)
        report[name]=dest.name

    # Use a level sidewalk, away from the station stairs and canopy.
    player.set_actor_location(u.Vector(24400,910,118),False,True)
    yield from until(lambda: len(pedestrians())>=10,120)
    yield from until(lambda: all(c.get_component_by_class(u.SDBNPCComponent).get_editor_property('appearance_ready') for c in pedestrians()),90)
    check(len(pedestrians())>=3,'crowd loaded')
    def state(c):
        return str(c.get_editor_property('state')).split(':')[0].split('.')[-1]
    people=pedestrians()[:10]
    for i,c in enumerate(people):
        a = math.tau*i/len(people)
        c.set_actor_location_and_rotation(player.get_actor_location()+u.Vector(540*math.cos(a),540*math.sin(a),0),
            u.Rotator(yaw=math.degrees(a)+180),False,True)
    for c in people:
        g.apply_damage(c,1,pc,player,None)
    report['react']=[state(c) for c in people]
    check(len(set(report['react']))>=2,'distinct civilian reactions')
    end=now()+18.
    while now()<end:
        callers=[c for c in pedestrians() if 'CALLING' in state(c)]
        if callers and 'call' not in report:
            check(len(callers)==1,'one phone call for same incident')
            pc.set_control_rotation(u.MathLibrary.find_look_at_rotation(player.get_actor_location(),callers[0].get_actor_location()))
            yield from photo('call')
        if wanted.level!=u.SDBWantedLevel.CLEAR:
            break
        yield
    report['reported']=wanted.level!=u.SDBWantedLevel.CLEAR
    wanted.clear_wanted()
    check(not actors('SDB.Gang.Vehicle'),'no territory at station')
    frame=u.Transform(location=u.Vector(*data['club']['origin']),rotation=u.Rotator(yaw=data['club']['yaw']))
    def point(x,y):
        return u.MathLibrary.transform_location(frame,u.Vector(x,y,108))
    for _ in range(2):
        player.set_actor_location(point(-550,1250),False,True)
        yield from wait(2)
        wp=u.get_world_subsystem(world,u.WorldPartitionSubsystem)
        yield from until(wp.is_all_streaming_completed,80)
    yield from until(lambda: actors('SDB.Gang.Vehicle'),30)
    car=actors('SDB.Gang.Vehicle')[0]
    members=[p for p in g.get_all_actors_of_class(world,u.Pawn) if
             p.get_component_by_class(u.SDBNPCComponent) and
             p.get_component_by_class(u.SDBNPCComponent).get_editor_property('group')==u.SDBNPCGroup.GANG]
    check(len(members)==2,'two local gang members')
    yield from until(lambda: all(p.get_component_by_class(u.SDBNPCComponent).get_editor_property('appearance_ready')
                                 for p in members),30)
    check(True,'gang MetaHuman visuals present')
    player.set_actor_location(point(-550,480),False,True)
    yield from wait(.6)
    wanted.report_crime(u.SDBCrime.VEHICLE_THEFT)
    check(not wanted.is_report_pending(),'police dispatch blocked')
    player.set_actor_location(point(-550,1290),False,True)
    yield from wait(.8)
    player.set_actor_location(point(-520,5800),False,True)
    start=car.get_actor_location()
    end=now()+25
    report["approach"]=[]
    sample=now()
    while now()<end and not all(p.get_attach_parent_actor()==car for p in members):
        if now()>=sample:
            def xy(p):
                q=u.MathLibrary.inverse_transform_location(frame,p.get_actor_location())
                return [round(q.x),round(q.y)]
            report['approach'].append([xy(p) for p in members])
            sample=now()+1
        yield
    report['gang_seated']=[p.get_attach_parent_actor()==car for p in members]
    report['gang_locations']=[str(p.get_actor_location()) for p in members]
    report['gang_car']=str(car.get_actor_location())
    check(all(report['gang_seated']),'both gang members boarded their own car')
    report['departure']=[]
    for _ in range(18):
        yield from wait(.75)
        report['departure'].append([xy(car),round(car.get_velocity().length()),
                                    [p.get_attach_parent_actor()==car for p in members]])
        if (car.get_actor_location()-start).length()>350:
            break
    check((car.get_actor_location()-start).length()>350 and all(p.get_attach_parent_actor()==car for p in members),
          'gang car departed with same pair')
    check(not actors('SDB.Police.Patrol') or all(c.actor_has_tag('SDB.Police.StandDown') for c in actors('SDB.Police.Patrol')),'no police during gang pursuit')
    check(report['reported'] and 'call' in report,'civilian report dispatched police')
    report['passed']=True


def tick(_dt):
    try:
        next(scenario)
        return
    except StopIteration:
        pass
    except Exception:
        report['error']=traceback.format_exc()
        u.log_error(report['error'])
    (out/'NPCIncidentsPIE.json').write_text(json.dumps(report,indent=2),encoding='utf-8')
    u.unregister_slate_post_tick_callback(handle)
    if level.is_in_play_in_editor():
        level.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


assert not level.is_in_play_in_editor() and ed.get_editor_world().get_package().get_name()=='/Game/Maps/L_SDB_HanbitOpenWorld'
u.EditorPythonScripting.set_keep_python_script_alive(True)
scenario=run()
handle=u.register_slate_post_tick_callback(tick)
