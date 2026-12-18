"""QHD High PIE. Use Test-FrontEnd.py with -SDBDemoTest -SDBFeedbackBuild -SDBFeedbackTest."""
import json
import unreal as u


def play(game, pawn, now, key, shot, report, root):
    g, v, m = u.GameplayStatics, u.Vector, u.MathLibrary
    pc = g.get_player_controller(game, 0)
    with (root/".setup/Logs/DemoPIE.log").open("rb") as fh:
        content = b""
        while b"Hanbit loading removed: inputIgnored=0" not in content:
            yield
            content = content[-128:] + fh.read()
    assert set(report["groups"].values()) == {2}
    assert report["display"]["r.ScreenPercentage"] == 75
    assert pawn.get_component_by_class(u.SDBHealthComponent).get_max_health()==200
    state = u.SDBVehicleDriverState
    driver = pc.get_editor_property("vehicle_driver")
    wanted = pc.get_editor_property("wanted")
    clock = u.get_world_subsystem(game,u.SDBHanbitTimeSubsystem)
    clock.set_clock_running(False)
    actions = u.SDBWeaponEditorLibrary
    tagged = lambda name: g.get_all_actors_with_tag(game,name)
    report["checks"] = []
    failures = report["failed"] = []

    def check(name, condition):
        (report["checks"] if condition else failures).append(name)
        u.log("FEEDBACK " + name + " " + str(bool(condition)))

    def wait(delay):
        end = now()+delay
        while now()<end:
            yield

    def until(test, seconds):
        limit = now()+seconds
        while not test() and now()<limit:
            yield

    def tap(button):
        actions.send_test_key(pc,button,True)
        yield
        actions.send_test_key(pc,button,False)
        yield

    def capture(name):
        for _ in range(4):
            yield
        shot(game,name)
        for _ in range(6):
            yield

    def visit(loc, angle=0):
        pawn.set_actor_location_and_rotation(loc,u.Rotator(yaw=angle),False,True)
        pc.set_control_rotation(u.Rotator(yaw=angle,pitch=-7))
        yield from wait(.65)
        yield from until(lambda: u.get_world_subsystem(game,u.WorldPartitionSubsystem).is_all_streaming_completed(),8)
        pawn.set_actor_location(loc,False,True)
        yield from wait(.4)

    def board(car):
        for side,sign in [("driver",-1),("passenger",1)]:
            door = car.get_editor_property(side+"_door")
            pos = m.transform_location(car.get_actor_transform(),door+v(0,sign*16,115))
            yaw = car.get_actor_rotation().yaw - sign*90
            pawn.set_actor_location_and_rotation(pos,u.Rotator(yaw=yaw),False,True)
            pc.set_control_rotation(u.Rotator(yaw=yaw+sign*45,pitch=-16))
            yield from wait(.3)
            yield from tap("F")
            yield from wait(.1)
            if driver.state!=state.ON_FOOT:
                break
        if driver.state==state.ENTERING:
            yield from wait(.7)
            yield from capture("Board"+car.get_name())
        yield from until(lambda: driver.state==state.DRIVING,10)

    def exit_car():
        actions.send_test_key(pc,"SpaceBar",True)
        yield from until(lambda: pawn.get_attach_parent_actor().get_velocity().length()<40,6)
        yield from tap("F")
        actions.send_test_key(pc,"SpaceBar",False)
        yield from wait(.64)
        yield from capture("Exit"+str(len(report["checks"])))
        yield from until(lambda: driver.state==state.ON_FOOT,9)
        assert driver.state==state.ON_FOOT,driver.state

    u.SystemLibrary.execute_console_command(game,"DisableAllScreenMessages")
    clock.set_hour(12)
    yield from visit(v(-6850,-6500,118),-90)
    u.SystemLibrary.execute_console_command(game,"summon /Script/Engine.CameraActor",pc)
    yield
    camera = g.get_actor_of_class(game,u.CameraActor)
    def photo(name,eye,look):
        camera.set_actor_location_and_rotation(eye,m.find_look_at_rotation(eye,look),False,True)
        pc.set_view_target_with_blend(camera,0.)
        yield from wait(.5)
        yield from capture(name)
        pc.set_view_target_with_blend(pawn,0.)
        yield
    yield from photo("Trees",v(-7610,-6650,180),v(-7330,-7540,232))
    yield from photo("Planter",v(-4060,-4340,166),v(-4180,-4755,130))
    pole = min(json.loads((root/"Game/SourceArt/HanbitCity/P5/Placement.json").read_text())["instances"]["GridPole"],
               key=lambda t: (t[0]+44)**2+(t[1]+53)**2)
    pos=v(*[i*100 for i in pole[:3]])
    yield from photo("Pole",pos+v(121,202,122),pos+v(0,0,94))
    yield from visit(v(8050,-2600,119),-90)
    before={c.get_name(): c.get_actor_location() for c in tagged("SDB.Hanbit.Parked")
            if (c.get_actor_location()-v(8000,-6664,40)).length()<950}
    check("Drivable bays at 40 m",len(before)==3)
    # The station facade occludes the player camera here. Keep the player
    # 40 m away and look down the open parking aisle from above the roofs.
    yield from photo("ParkingFar",v(9300,-5850,3910),v(7860,-6664,45))
    report["parked_far"]={name:list(pos.to_tuple()) for name,pos in before.items()}
    yield from visit(v(8050,-6060,119),-90)
    yield from wait(2.)
    cars=sorted([c for c in tagged("SDB.Hanbit.Parked") if (c.get_actor_location()-v(8000,-6664,40)).length()<950],
                key=lambda c: abs(c.get_actor_location().x-7873))
    report["parked"]=[(c.get_name(),list(c.get_actor_location().to_tuple())) for c in cars]
    yield from photo("Parking",v(8710,-6050,192),v(7810,-6650,95))
    check("Three parked cars",len(cars)==3)
    check("Same parked cars without a drop",len(cars)==3 and all(
        c.get_name() in before and (c.get_actor_location()-before[c.get_name()]).length()<5 for c in cars))
    for car in cars:
        yield from board(car)
        if driver.state==state.DRIVING:
            check("Bay transfers ownership",car.actor_has_tag("SDB.Hanbit.Claimed"))
            start=car.get_actor_location()
            actions.send_test_key(pc,"S",True)
            yield from wait(.9)
            actions.send_test_key(pc,"S",False)
            report["bay_motion"]=(car.get_actor_location()-start).length()
            check("Parked car drives",report["bay_motion"]>3)
            yield from exit_car()
            break
    check("Board a static bay","bay_motion" in report)
    if "-sdbparkingtest" in u.SystemLibrary.get_command_line().lower().split():
        yield from visit(v(-20500,0,104),0)
        check("Claimed car survives parking unload",u.SystemLibrary.is_valid(car) and car.actor_has_tag("SDB.Hanbit.Claimed"))
        yield from visit(v(8050,-6060,119),-90)
        check("Claimed bay remains empty",len([c for c in tagged("SDB.Hanbit.Parked")
              if (c.get_actor_location()-v(8000,-6664,40)).length()<950])==2)
        assert not failures, failures
        return
    wanted.clear_wanted()
    yield from visit(v(1200,0,104),0)
    fight=pawn.get_component_by_class(u.SDBFightComponent)
    mover=pawn.get_component_by_class(u.CharacterMoverComponent)
    send=lambda name,down: actions.send_test_key(pc,name,down)
    send("RightMouseButton",True)
    yield from wait(.5)
    check("Guard pose",fight.get_editor_property("move")==u.SDBFightMove.GUARD)
    send("RightMouseButton",False)
    send("W",True)
    send("LeftShift",True)
    yield from until(lambda: mover.get_velocity().length()>460,1.3)
    report["sprint"]=[str(fight.get_editor_property("move")),mover.get_velocity().length()]
    check("Sprint exits melee",fight.get_editor_property("move")==u.SDBFightMove.NONE and mover.get_velocity().length()>340)
    context=u.load_asset("/Game/Input/IMC_Sandbox")
    bindings=context.get_editor_property("default_key_mappings").get_editor_property("mappings")
    crouch=next(str(k.key.get_editor_property("key_name")) for k in bindings if k.action.get_name()=="IA_Crouch"
                and not str(k.key.get_editor_property("key_name")).startswith("Gamepad_"))
    send(crouch,True)
    yield from until(lambda: "slid" in str(mover.get_movement_mode_name()).lower(),1.2)
    check("Slide mode","slid" in str(mover.get_movement_mode_name()).lower())
    yield from wait(.22)
    send("LeftShift",False)
    yield from capture("Slide")
    send(crouch,False)
    send("W",False)
    yield from wait(1.2)
    if mover.is_crouching():
        yield from tap(crouch)
    yield from visit(v(-4560,1070,120),-90)
    wanted.clear_wanted()
    wanted.report_crime(u.SDBCrime.VEHICLE_THEFT)
    yield from until(lambda:wanted.level!=u.SDBWantedLevel.CLEAR,9)
    start=now()
    yield from capture("Stars")
    patrol=lambda:[c for c in tagged("SDB.Police.Patrol") if not c.actor_has_tag("SDB.Police.StandDown")]
    yield from until(lambda:bool(patrol()),15)
    check("Dispatch",bool(patrol()))
    if patrol():
        car=patrol()[0]
        report["dispatch_m"]=round((car.get_actor_location()-pawn.get_actor_location()).length()/100,2)
        yield from until(lambda:not car.get_attached_actors() and car.get_velocity().length()<45,35)
        report["arrival_s"]=now()-start
        yield from board(car)
        check("Patrol handover",driver.state==state.DRIVING and driver.get_editor_property("vehicle")==car)
        wanted.clear_wanted()
        yield from wait(.7)
        check("Patrol retained",u.SystemLibrary.is_valid(car) and car.actor_has_tag("SDB.Hanbit.Claimed") and driver.state==state.DRIVING)
        yield from capture("Patrol")
        if driver.state==state.DRIVING:
            yield from exit_car()
    assert not failures, failures
