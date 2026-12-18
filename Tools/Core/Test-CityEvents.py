"""Run Test-FrontEnd.py with -SDBDemoTest -SDBEventsTest -SDBFeedbackBuild and -abslog=<root>/.setup/Logs/Events.log."""
import unreal as u


def play(game, pawn, now, key, shot, report, root):
    g = u.GameplayStatics
    pc = g.get_player_controller(game, 0)
    with (root / ".setup/Logs/Events.log").open("rb") as fh:
        content = b""
        while b"Hanbit loading removed: inputIgnored=0" not in content:
            yield
            content = content[-128:] + fh.read()
    assert set(report["groups"].values()) == {2}
    assert report["display"]["r.ScreenPercentage"] == 75
    send = u.SDBWeaponEditorLibrary.send_test_key

    def tap(button):
        for down in (True, False):
            send(pc, button, down)
            yield

    def menu(*buttons):
        for button in buttons:
            key(button, game)
            yield
            yield

    def wait(seconds):
        end = now() + seconds
        while now() < end:
            yield

    def capture(name):
        for _ in range(5):
            yield
        shot(game, name)
        for _ in range(10):
            yield

    def crew():
        return [p for p in g.get_all_actors_of_class(game, u.Pawn)
                if (npc := p.get_component_by_class(u.SDBNPCComponent)) and
                npc.get_editor_property("group") == u.SDBNPCGroup.GANG]

    u.SystemLibrary.execute_console_command(game, "DisableAllScreenMessages", pc)
    driver = pc.get_component_by_class(u.SDBVehicleDriverComponent)


    progress = u.get_game_instance_subsystem(g.get_game_instance(game), u.SDBHideoutProgress)
    wanted = pc.get_component_by_class(u.SDBWantedComponent)
    clock = u.get_world_subsystem(game,u.SDBHanbitTimeSubsystem)
    clock.set_clock_running(False)
    clock.set_hour(12)
    v,m=u.Vector,u.MathLibrary
    missed=report["failures"]=[]
    def check(name,ok,detail):
        report[name]=detail
        u.log("CITY_CHECK "+name+" "+str(ok)+" "+str(detail))
        if not ok: missed.append(name)
    def until(fn,seconds):
        end=now()+seconds
        while not fn() and now()<end: yield
    def visit(pos,yaw=0):
        pawn.set_actor_location_and_rotation(pos,u.Rotator(yaw=yaw),False,True)
        pc.set_control_rotation(u.Rotator(yaw=yaw,pitch=-5))
        yield from wait(.65)
        yield from until(lambda:u.get_world_subsystem(game,u.WorldPartitionSubsystem).is_all_streaming_completed(),10)
        pawn.set_actor_location(pos,False,True)
        yield from wait(.65)
    def shop(row):
        yield from tap("Gamepad_Special_Right")
        yield from menu("Down","Enter",*(["Down"]*row),"Enter")
        yield from capture("Shop"+str(row))
        yield from menu("Gamepad_FaceButton_Right","Gamepad_FaceButton_Right")
        for _ in range(5): yield
        assert not g.is_game_paused(game)
    tagged=lambda tag:g.get_all_actors_with_tag(game,tag)
    yield from visit(v(-1550,-2020,112),-90)
    yield from tap("One")
    yield from wait(1.65)
    send(pc,"RightMouseButton",True)
    yield from wait(.85)
    yield from capture("Market")
    yield from tap("F")
    if g.is_game_paused(game):
        yield from menu("Gamepad_FaceButton_Right","Gamepad_FaceButton_Right")
    yield from wait(.7)
    yield from capture("Alarm")
    check("market",progress.cash==32000 and wanted.level==u.SDBWantedLevel.SUBDUE,[progress.cash,str(wanted.level)])
    yield from tap("F")
    check("cooldown",progress.cash==32000,progress.cash)
    send(pc,"RightMouseButton",False)
    wanted.clear_wanted()
    yield from tap("Q")
    yield from wait(1.4)
    sites={s.get_editor_property("site_id"):s for s in g.get_all_actors_of_class(game,u.SDBHideout)}
    target=sites[8]
    transform=target.get_actor_transform()
    yield from visit(m.transform_location(transform,v(-480,2600,108)))
    yield from until(lambda:len(crew())==16,12)
    start=progress.cash
    for member in crew(): g.apply_damage(member,1000,pc,pawn,None)
    yield from wait(.6)
    check("bounty",progress.cash==start+15000,progress.cash-start)
    stash=m.inverse_transform_location(transform,target.loot_position())
    pawn.set_actor_location(m.transform_location(transform,v(stash.x,stash.y+125,108)),False,True)
    yield from wait(.45)
    yield from tap("F")
    yield from wait(.38)
    wanted.clear_wanted()
    yield from visit(v(-4560,1070,109),-90)
    start=progress.cash
    yield from shop(7)
    check("clothes",progress.cash==start-18000,[start,progress.cash])
    yield from capture("Clothes")
    start=progress.cash
    yield from shop(8)
    check("owned",progress.cash==start-85000 and len(tagged("SDB.Owned"))==1,[start,progress.cash])
    yield from shop(8)
    check("duplicate",progress.cash==start-85000 and len(tagged("SDB.Owned"))==1,progress.cash)
    people=[a for a in tagged("Walker") if a.get_component_by_class(u.SDBHealthComponent)]
    if people:
        patient=min(people,key=lambda a:(a.get_actor_location()-pawn.get_actor_location()).length())
        point=patient.get_actor_location()
        pawn.set_actor_location(point+v(0,230,10),False,True)
        pc.set_control_rotation(u.Rotator(yaw=-90,pitch=-8))
        health=patient.get_component_by_class(u.SDBHealthComponent)
        g.apply_damage(patient,45,None,None,None)
        yield from until(lambda:tagged("SDB.Rescue"),9)
        check("ambulance",bool(tagged("SDB.Rescue")),len(tagged("SDB.Rescue")))
        if tagged("SDB.Rescue"):
            van=tagged("SDB.Rescue")[0]
            u.SystemLibrary.execute_console_command(game,"summon /Script/Engine.CameraActor",pc)
            yield
            camera=g.get_actor_of_class(game,u.CameraActor)
            pc.set_view_target_with_blend(camera,0.)
            end=now()+39
            seen=False
            while now()<end and u.SystemLibrary.is_valid(patient) and u.SystemLibrary.is_valid(van) and health.get_health()<health.get_max_health():
                p=van.get_actor_location()
                eye=p+van.get_actor_forward_vector()*425+van.get_actor_right_vector()*360+v(0,0,212)
                camera.set_actor_location_and_rotation(eye,m.find_look_at_rotation(eye,p+v(0,0,68)),False,True)
                if not seen and now()>end-37:
                    seen=True
                    shot(game,"Rescue")
                yield
            check("treatment",u.SystemLibrary.is_valid(patient) and health.get_health()==health.get_max_health(),
                  [health.get_health() if u.SystemLibrary.is_valid(patient) else -1,now()-end+39])
            pc.set_view_target_with_blend(pawn,0.)
    else: missed.append("walkers")
    wanted.clear_wanted()
    yield from visit(v(24400,910,118))
    state=u.SDBVehicleDriverState
    timeout=now()+35
    tries={}
    while driver.state==state.ON_FOOT and now()<timeout:
        options=[c for c in tagged("SDB.Hanbit.TrafficCar") if c.get_velocity().length()<35 and
                 (c.get_actor_location()-pawn.get_actor_location()).length()<15400 and tries.get(c,0)<3 and
                 any(a.actor_has_tag("Driver") for a in c.get_attached_actors())]
        if not options:
            yield from wait(.2)
            continue
        car=min(options,key=lambda c:(tries.get(c,0),(c.get_actor_location()-pawn.get_actor_location()).length()))
        tries[car]=tries.get(car,0)+1
        point=m.transform_location(car.get_actor_transform(),car.get_editor_property("driver_door")+v(0,-15,115))
        yaw=car.get_actor_rotation().yaw+90
        pawn.set_actor_location_and_rotation(point,u.Rotator(yaw=yaw),False,True)
        pc.set_control_rotation(u.Rotator(yaw=yaw-24,pitch=-13))
        yield from wait(.6)
        if car not in tagged("SDB.Hanbit.TrafficCar") or car.get_velocity().length()>40: continue
        yield from tap("F")
        if g.is_game_paused(game):
            yield from menu("Gamepad_FaceButton_Right","Gamepad_FaceButton_Right")
    yield from until(lambda:driver.state==state.DRIVING,10)
    check("stolen",driver.state==state.DRIVING and car.actor_has_tag("SDB.Stolen"),str(driver.state))
    if driver.state==state.DRIVING:
        yield from tap("X")
        yield from wait(.36)
        yield from capture("Hazard")
        yield from tap("F")
        yield from until(lambda:driver.state==state.ON_FOOT,10)
        yield from wait(1.1)
        wanted.clear_wanted()
        yield from wait(.5)
        start=progress.cash
        yield from shop(6)
        check("sale",progress.cash==start+24000 and not u.SystemLibrary.is_valid(car),[start,progress.cash])
    assert not missed,missed
