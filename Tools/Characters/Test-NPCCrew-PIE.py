"""Run in a dedicated Hanbit editor. Moves only the test player; responders control their own cars."""
import json
from pathlib import Path
import time
import traceback
import unreal as u

ed = u.get_editor_subsystem(u.UnrealEditorSubsystem)
level = u.get_editor_subsystem(u.LevelEditorSubsystem)
out = Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir())).parent / '.setup'
report = dict(passed=False, checks=[], samples=[])
g, V = u.GameplayStatics, u.Vector


def save():
    (out / 'NPCCrewPIE.json').write_text(json.dumps(report, indent=2), encoding='utf-8')


def check(value, message):
    if not value:
        raise AssertionError(message)
    report['checks'].append(message)
    save()


def until(ok, timeout, label):
    end = time.monotonic() + timeout
    while not ok():
        if time.monotonic() > end:
            raise AssertionError(label)
        yield


def run():
    level.editor_request_begin_play()
    yield from until(ed.get_game_world, 60, 'PIE start')
    world = ed.get_game_world()
    now = lambda: g.get_time_seconds(world)
    yield from until(lambda: now() >= 5 and g.get_player_pawn(world, 0), 90, 'No pawn')
    pc = g.get_player_controller(world, 0)
    pawn = pc.get_controlled_pawn()
    wanted = pc.get_component_by_class(u.SDBWantedComponent)
    check(wanted and hasattr(u, 'SDBNPCComponent'), 'native crew module')
    cmd = lambda s: u.SystemLibrary.execute_console_command(world, s, pc)
    for name in 'ViewDistance AntiAliasing Shadow GlobalIllumination Reflection PostProcess Texture Effects Foliage Shading Landscape'.split():
        cmd('sg.' + name + 'Quality 2')
    for command in ('r.ScreenPercentage 75','r.AntiAliasingMethod 4','r.VSync 0','t.MaxFPS 0'):
        cmd(command)

    def wait(seconds):
        to = now() + seconds
        yield from until(lambda: now() >= to, seconds * 5 + 10, 'PIE clock')

    def picture(name):
        dest = out / ('NPCCrew-' + name + '-' + str(time.time_ns()) + '.png')
        cmd('Shot ShowUI -nosuffix filename=' + dest.as_posix())
        yield from until(dest.exists, 12, 'capture')
        report[name] = str(dest)
        save()

    tagged = lambda tag: list(g.get_all_actors_with_tag(world, tag))
    citizens = lambda: tagged('SDB.Hanbit.Citizen')
    pawn.set_actor_location(V(-2125,-1140,130),False,True)
    yield from until(lambda: len(citizens()) >= 3, 100, 'streaming street population')
    yield from wait(3)
    check(len(citizens()) > 0, 'citizens spawned')
    ready = lambda p: p.get_component_by_class(u.SDBNPCComponent).get_editor_property('appearance_ready')
    yield from until(lambda: any(ready(p) for p in citizens()), 80, 'streaming MetaHuman appearance')
    report['citizens'] = len(citizens())
    report['appearances'] = sum(bool(p.get_component_by_class(u.SDBNPCComponent).get_editor_property('appearance_ready')) for p in citizens())
    save()
    focus = min((c for c in citizens() if ready(c) and not c.get_attach_parent_actor()), key=lambda a: (a.get_actor_location()-pawn.get_actor_location()).length())
    cmd('Summon /Script/Engine.CameraActor')
    cam = g.get_actor_of_class(world,u.CameraActor)
    if cam:
        pos = focus.get_actor_location()+V(0,0,28)
        eye = pos+focus.get_actor_forward_vector()*265+V(0,0,20)
        cam.set_actor_location_and_rotation(eye,u.MathLibrary.find_look_at_rotation(eye,pos),False,True)
        pc.set_view_target_with_blend(cam,0)
        yield from wait(.12)
        yield from picture('citizen')
        pc.set_view_target_with_blend(pawn,0)
        yield from wait(.4)
    wanted.report_crime(u.SDBCrime.PUBLIC_GUNFIRE)
    yield from until(lambda: tagged('SDB.Police.Patrol'), 45, 'patrol dispatch')
    car = tagged('SDB.Police.Patrol')[0]
    crew = tagged('SDB.Police')
    check(len(crew)==2 and all(p.get_attach_parent_actor()==car for p in crew), 'two seated officers')
    report['crew'] = [p.get_name() for p in crew]
    report['car'] = car.get_name()
    xy = lambda a: [round(a.get_actor_location().x),round(a.get_actor_location().y)]
    last = -1

    def observe():
        nonlocal last
        if now() >= last + .75:
            last = now()
            report['samples'].append([round(now(),2), xy(pawn), xy(car), [xy(p) for p in crew],
                                      [bool(p.get_attach_parent_actor()) for p in crew],round(car.get_velocity().length())])
            save()

    def await_seats(seated, seconds):
        deadline = now()+seconds
        while True:
            observe()
            if all((p.get_attach_parent_actor() == car)==seated for p in crew):
                return
            if now()>deadline:
                raise AssertionError('crew state timed out, seated=' + str(seated))
            yield

    for i in range(3):
        yield from await_seats(False, 45)
        check(car.get_velocity().length()<100, 'stopped on exit ' + str(i))
        if i==0:
            report['officer_visuals'] = [p.get_component_by_class(u.SDBNPCComponent).get_editor_property('appearance_ready') for p in crew]
            pc.set_control_rotation(u.MathLibrary.find_look_at_rotation(pawn.get_actor_location(),car.get_actor_location()))
            yield from picture('exit')
        # Move the player far enough to require driving, staying on the open station road.
        pos = car.get_actor_location()
        sign = 1 if pos.x < 4000 else -1
        pawn.set_actor_location(V(pos.x+sign*6500,180,130),False,True)
        yield from await_seats(True, 22)
        origin = car.get_actor_location()
        yield from until(lambda: (car.get_actor_location()-origin).length()>300, 20, 'vehicle did not resume')
        check(all(p.get_attach_parent_actor()==car for p in crew), 'same crew driving ' + str(i))
    wanted.clear_wanted()
    yield from wait(1)
    check(u.SystemLibrary.is_valid(car) and car.actor_has_tag('SDB.Police.StandDown'), 'visible car retained')
    check(report['appearances']>0 and all(report['officer_visuals']), 'MetaHuman visuals present')
    report['passed']=True


def tick(dt):
    try:
        next(scenario)
        return
    except StopIteration:
        pass
    except Exception:
        report['error']=traceback.format_exc()
        u.log_error(report['error'])
    save()
    u.unregister_slate_post_tick_callback(handle)
    if level.is_in_play_in_editor():
        level.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


assert not level.is_in_play_in_editor() and ed.get_editor_world().get_package().get_name()=='/Game/Maps/L_SDB_HanbitOpenWorld'
u.EditorPythonScripting.set_keep_python_script_alive(True)
scenario=run()
handle=u.register_slate_post_tick_callback(tick)
