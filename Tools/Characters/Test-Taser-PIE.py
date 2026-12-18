"""Run on L_SDB_Integration, or use Test-FrontEnd.py on Entry with
-SDBDemoTest -SDBTaserTest -abslog=<root>/.setup/Logs/CityTaser.log.
Both scenarios require an unattended rendered editor.
"""
import json
from pathlib import Path
import runpy
import time
import traceback
import unreal as u


def exercise(game,pc,pawn,report,shot,city=False):
    g,v,m = u.GameplayStatics,u.Vector,u.MathLibrary
    wanted=pc.get_editor_property("wanted")
    hp=pawn.get_component_by_class(u.SDBHealthComponent)
    mesh=next(c for c in pawn.get_components_by_class(u.SkeletalMeshComponent) if c.get_name().startswith("SkeletalMesh"))
    now=lambda:g.get_time_seconds(game)
    send=lambda k,down:u.SDBWeaponEditorLibrary.send_test_key(pc,k,down)
    def wait(delay):
        end=now()+delay
        while now()<end:
            yield
    def record(name,value):
        report[name]=value
        u.log("TASER_TEST "+name+" "+str(value))
    u.SystemLibrary.execute_console_command(game,"DisableAllScreenMessages")
    if city:
        assert set(report["groups"].values())=={2} and report["display"]["r.ScreenPercentage"]==75
        pawn.set_actor_location(v(-4560,1070,120),False,True)
        pc.set_control_rotation(u.Rotator(yaw=-90,pitch=-8))
    else:
        for p in g.get_all_actors_of_class(game,u.Pawn):
            if p.get_component_by_class(u.SDBEnemyComponent):
                p.destroy_actor()
    yield from wait(1.5)
    u.SystemLibrary.execute_console_command(game,"summon /Script/Engine.CameraActor",pc)
    yield
    camera=g.get_actor_of_class(game,u.CameraActor)
    def view(eye,target):
        camera.set_actor_location_and_rotation(eye,m.find_look_at_rotation(eye,target),False,True)
        pc.set_view_target_with_blend(camera,0.)
    def weapons():
        return g.get_all_actors_with_tag(game,"SDB.Police.Taser")
    def officers():
        return [a for a in g.get_all_actors_of_class(game,u.Pawn)
                if (b:=a.get_component_by_class(u.SDBEnemyComponent)) and b.is_police_officer()]
    start_hp=hp.get_health()
    start=pawn.get_actor_location()
    record("start",list(start.to_tuple()))
    if not city and "-sdbreactiontest" in u.SystemLibrary.get_command_line().lower().split():
        # Use real damage delegates with a live weapon and the pedestrian skeleton.
        u.SystemLibrary.execute_console_command(game,"sdb.Test.CitizenFight",pc)
        people=g.get_all_actors_of_class(game,u.SDBTrafficCitizen)
        person=next(a for a in people if a.get_component_by_class(u.SDBNPCComponent).get_editor_property("disposition").name=="TIMID")
        home=person.get_actor_location()
        pawn.set_actor_location(home-v(450,0,0),False,True)
        pc.set_control_rotation(u.Rotator(yaw=180))
        arms=pc.get_editor_property("weapons")
        arms.equip_weapon(0)
        view(home+v(-208,65,24),home+v(0,0,14))
        yield from wait(1.8)
        source=next(a for a in g.get_all_actors_of_class(game,u.SDBWeaponActor) if a.get_owner()==pawn)
        body=next(m for m in person.get_components_by_class(u.SkeletalMeshComponent) if m.get_name().startswith("SkeletalMesh"))
        vitality=person.get_component_by_class(u.SDBHealthComponent)
        before=vitality.get_health()
        for bone in ("upperarm_l","thigh_r","spine_03","head"):
            contact=body.get_socket_location(bone)
            hit=u.HitResult(bone_name=u.Name(bone), impact_point=contact, location=contact)
            g.apply_point_damage(person,12.,v(1,0,0),hit,None,source,None)
            yield from wait(.065)
            shot("Hit_"+bone)
            yield from wait(.52)
        record("hit_damage",before-vitality.get_health())
        assert vitality.is_alive() and vitality.get_health()<before
        pc.set_view_target_with_blend(pawn,0.)
        pc.set_control_rotation(u.Rotator(yaw=-90,pitch=15))
        send("RightMouseButton",True)
        yield from wait(1.1)
        ammo=arms.get_ammo()
        send("LeftMouseButton",True)
        limit=now()+3.
        while arms.get_ammo()==ammo and now()<limit:
            yield
        send("LeftMouseButton",False)
        send("RightMouseButton",False)
        yield
        record("noise",[ammo-arms.get_ammo(),[a.get_editor_property("state").name for a in people]])
        assert arms.get_ammo()<ammo and all(a.get_editor_property("state").name=="STARTLED" for a in people)
        view(home+v(-208,65,24),home+v(0,0,14))
        yield from wait(.2)
        shot("Duck")
        yield from wait(.25)
        arms.holster_weapon()
        for a in people:
            a.destroy_actor()
        pc.set_view_target_with_blend(pawn,0.)
        pawn.set_actor_location(start,False,True)
        wanted.clear_wanted()
        yield from wait(1.5)
    if not city:
        # Remove the target from range during the warning. The original shooter
        # must put the weapon away instead of stunning the player remotely.
        wanted.report_crime(u.SDBCrime.INJURE_CITIZEN)
        limit=now()+36
        while wanted.capture_progress<.48 and now()<limit:
            yield
        assert weapons() and not wanted.is_stunned()
        for officer in officers():
            away=(officer.get_actor_location()-start).normal()
            officer.set_actor_location(start+v(away.x,away.y,0)*1650,False,True)
        yield from wait(.58)
        record("cancelled",not weapons() and not wanted.is_stunned() and wanted.capture_progress==0)
        assert report["cancelled"] and hp.get_health()==start_hp
        wanted.clear_wanted()
        yield from wait(.35)
    for trial in range(2):
        idx=str(trial)
        wanted.report_crime(u.SDBCrime.INJURE_CITIZEN)
        end=now()+(70 if city else 36)
        seen=False
        first=0
        attempts=[]
        while not wanted.is_stunned() and now()<end:
            guns=weapons()
            if guns:
                gun=guns[0]
                if gun.get_name() not in attempts:
                    attempts.append(gun.get_name())
                    record("draws"+idx,attempts)
                    first=now()
                    seen=False
                shooter=gun.get_owner()
                if shooter and not seen:
                    a=shooter.get_actor_location()
                    p=pawn.get_actor_location()
                    right=v(p.y-a.y,a.x-p.x,0).normal()
                    view(a+right*205+v(0,0,66),a+(p-a)*.09+v(0,0,33))
                    if wanted.capture_progress>.61:
                        shot("Aim"+idx)
                        record("aim"+idx,[now()-first,gun.get_actor_location().to_tuple(),a.to_tuple(),p.to_tuple()])
                        seen=True
                if seen and wanted.capture_progress>.84:
                    a=shooter.get_actor_location()
                    p=pawn.get_actor_location()
                    view((a+p)*.5+right*max(330,(p-a).length()*.8)+v(0,0,75),(a+p)*.5)
                if now()-first>2.6 and "late"+idx not in report:
                    record("late"+idx,[wanted.capture_progress,gun.get_actor_forward_vector().to_tuple(),gun.get_actor_location().to_tuple()])
                    shot("Blocked"+idx)
            yield
        if not wanted.is_stunned():
            shot("Miss"+idx)
            record("officers",[a.get_actor_location().to_tuple() for a in officers()])
            yield from wait(.2)
            raise AssertionError("No discharge")
        fired=now()
        yield from wait(.055)
        shot("Fire"+idx)
        record("fired"+idx,[fired-first,hp.get_health(),mesh.is_simulating_physics("pelvis")])
        assert seen and fired-first>=.75 and mesh.is_simulating_physics("pelvis") and hp.get_health()==start_hp
        if trial==0:
            yield from wait(.31)
            wanted.clear_wanted()
            yield from wait(.84)
            shot("Down")
            record("down",[now()-fired,mesh.get_socket_location("pelvis").z,mesh.is_simulating_physics("pelvis")])
            assert wanted.is_stunned() and mesh.is_simulating_physics("pelvis")
            assert pc.is_move_input_ignored()
            yield from wait(1.)
            assert wanted.is_stunned()
            while wanted.is_stunned() and now()<fired+9:
                yield
            record("stun_seconds",now()-fired)
            yield from wait(.58)
            shot("GettingUp")
            recovery=pawn.get_component_by_class(u.SDBVehicleImpactRecoveryComponent)
            while recovery.is_in_vehicle_impact_ragdoll() and now()<fired+11:
                yield
            record("up_seconds",now()-fired)
            pc.set_view_target_with_blend(pawn,0.)
            yield from wait(.3)
            before=pawn.get_actor_location()
            send("W",True)
            yield from wait(.8)
            send("W",False)
            record("walk_cm",(pawn.get_actor_location()-before).length())
            assert not pc.is_move_input_ignored()
            assert report["walk_cm"]>40 and hp.get_health()==start_hp and not weapons()
            assert not mesh.is_simulating_physics("pelvis") and not recovery.is_in_vehicle_impact_ragdoll()
            yield from wait(.6)
        else:
            while not pc.is_arrested() and now()<fired+7:
                yield
            record("arrested",[pc.is_arrested(),hp.get_health(),now()-fired])
            assert pc.is_arrested() and hp.get_health()==start_hp
            midpoint=(mesh.get_socket_location("hand_l")+mesh.get_socket_location("hand_r"))*.5
            nearest=min(officers(),key=lambda p:(p.get_actor_location()-midpoint).length())
            delta=nearest.get_actor_location()-midpoint
            record("approach_cm",round((delta.x**2+delta.y**2)**.5,1))
            shot("Arrest")
            eye=midpoint+v(0,0,108)+v(-delta.y,delta.x,0).normal()*208
            yield from wait(.12)
            view(eye,midpoint+v(0,0,42))
            yield from wait(.64)
            shot("Cuffs")
            rings = [m for m in pawn.get_components_by_class(u.StaticMeshComponent)
                     if m.component_has_tag("SDB.Cuff") and m.is_visible()]
            record("cuffs", len(rings))
            if city:
                assert len(rings) == 2
            yield from wait(.15)
    if city:
        limit=now()+16
        while (pc.is_arrested() or pc.get_controlled_pawn()==pawn) and now()<limit:
            yield
        fresh=pc.get_controlled_pawn()
        assert fresh and fresh!=pawn and not wanted.is_stunned() and not pc.is_arrested()
        yield from wait(.9)
        before=fresh.get_actor_location()
        send("W",True)
        yield from wait(.8)
        send("W",False)
        record("returned_cm",(fresh.get_actor_location()-before).length())
        assert report["returned_cm"]>35
        shot("Return")
        yield from wait(.25)
    report["passed"]=True


