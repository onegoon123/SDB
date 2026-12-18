"""Rendered Hanbit regression via Test-FrontEnd.py -SDBDemoTest -SDBStreetTest -abslog=<root>/.setup/Logs/Street.log."""
import unreal as u
import traceback
import runpy
def play(game,pawn,now,key,shot,report,root):
    g,v,m = u.GameplayStatics,u.Vector,u.MathLibrary
    pc=g.get_player_controller(game,0)
    wanted=pc.get_editor_property("wanted")
    gun=pc.get_editor_property("weapons")
    send=lambda button,down:u.SDBWeaponEditorLibrary.send_test_key(pc,button,down)
    def wait(delay):
        end=now()+delay
        while now()<end: yield
    def until(cond,t):
        end=now()+t
        while not cond() and now()<end: yield
    def record(k,info):
        report[k]=info
        u.log("STREET_TEST "+k+" "+str(info))
    with (root/".setup/Logs/Street.log").open("rb") as fh:
        data=b""
        while b"Hanbit loading removed: inputIgnored=0" not in data:
            yield
            data=data[-128:]+fh.read()
    yield from wait(1.)
    assert set(report["groups"].values())=={2} and report["display"]["r.ScreenPercentage"]==75
    clock=u.get_world_subsystem(game,u.SDBHanbitTimeSubsystem)
    clock.set_clock_running(False)
    clock.set_hour(12.)
    clock.set_weather(u.SDBWeather.CLEAR, True)
    u.SystemLibrary.execute_console_command(game,"DisableAllScreenMessages",pc)
    try:
        walkers=[c for c in g.get_all_actors_with_tag(game,"SDB.Hanbit.Citizen") if c.actor_has_tag("Walker")]
        walkers.sort(key=lambda c:(c.get_actor_location()-pawn.get_actor_location()).length())
        c=walkers[0]
        pos=c.get_actor_location()
        f=c.get_actor_forward_vector()
        pawn.set_actor_location_and_rotation(pos+f*208,u.Rotator(yaw=c.get_actor_rotation().yaw+180),False,True)
        pc.set_control_rotation(u.Rotator(yaw=c.get_actor_rotation().yaw+180))
        u.SystemLibrary.execute_console_command(game,"summon /Script/Engine.CameraActor",pc)
        yield
        camera=g.get_actor_of_class(game,u.CameraActor)
        pc.set_view_target_with_blend(camera,0.)
        def state():return c.get_editor_property("state").name
        record("beforeGuard",[state(),str(gun.weapon_state)])
        send("RightMouseButton",True)
        end=now()+1.2
        while now()<end:
            pos=c.get_actor_location()
            eye=pos+f*130+v(0,0,35)
            camera.set_actor_location_and_rotation(eye,m.find_look_at_rotation(eye,pos+v(0,0,23)),False,True)
            yield
            if state()!="WALKING": break
        record("guard",[state(),str(gun.weapon_state),gun.is_aiming(),str(pc.get_editor_property("fight").get_editor_property("move"))])
        shot(game,"Guard")
        yield from wait(.22)
    except Exception: record("guardError",traceback.format_exc())
    finally:
        send("RightMouseButton",False)
        pc.set_view_target_with_blend(pawn,0.)
    def people(tag="Walker"):
        return [a for a in g.get_all_actors_with_tag(game,"SDB.Hanbit.Citizen") if a.actor_has_tag(tag)]

    def frame(actor,name):
        pc.set_view_target_with_blend(camera,0.)
        for i in range(9):
            center=actor.get_actor_location()+v(0,0,18)
            eye=center+actor.get_actor_forward_vector()*184+actor.get_actor_right_vector()*95+v(0,0,31)
            camera.set_actor_location_and_rotation(eye,m.find_look_at_rotation(eye,center),False,True)
            if i==5: shot(game,name)
            yield
        pc.set_view_target_with_blend(pawn,0.)

    record("day",[len(people()),len(people("Driver"))])
    def browsing():
        return [a for a in people() if any(x.component_has_tag("SDB.Phone") and x.is_visible()
            for x in a.get_components_by_class(u.StaticMeshComponent))]
    yield from until(browsing,13.)
    record("phones",len(browsing()))
    if browsing():
        yield from wait(.53)
        if browsing():
            yield from frame(browsing()[0],"Phone")
    clock.set_weather(u.SDBWeather.RAIN, True)
    yield from wait(1.35)
    umbrellas=[a for a in people() if a.has_umbrella()]
    record("rain",len(umbrellas))
    if umbrellas:
        yield from frame(min(umbrellas,key=lambda x:(x.get_actor_location()-pawn.get_actor_location()).length()),"Rain")
    clock.set_weather(u.SDBWeather.CLEAR, True)
    yield from wait(.6)
    record("dry",sum(a.has_umbrella() for a in people()))
    clock.set_hour(2.)
    yield from wait(3.6)
    record("night",[len(people()),len(people("Driver"))])
    clock.set_hour(12.)
    yield from wait(1.6)
    pairs=[a for a in people() if a.is_chatting()]
    record("talking",len(pairs))
    if pairs:
        yield from frame(pairs[0],"Chat")
    if "-sdbstreetarrest" in u.SystemLibrary.get_command_line().lower().split():
        exercise=runpy.run_path(str(root/"Tools/Characters/Test-Taser-PIE.py"))["exercise"]
        data=report["police"]={"groups":report["groups"],"display":report["display"]}
        yield from exercise(game,pc,pawn,data,lambda name: shot(game,name),city=True)
        assert data["passed"]
        pawn=pc.get_controlled_pawn()
    def teleport(pos):
        pawn.set_actor_location(pos,False,True)
        yield from wait(.7)
        yield from until(lambda:u.get_world_subsystem(game,u.WorldPartitionSubsystem).is_all_streaming_completed(),7)
        pawn.set_actor_location(pos,False,True)
        yield from wait(.4)
    wanted.clear_wanted()
    target=next(s for s in g.get_all_actors_of_class(game,u.SDBHideout) if s.get_editor_property("site_id")==4)
    transform=target.get_actor_transform()
    yield from teleport(m.transform_location(transform,v(1080,5100,108)))
    wanted.report_crime(u.SDBCrime.KILL_CITIZEN)
    yield from until(lambda:wanted.level!=u.SDBWantedLevel.CLEAR,8)
    record("outside",str(wanted.level))
    pawn.set_actor_location(m.transform_location(transform,v(1080,1450,108)),False,True)
    yield from wait(1.)
    record("inside",[str(wanted.level),list(pawn.get_actor_location().to_tuple())])
    if wanted.level!=u.SDBWantedLevel.CLEAR:
        posts=target.get_editor_property("posts")
        pp=posts[0]+v(0,140,0)
        pawn.set_actor_location(m.transform_location(transform,pp),False,True)
        yield from wait(1.1)
        record("byGuard",[str(wanted.level),list(pawn.get_actor_location().to_tuple())])
    shot(game,"Inside")
    yield from wait(.5)

    wanted.clear_wanted()
    yield from teleport(v(-4660,1180,110))
    cars=g.get_all_actors_with_tag(game,"SDB.Station.Sedan")
    assert cars
    car=cars[0]
    car.set_actor_location_and_rotation(v(-4560,805,55),u.Rotator(yaw=180),False,True)
    yield from wait(1.2)
    door=car.get_editor_property("driver_door")
    here=m.transform_location(car.get_actor_transform(),door+v(0,-30,115))
    pawn.set_actor_location_and_rotation(here,u.Rotator(yaw=-90),False,True)
    pc.set_control_rotation(u.Rotator(yaw=93,pitch=-5))
    yield from wait(.5)
    shot(game,"ClinicService")
    yield from wait(.25)
    pc.set_control_rotation(u.Rotator(yaw=-58,pitch=-17))
    yield from wait(.8)
    shot(game,"ClinicDoor")
    record("clinic",[list(pawn.get_actor_location().to_tuple()),list(car.get_actor_location().to_tuple()),car.get_velocity().length()])
    yield from wait(.18)
    send("F",True)
    yield
    send("F",False)
    for i in range(14): yield
    record("interact",[g.is_game_paused(game),str(pc.get_editor_property("vehicle_driver").state)])
    shot(game,"AfterF")
    for i in range(12): yield

    driver=pc.get_editor_property("vehicle_driver")
    if driver.state!=u.SDBVehicleDriverState.ON_FOOT:
        yield from until(lambda:driver.state==u.SDBVehicleDriverState.DRIVING,8)
        send("H",True)
        yield
        send("H",False)
        yield from wait(.5)
        # Run the real chassis collision path against a second parked vehicle.
        others=[a for a in g.get_all_actors_of_class(game,u.SDBDrivableVehicle)
            if a!=car and not a.get_controller() and not a.actor_has_tag("SDB.Hanbit.TrafficCar")]
        panes=[x for x in car.get_components_by_class(u.StaticMeshComponent) if x.component_has_tag("SDB.Vehicle.WindowPane")]
        record("panes",len(panes))
        if others and panes:
            other=others[0]
            yaw=u.Rotator(yaw=0.)
            car.set_actor_location_and_rotation(v(-5140,0,54),yaw,False,True)
            other.set_actor_location_and_rotation(v(-4490,0,54),u.Rotator(yaw=180),False,True)
            yield from wait(.4)
            def broken():
                return sum(x.get_collision_response_to_channel(u.CollisionChannel.ECC_VISIBILITY)==
                           u.CollisionResponseType.ECR_IGNORE for x in panes)
            before=broken()
            car.get_component_by_class(u.SkeletalMeshComponent).set_physics_linear_velocity(v(2590,0,0))
            yield from until(lambda:broken()>before,1.5)
            record("broken",broken()-before)
            shot(game,"Crash")
            yield from wait(.35)
    assert report["guard"][0]=="WALKING" and "HOLSTERED" in report["guard"][1] and "GUARD" in report["guard"][3],report.get("guardError")
    assert report["day"][0]>report["night"][0] and report["day"][1]>report["night"][1]
    assert report["rain"]>0 and report["dry"]==0 and report["phones"]>0
    assert report["inside"][0]==report["outside"]==report["byGuard"][0]
    assert not report["interact"][0] and driver.state!=u.SDBVehicleDriverState.ON_FOOT
    assert report["broken"]>0
