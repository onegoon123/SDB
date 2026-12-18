"""Rendered free-roam impact check via Test-FrontEnd.py -SDBDemoTest -SDBPedestrianTest."""
import unreal as u


def play(game, pawn, now, key, shot, report, root):
    g, v = u.GameplayStatics, u.Vector
    pc = g.get_player_controller(game, 0)
    tagged = lambda name: g.get_all_actors_with_tag(game, name)

    def wait(seconds):
        end = now() + seconds
        while now() < end:
            yield

    def until(fn, seconds, message):
        end = now() + seconds
        while not fn():
            if now() >= end:
                raise TimeoutError(message)
            yield

    with (root/".setup/Logs/CityImpact.log").open("rb") as log:
        tail = b""
        while b"Hanbit loading removed: inputIgnored=0" not in tail:
            yield
            tail = tail[-128:] + log.read()
    assert set(report["groups"].values()) == {2} and report["display"]["r.ScreenPercentage"] == 75
    clock = u.get_world_subsystem(game, u.SDBHanbitTimeSubsystem)
    clock.set_clock_running(False)
    clock.set_hour(12.)
    clock.set_weather(u.SDBWeather.CLEAR, True)
    u.SystemLibrary.execute_console_command(game, "DisableAllScreenMessages", pc)
    u.SystemLibrary.execute_console_command(game, "summon /Script/Engine.CameraActor", pc)
    yield
    camera = g.get_actor_of_class(game, u.CameraActor)
    car = tagged("SDB.Station.Sedan")[0]
    chassis = car.get_component_by_class(u.SkeletalMeshComponent)
    drive = car.get_component_by_class(u.ChaosWheeledVehicleMovementComponent)
    place = v(-4400, 210, 92)
    pawn.set_actor_location(place+v(0, 980, 25), False, True)
    pc.set_view_target_with_blend(camera, 0.)
    drive.set_parked(True)
    car.set_actor_location_and_rotation(place+v(-345, 0, -48), u.Rotator(), False, True)
    chassis.set_physics_linear_velocity(v())
    yield from wait(1.)

    def targets():
        return [a for a in tagged("Walker") if a.get_component_by_class(u.SDBNPCComponent)
                .get_editor_property("appearance_ready") and a.get_editor_property("state") == u.SDBCitizenState.WALKING]

    yield from until(targets, 12, "No assembled walkers")
    person = min(targets(), key=lambda a: (a.get_actor_location()-place).length())
    body = next(c for c in person.get_components_by_class(u.SkeletalMeshComponent) if c.get_name()=="SkeletalMesh")
    hp = person.get_component_by_class(u.SDBHealthComponent)
    person.set_actor_location_and_rotation(place, u.Rotator(yaw=180), False, True)

    def aim():
        center = body.get_socket_location("pelvis")
        eye = center + v(225, 560, 145)
        camera.set_actor_location_and_rotation(eye, u.MathLibrary.find_look_at_rotation(eye, center), False, True)

    aim()
    start = hp.get_health()
    drive.set_parked(False)
    drive.set_handbrake_input(False)
    drive.set_sleeping(False)
    chassis.set_physics_linear_velocity(v(940, 0, 0))
    yield from until(lambda: hp.get_health() < start, 2, "No pedestrian hit")
    active = person.get_component_by_class(u.SDBVehicleImpactRecoveryComponent)
    report["hit"] = [start, hp.get_health(), body.is_simulating_physics("pelvis"),
                     body.get_physics_linear_velocity("pelvis").x]
    u.log("CITY_IMPACT " + str(report["hit"]))
    assert active and active.is_in_vehicle_impact_ragdoll() and report["hit"][2] and 0 < hp.get_health() < start
    yield from wait(.23)
    aim()
    shot(game, "Contact")
    yield from wait(.24)
    drive.set_parked(True)
    yield from wait(.6)
    aim()
    shot(game, "Fallen")
    yield from until(lambda: not body.is_simulating_physics("pelvis"), 12, "Body did not settle")
    yield from wait(.72)
    aim()
    shot(game, "Rise")
    yield from until(lambda: not active.is_in_vehicle_impact_ragdoll(), 6, "Recovery timeout")
    yield from wait(.35)
    aim()
    shot(game, "Standing")
    report["recovered"] = [hp.get_health(), person.get_editor_property("state").name,
                           (body.get_socket_location("head")-body.get_socket_location("foot_l")).z]
    u.log("CITY_IMPACT " + str(report["recovered"]))
    assert report["recovered"][2] > 110 and hp.get_health() >= report["hit"][1]
    assert body.get_attach_parent() == person.get_component_by_class(u.CapsuleComponent)
    yield from wait(.4)