def launch():
    root=Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir())).resolve().parent
    out=root/".setup/Taser/PIE"
    out.mkdir(parents=True,exist_ok=True)
    ed=u.get_editor_subsystem(u.UnrealEditorSubsystem)
    le=u.get_editor_subsystem(u.LevelEditorSubsystem)
    assert not ed.get_game_world() and ed.get_editor_world().get_package().get_name()=="/Game/Maps/L_SDB_Integration"
    report={"passed":False}
    def run():
        high=runpy.run_path(str(root/"Tools/World/HanbitCity/P75/Quality.py"))["high"]
        high(ed.get_editor_world())
        runpy.run_path(str(root/"Tools/Core/Check-Editor.py"))
        data=u.load_asset("/Game/Weapons/Taser/DA_Taser")
        for name in ("SM_Cuff","SM_RainUmbrella","S_Glass","S_Cuff","S_Beep"):
            assert u.load_asset("/Game/Street/"+name),name
        assert data.taser_model and data.wire_material and data.discharge_sound and data.damage==0
        u.SystemLibrary.execute_console_command(ed.get_editor_world(),"LevelEditor.ToggleImmersive")
        ready=time.monotonic()+2
        while time.monotonic()<ready:
            yield
        le.editor_request_begin_play()
        while not (game:=ed.get_game_world()) or u.GameplayStatics.get_time_seconds(game)<2:
            yield
        report["quality"]=high(game)
        pc=u.GameplayStatics.get_player_controller(game,0)
        def shot(name):
            u.SystemLibrary.execute_console_command(game,"Shot -nosuffix filename="+(out/(name+".png")).as_posix())
        yield from exercise(game,pc,pc.get_controlled_pawn(),report,shot)
    steps=run()
    deadline=time.monotonic()+340
    def tick(_dt):
        try:
            assert time.monotonic()<deadline
            next(steps)
            return
        except StopIteration:
            pass
        except Exception:
            report["error"]=traceback.format_exc()
            u.log_error(report["error"])
        (out/"Result.json").write_text(json.dumps(report,indent=2))
        u.unregister_slate_post_tick_callback(handle)
        if le.is_in_play_in_editor():
            le.editor_request_end_play()
        u.EditorPythonScripting.set_keep_python_script_alive(False)
    u.EditorPythonScripting.set_keep_python_script_alive(True)
    handle=u.register_slate_post_tick_callback(tick)


if not {"-sdbtasertest","-sdbstreettest"}.intersection(u.SystemLibrary.get_command_line().lower().split()):
    launch()
