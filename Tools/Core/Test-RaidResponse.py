"""Test-FrontEnd.py -SDBDemoTest -SDBFeedbackBuild -SDBRaidTest -abslog=<root>/.setup/Logs/RaidResponse.log."""
import unreal as u


def play(game, pawn, now, key, shot, report, root):
    g, v = u.GameplayStatics, u.Vector
    pc = g.get_player_controller(game, 0)
    wanted = pc.get_component_by_class(u.SDBWantedComponent)
    with (root / ".setup/Logs/RaidResponse.log").open("rb") as log:
        tail = b""
        while b"Hanbit loading removed: inputIgnored=0" not in tail:
            yield
            tail = tail[-128:] + log.read()
    assert len(report["groups"]) == 11 and set(report["groups"].values()) == {2}
    assert report["display"]["r.ScreenPercentage"] == 75

    def wait(seconds):
        end = now() + seconds
        while now() < end:
            yield

    def until(condition, seconds, message):
        end = now() + seconds
        while not condition():
            assert now() < end, message
            yield

    def actors(cls):
        return g.get_all_actors_of_class(game, cls)

    def health(actor):
        return actor.get_component_by_class(u.SDBHealthComponent)

    def brain(actor):
        return actor.get_component_by_class(u.SDBEnemyComponent)

    def crew():
        return [p for p in actors(u.Pawn) if (npc := p.get_component_by_class(u.SDBNPCComponent))
                and npc.get_editor_property("group") == u.SDBNPCGroup.GANG and health(p).is_alive()]

    def move(actor, point, yaw):
        actor.set_actor_location_and_rotation(point, u.Rotator(yaw=yaw), False, True)
        if actor == pawn:
            pc.set_control_rotation(u.Rotator(yaw=yaw, pitch=-3))

    def cube(center, scale):
        before = set(actors(u.StaticMeshActor))
        u.SystemLibrary.execute_console_command(game, "Summon /Script/Engine.StaticMeshActor", pc)
        obj = next(a for a in actors(u.StaticMeshActor) if a not in before)
        mesh = obj.get_component_by_class(u.StaticMeshComponent)
        mesh.set_mobility(u.ComponentMobility.MOVABLE)
        mesh.set_static_mesh(u.load_asset("/Engine/BasicShapes/Cube"))
        mesh.set_collision_profile_name("BlockAll")
        obj.set_actor_location_and_rotation(center, u.Rotator(), False, True)
        obj.set_actor_scale3d(scale)
        return obj

    u.SystemLibrary.execute_console_command(game, "DisableAllScreenMessages", pc)
    site = next(s for s in actors(u.SDBHideout) if s.get_editor_property("site_id") == 8)
    center = site.get_actor_location()
    entrance = center + v(480, -2240, 108)
    move(pawn, entrance, 90)
    yield from wait(1.)
    streaming = u.get_world_subsystem(game, u.WorldPartitionSubsystem)
    yield from until(streaming.is_all_streaming_completed, 25, "yard streaming")
    move(pawn, entrance, 90)
    yield from until(lambda: len(crew()) == 16, 25, "guard spawn")
    guards = crew()
    shooters = [next(p for p in guards if brain(p).is_rifle_enemy()),
                next(p for p in guards if brain(p).is_pistol_enemy())]
    for member in guards:
        if member not in shooters:
            g.apply_damage(member, 1000, None, None, None)

    # A temporary raised range isolates the actual yard AI from scenery and traffic.
    floor = center + v(0, 0, 6200)
    platform = cube(floor - v(0, 0, 50), v(120, 25, 1))
    wall = cube(floor + v(-2600, 0, 205), v(.5, 24, 4.1))
    origin = floor + v(-4100, 0, 104)
    move(pawn, origin, 0)
    move(shooters[0], origin + v(7200, -530, 0), 180)
    move(shooters[1], origin + v(4400, 530, 0), 180)
    weapons = [p.get_controller().get_component_by_class(u.SDBWeaponComponent) for p in shooters]
    shots = lambda: [w.get_editor_property("shots_fired") for w in weapons]
    yield from wait(.3)
    def blocked_by_wall(shooter):
        muzzle = next(a for a in actors(u.SDBWeaponActor) if a.get_owner() == shooter)
        hit = u.SDBVehicleDamageComponent.trace_weapon(game, muzzle.get_actor_location(),
                    pawn.get_actor_location() + v(0,0,45), shooter, pawn)
        part = hit.to_tuple()[10]
        return bool(part and part.get_owner() == wall)
    report["wall"] = [blocked_by_wall(p) for p in shooters]
    report["positions"] = [list(p.get_actor_location().to_tuple()) for p in [pawn] + shooters]
    shot(game, "Barrier")
    initial = shots()
    g.apply_damage(shooters[0], 1, pc, pawn, None)
    yield from wait(.95)
    report["blocked"] = [n - n0 for n, n0 in zip(shots(), initial)]
    wall.destroy_actor()
    initial = shots()
    first = [None, None]
    speed = [0., 0.]
    movement = [0., 0.]
    last = [p.get_actor_location() for p in shooters]
    started = sample = now()
    while now() < started + 6.5:
        yield
        dt = now() - sample
        for i, p in enumerate(shooters):
            loc = p.get_actor_location()
            distance = (loc - pawn.get_actor_location()).length()
            if first[i] is None and shots()[i] > initial[i]:
                first[i] = distance
                shot(game, ("Rifle", "Pistol")[i])
            if first[i] is not None:
                movement[i] = max(movement[i], first[i] - distance)
                if dt >= .35:
                    speed[i] = max(speed[i], (last[i] - loc).length() / dt)
            if dt >= .35:
                last[i] = loc
        if dt >= .35:
            sample = now()
    report.update(first_cm=first, peak_cm_s=speed, closed_cm=movement,
                  shots=[n - n0 for n, n0 in zip(shots(), initial)],
                  states=[str(brain(p).get_enemy_state()) for p in shooters])
    u.log("RAID " + str(report))

    # Use the equipped player weapon and a real civilian hit body, with all
    # potential witnesses outside the 45 m observation radius during a raid.
    send = u.SDBWeaponEditorLibrary.send_test_key
    send(pc, "One", True)
    yield
    send(pc, "One", False)
    yield from wait(1.5)
    gun = next(a for a in actors(u.SDBWeaponActor) if a.get_owner() == pawn)
    people = [a for a in actors(u.SDBTrafficCitizen) if health(a).is_alive()]
    assert people and min((a.get_actor_location()-pawn.get_actor_location()).length() for a in people) > 4500
    wanted.clear_wanted()
    for person in people:
        if person.get_attach_parent_actor():
            continue
        body = next(m for m in person.get_components_by_class(u.SkeletalMeshComponent)
                    if m.get_name().startswith("SkeletalMesh"))
        head = body.get_socket_location("head") + v(0, 0, 4)
        axis = person.get_actor_forward_vector() * 65
        hit = u.SDBVehicleDamageComponent.trace_weapon(game, head-axis, head+axis, pawn, None)
        if hit.to_tuple()[10] == body:
            break
    else:
        raise AssertionError("missing civilian hit body")
    other = next(p for p in people if p != person and not p.get_attach_parent_actor())
    hostile_gun = next(a for a in actors(u.SDBWeaponActor) if a.get_owner() == shooters[0])
    g.apply_damage(other, 1000, shooters[0].get_controller(), hostile_gun, None)
    report["npc_shot"] = str(wanted.level)
    assert not health(other).is_alive() and wanted.level == u.SDBWantedLevel.CLEAR
    g.apply_point_damage(person, 1000, person.get_actor_forward_vector(), hit, pc, gun, None)
    report["immediate"] = str(wanted.level)
    assert not health(person).is_alive() and wanted.level == u.SDBWantedLevel.LETHAL
    # Return to street level so the patrol can use the road network.
    move(pawn, entrance, 90)
    platform.destroy_actor()
    yield from until(lambda: wanted.active_patrols > 0, 18, "patrol dispatch")
    report["patrols"] = wanted.active_patrols
    shot(game, "Dispatch")
    assert all(report["wall"]) and report["blocked"] == [0, 0], report
    assert first[0] and first[0] > 6000 and first[1] and first[1] > 3200, report
    assert min(speed) > 200 and min(movement) > 160, report
    assert report["shots"][0] >= 4 and report["shots"][1] >= 2, report
    yield from wait(.4)
