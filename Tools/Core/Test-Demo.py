"""Run Test-FrontEnd.py with -SDBDemoTest and -abslog=<root>/.setup/Logs/DemoPIE.log."""
import runpy
from types import SimpleNamespace

import unreal as u


def play(game, pawn, now, key, shot, report, root):
    g = u.GameplayStatics
    pc = g.get_player_controller(game, 0)
    glass = "-sdbglasstest" in u.SystemLibrary.get_command_line().lower().split()
    log = "Glass.log" if glass else "DemoPIE.log"
    with (root / ".setup/Logs" / log).open("rb") as fh:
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
    car = g.get_all_actors_with_tag(game, "SDB.Station.Sedan")[0]

    def board():
        door = car.get_editor_property("driver_door")
        where = u.MathLibrary.transform_location(car.get_actor_transform(), door + u.Vector(0,-30,115))
        pawn.set_actor_location(where,False,True)
        pc.set_control_rotation(u.Rotator(yaw=car.get_actor_rotation().yaw,pitch=-6))
        yield from wait(.8)
        if glass:
            yield from capture("Boarding")
        yield from tap("F")
        end = now()+12.
        while driver.state!=u.SDBVehicleDriverState.DRIVING:
            assert now()<end, str(driver.state)
            yield
        yield from wait(.55)

    if "-sdbdriveaudio" in u.SystemLibrary.get_command_line().lower().split():
        yield from board()
        mixer = u.AudioMixerLibrary
        mixer.start_recording_output(game, 8.)
        yield from wait(1.)
        yield from tap("H")
        yield from wait(.9)
        yield from tap("T")
        yield from capture("Radio")
        yield from wait(3.5)
        yield from tap("Gamepad_RightThumbstick")
        yield from capture("Silent")
        yield from wait(.8)
        mixer.stop_recording_output(game, u.AudioRecordingExportType.WAV_FILE, "HanbitDrive", "Demo")
        yield from wait(2.)
        report["audio"] = "Demo/HanbitDrive.wav"
        return

    nav = pc.get_component_by_class(u.SDBNavigationComponent)
    progress = u.get_game_instance_subsystem(g.get_game_instance(game), u.SDBHideoutProgress)
    wanted = pc.get_component_by_class(u.SDBWantedComponent)
    sites = {s.get_editor_property("site_id"): s for s in g.get_all_actors_of_class(game, u.SDBHideout)}
    report["counts"] = [len(sites[i].get_editor_property("posts")) for i in range(1,11)]
    assert report["counts"] == [12,5,12,4,14,10,10,16,10,12]
    report["cash"] = [progress.cash]
    assert progress.cash == 0
    yield from capture("Start")
    if glass:
        yield from tap("Gamepad_Special_Right")
        assert g.is_game_paused(game)
        yield from menu("Left", "Enter")
        yield from capture("Quit")
        yield from menu("Enter", "Left", "Enter", "Gamepad_RightShoulder")
        yield from menu(*(["Down"] * 11))
        yield from capture("InGameGraphics")
        yield from menu("Down", "Left", "Left", "Enter")
        yield from capture("BenchmarkLock")
        yield from menu("Up", "Gamepad_FaceButton_Right")
        assert not g.is_game_paused(game)

    yield from tap("M")
    yield from tap("MouseScrollUp")
    yield from tap("MouseScrollUp")
    yield from tap("MouseScrollUp")
    yield from capture("District")
    yield from tap("M")
    yield from tap("Gamepad_Special_Right")
    assert g.is_game_paused(game)
    yield from capture("Pause")
    yield from menu("Down", "Enter", "Enter")
    yield from capture("Empty")
    assert progress.cash == 0
    yield from menu("Gamepad_FaceButton_Right", "Gamepad_DPad_Right", "Enter")
    yield from capture("Places")
    yield from menu("Gamepad_FaceButton_Bottom")
    assert nav.has_destination and not g.is_game_paused(game)
    assert (nav.destination-sites[4].get_actor_location()).length() < 50
    yield from tap("M")
    yield from capture("City")
    yield from tap("M")
    if glass:
        yield from capture("EdgePin")
    for ident, button, total in [(4,"F",45000), (8,"Gamepad_FaceButton_Top",260000)]:
        target = sites[ident]
        transform = target.get_actor_transform()
        pos = u.MathLibrary.transform_location(transform,u.Vector(1080 if ident==4 else -480,2240,108))
        pawn.set_actor_location(pos,False,True)
        pc.set_control_rotation(u.Rotator(yaw=target.get_actor_rotation().yaw-90,pitch=-8))
        yield from wait(1.)
        while not u.get_world_subsystem(game,u.WorldPartitionSubsystem).is_all_streaming_completed():
            yield
        pawn.set_actor_location(pos,False,True)
        end = now()+30.
        while len(crew()) != len(target.get_editor_property("posts")):
            assert now()<end,(len(crew()),ident)
            yield
        brains = [p.get_component_by_class(u.SDBEnemyComponent) for p in crew()]
        assert sum(b.is_armed_enemy() for b in brains) == (0 if ident==4 else 16)
        assert sum(b.is_pistol_enemy() for b in brains) == (0 if ident==4 else 12)
        # A hit beyond both firing ranges must mobilize the whole yard,
        # including guards without sight of the shooter or a path on Recast.
        members = crew()
        distant = u.MathLibrary.transform_location(transform,u.Vector(0,11500,115))
        pawn.set_actor_location(distant,False,True)
        yield from wait(.4)
        origins = [member.get_actor_location() for member in members]
        g.apply_damage(members[0],1,pc,pawn,None)
        yield from wait(1.3)
        states = [brain.get_enemy_state() for brain in brains]
        moved = [(member.get_actor_location()-origin).length() for member,origin in zip(members,origins)]
        report["raid"+str(ident)] = {"pursuing": states.count(u.SDBEnemyState.PURSUING), "motion_cm":moved}
        assert all(state==u.SDBEnemyState.PURSUING for state in states), (ident,states)
        assert min(moved)>10, moved
        for member in members:
            g.apply_damage(member,1000,pc,pawn,None)
        yield from wait(.65)
        stash = u.MathLibrary.inverse_transform_location(transform,target.loot_position())
        pawn.set_actor_location(u.MathLibrary.transform_location(transform,u.Vector(stash.x,stash.y+125,108)),False,True)
        yield from wait(.5)
        if glass:
            yield from capture("Loot"+str(ident))
        yield from tap(button)
        yield from wait(.3)
        report["cash"].append(progress.cash)
        yield from capture("Reward"+str(ident))
        assert progress.cash == total and target.is_looted(), (ident,progress.cash)
        yield from tap(button)
        assert progress.cash == total
    wanted.clear_wanted()
    yield from tap("Gamepad_Special_Right")
    yield from menu("Down","Enter",*(["Down"]*3),"Enter","Enter")
    yield from capture("Armor")
    assert progress.cash==230000
    yield from menu("Gamepad_FaceButton_Right","Gamepad_FaceButton_Right")
    assert not g.is_game_paused(game)
    hp = pawn.get_component_by_class(u.SDBHealthComponent)
    g.apply_damage(pawn,40,None,None,None)
    yield from wait(.4)
    report["protected_hp"] = hp.get_health()
    assert abs(hp.get_health()-190)<.01
    yield from capture("Protected")
    yield from tap("Gamepad_Special_Right")
    yield from menu("Down","Enter",*(["Down"]*5),"Enter","Gamepad_FaceButton_Right","Gamepad_FaceButton_Right")
    assert hp.get_health()==200 and progress.cash==227000
    report["cash"].append(progress.cash)
    nav.clear_destination()

    def returned(reason,x,y):
        nonlocal pawn
        start = now()
        previous = pawn.get_name()
        yield from capture(reason)
        while not pc.get_controlled_pawn() or pc.get_controlled_pawn().get_name()==previous:
            assert now() < start+14, reason
            yield
        pawn = pc.get_controlled_pawn()
        report[reason+"Seconds"] = now()-start
        yield from wait(1.3)
        assert g.get_player_controller(game,0)==pc
        assert pawn.get_component_by_class(u.SDBHealthComponent).get_health()==200
        assert wanted.level == u.SDBWantedLevel.CLEAR and not pc.is_arrested()
        where = pawn.get_actor_location()
        report[reason+"Position"] = list(where.to_tuple())
        assert (where-u.Vector(x,y,108)).length()<260,where
        yield from capture(reason+"Return")
        send(pc,"W",True)
        yield from wait(.9)
        send(pc,"W",False)
        yield from wait(.25)
        assert (pawn.get_actor_location()-where).length()>35
        assert sites[4].is_looted() and sites[8].is_looted()

    # Fire and reload before paying for reserve ammunition.
    gun = pc.get_component_by_class(u.SDBWeaponComponent)
    yield from tap("One")
    yield from wait(1.5)
    if glass:
        yield from capture("Ammo")
    reserve = gun.get_reserve_ammo()
    pc.set_control_rotation(u.Rotator(yaw=80,pitch=35))
    yield from tap("LeftMouseButton")
    yield from wait(.9)
    yield from tap("R")
    yield from wait(2.5)
    assert gun.get_reserve_ammo()<reserve
    wanted.clear_wanted()
    yield from tap("Gamepad_Special_Right")
    yield from menu("Down","Enter","Enter","Enter")
    assert gun.get_reserve_ammo()>=reserve and progress.cash==222000
    report["refilled"] = gun.get_reserve_ammo()
    yield from menu("Gamepad_FaceButton_Right","Gamepad_FaceButton_Right")
    g.apply_damage(pawn,1000,None,None,None)
    yield from returned("Death",-4560,1070)
    assert progress.cash==222000
    wanted.report_crime(u.SDBCrime.VEHICLE_THEFT)
    end = now()+54
    while wanted.level==u.SDBWantedLevel.CLEAR and now()<end:
        yield
    yield from capture("Wanted")
    while not pc.is_arrested():
        assert now()<end, "no arrest"
        yield
    yield from returned("Arrest",5970,990)
    report["cash"].append(progress.cash)
    assert progress.cash==212000
    yield from board()
    tires = runpy.run_path(str(root / "Tools/Vehicles/Test-SedanTirePuncture-PIE.py"))
    tire = next(part for part in car.get_components_by_class(u.StaticMeshComponent) if part.get_name()=="SM_Wheel_Rear_L")
    original = tire.get_editor_property("static_mesh")
    hit,start,aim = tires["trace_tire"](SimpleNamespace(player=pawn,world=game,car=car),tire,approaches=(0,-260,260))
    direction = aim-start
    g.apply_point_damage(car,26,direction/direction.length(),hit,pc,pawn,None)
    dmg = car.get_component_by_class(u.SDBVehicleDamageComponent)
    assert tire.get_editor_property("static_mesh")!=original and any(dmg.is_tire_punctured(i) for i in range(4))
    yield from tap("Gamepad_Special_Right")
    yield from menu("Down","Enter",*(["Down"]*4),"Enter")
    yield from capture("Repair")
    assert tire.get_editor_property("static_mesh")==original and not any(dmg.is_tire_punctured(i) for i in range(4))
    yield from menu("Enter","Gamepad_FaceButton_Right","Gamepad_FaceButton_Right")
    report["cash"].append(progress.cash)
    assert progress.cash==202000
    yield from tap("T")
    yield from tap("H")
    yield from capture("Radio")
    yield from wait(1.)
    yield from tap("Gamepad_RightThumbstick")
    yield from capture("Silent")
    yield from wait(1.)
    g.apply_damage(pawn,1000,None,None,None)
    yield from returned("DrivingDeath",-4560,1070)
    assert driver.state==u.SDBVehicleDriverState.ON_FOOT
    yield from wait(.5)
