"""Check external lethal point events, seat retention and reuse in Hanbit PIE."""
import json
import time
import traceback
from pathlib import Path
import unreal as u

editor = u.get_editor_subsystem(u.UnrealEditorSubsystem)
level = u.get_editor_subsystem(u.LevelEditorSubsystem)
g, m, v = u.GameplayStatics, u.MathLibrary, u.Vector
out = Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir())).parent / ".setup"
report = dict(passed=False, checks=[])


def save():
    (out / "SeatedDeathPIE.json").write_text(json.dumps(report, indent=2), encoding="utf8")


def check(ok, label):
    assert ok, label
    report["checks"].append(label)
    save()


def until(test, label, timeout=15):
    deadline = time.monotonic() + timeout
    while not test():
        assert time.monotonic() < deadline, label
        yield


def run():
    s = u.SDBVehicleDriverState
    check(hasattr(u.SDBHealthComponent, "is_seated_death"), "seat reaction module loaded")
    level.editor_request_begin_play()
    yield from until(editor.get_game_world, "PIE", 80)
    w = editor.get_game_world()
    now = lambda: g.get_time_seconds(w)
    yield from until(lambda: now() > 4 and g.get_player_pawn(w, 0), "pawn", 90)
    pc = g.get_player_controller(w, 0)
    pawn = pc.get_controlled_pawn()
    ctrl = pc.get_editor_property("vehicle_driver")
    wanted = pc.get_editor_property("wanted")
    state = lambda: ctrl.get_editor_property("state")
    key = lambda k, down: u.SDBWeaponEditorLibrary.send_test_key(pc, k, down)
    cars = lambda: g.get_all_actors_with_tag(w, "SDB.Hanbit.TrafficCar")
    groups = "ViewDistance AntiAliasing Shadow GlobalIllumination Reflection PostProcess Texture Effects Foliage Shading Landscape"
    report["groups"] = {n: u.SystemLibrary.get_console_variable_int_value("sg." + n + "Quality") for n in groups.split()}
    check(set(report["groups"].values()) == {2}, "High")

    def wait(t):
        end = now() + t
        yield from until(lambda: now() >= end, "PIE clock")

    def tap(k):
        key(k, True)
        yield
        key(k, False)
        yield

    cmd = lambda line: u.SystemLibrary.execute_console_command(w, line, pc)

    def photo(name):
        dest = out / ("SeatedDeath-" + name + "-" + str(time.time_ns()) + ".png")
        cmd('HighResShot 1280x720 filename="' + dest.as_posix() + '"')
        yield from until(dest.exists, "capture")
        report[name] = dest.name
        save()

    def ready(car):
        return next((a for a in car.get_attached_actors() if a.actor_has_tag("Driver") and
                     a.get_component_by_class(u.SDBNPCComponent).get_editor_property("appearance_ready")), None)

    pawn.set_actor_location(v(24400, 910, 118), False, True)
    yield from until(lambda: sum(ready(c) is not None for c in cars()) >= 4, "outfits", 100)
    yield from tap("One")
    held = lambda: next((a for a in g.get_all_actors_of_class(w, u.SDBWeaponActor)
                         if a.get_attach_parent_actor() == pawn and not a.get_editor_property("hidden")), None)
    yield from until(held, "equipped actor")
    cmd("Summon /Script/Engine.CameraActor")
    yield from until(lambda: g.get_actor_of_class(w, u.CameraActor), "camera")
    camera = g.get_actor_of_class(w, u.CameraActor)
    deadline = now() + 55
    while now() < deadline:
        options = [c for c in cars() if c.get_velocity().length() < 25 and ready(c) and
                   (c.get_actor_location() - pawn.get_actor_location()).length() < 17000]
        if not options:
            yield
            continue
        car = min(options, key=lambda c: (c.get_actor_location() - pawn.get_actor_location()).length())
        citizen = ready(car)
        at = lambda p: m.transform_location(car.get_actor_transform(), p)
        door = car.get_editor_property("driver_door")
        yaw = car.get_actor_rotation().yaw + 90
        start = at(door + v(0, -190, 115))
        pawn.set_actor_location_and_rotation(start, u.Rotator(yaw=yaw), False, True)
        pc.set_control_rotation(u.Rotator(yaw=yaw))
        yield from wait(.65)
        if car in cars() and ready(car) == citizen and car.get_velocity().length() < 25 and (pawn.get_actor_location()-start).length() < 80:
            break
    else:
        raise AssertionError("stopped traffic")
    mesh_for = lambda p: next(x for x in p.get_components_by_class(u.SkeletalMeshComponent) if x.get_name().startswith("SkeletalMesh"))
    body = mesh_for(citizen)
    local = lambda mesh, bone: m.inverse_transform_location(car.get_actor_transform(), mesh.get_socket_location(bone))
    head = local(body, "head")
    eye = at(head + v(40, -118, 6))
    camera.set_actor_location_and_rotation(eye, m.find_look_at_rotation(eye, at(head + v(13, 0, -16))), False, True)
    pc.set_view_target_with_blend(camera, 0.0)
    yield from wait(.25)
    g.set_global_time_dilation(w, .35)
    yield from photo("Before")
    health = citizen.get_component_by_class(u.SDBHealthComponent)
    # Use the exterior camera and neighboring sight lines. The pillars differ by vehicle.
    report["car"] = car.get_name()
    report["trace"] = []
    for offset in (40, 0, 75, 110):
        target = body.get_socket_location("head")
        origin = target - car.get_actor_right_vector()*118 + car.get_actor_forward_vector()*offset + v(0, 0, 6)
        direction = (target-origin)/(target-origin).length()
        def trace():
            result = u.SDBVehicleDamageComponent.trace_weapon(w, origin, target+direction*80, pawn, held())
            report["trace"].append(str(result.to_tuple()[10]))
            return result
        hit = trace()
        surface = hit.to_tuple()[10]
        if surface and surface.get_owner() == car and surface.component_has_tag("SDB.Vehicle.WindowPane"):
            g.apply_point_damage(car, 4, direction, hit, pc, held(), None)
            hit = trace()
        if hit.to_tuple()[10] == body:
            break
    if hit.to_tuple()[10] != body:
        report["unobstructed"] = str(u.SDBVehicleDamageComponent.trace_weapon(
            w, origin, target+direction*80, car, pawn).to_tuple()[10])
        report["physics"] = [str(body.get_collision_enabled()),
            str(body.get_collision_response_to_channel(u.CollisionChannel.ECC_VISIBILITY)), str(body.get_physics_asset())]
    check(hit.to_tuple()[10] == body, "external visibility trace reaches driver")
    g.apply_point_damage(citizen, 4, direction, hit, pc, held(), None)
    check(health.is_alive() and not health.is_seated_death(), "nonlethal hit")
    yield from wait(.1)
    initial = [local(body, b) for b in ("head", "pelvis", "hand_l", "hand_r")]
    g.apply_point_damage(citizen, health.get_health()+1, direction, hit, pc, held(), None)
    start_time = now()
    check(not health.is_alive() and health.is_seated_death(), "external point death")
    wanted.clear_wanted()
    check(body.get_anim_instance().get_class().get_name() == "SDBVehicleFatalHit", "reaction instance")
    rows = report["samples"] = []
    while now() - start_time < 1.5:
        t = now() - start_time
        delta = [local(body, b) - a for b, a in zip(("head", "pelvis", "hand_l", "hand_r"), initial)]
        if not rows or t - rows[-1][0] >= .025:
            rows.append([round(x, 3) for x in (t, delta[0].x, delta[0].y, delta[0].z, delta[1].length(), delta[2].z, delta[3].z)])
        if t >= .085 and "Impact" not in report:
            yield from photo("Impact")
            g.set_global_time_dilation(w, 1.)
        yield
    yield from photo("Settled")
    check(citizen.get_attach_parent_actor() == car and not body.is_simulating_physics("pelvis"), "held in seat")
    check(max(row[2] for row in rows if row[0] < .35) > 3, "directional recoil")
    check(rows[-1][1] > 14 and rows[-1][3] < -5 and max(row[4] for row in rows) < 6, "head drops with stable pelvis")
    check(max(rows[-1][-2:]) < -6, "hands released")
    check((local(body, "head") - head).length() > 16 and car.get_velocity().length() < 40, "parked")
    pc.set_view_target_with_blend(pawn, 0.0)
    for offset in (40, 10, 0):
        pawn.set_actor_location(at(door + v(0, -offset, 115)), False, True)
        yield from wait(.65)
        yield from tap("F")
        if state() != s.ON_FOOT:
            break
    check(state() == s.ENTERING and ctrl.get_editor_property("vehicle") == car, "ordinary entry after death")
    check(not citizen.get_attach_parent_actor() and body.is_simulating_physics("pelvis"), "released into physics")
    yield from until(lambda: state() == s.DRIVING, "take seat")
    player_body = mesh_for(pawn)
    check(player_body.get_collision_enabled() == u.CollisionEnabled.QUERY_ONLY and
          player_body.get_collision_response_to_channel(u.CollisionChannel.ECC_VISIBILITY) == u.CollisionResponseType.ECR_BLOCK,
          "seated visibility queries")
    yield from tap("F")
    yield from until(lambda: state() == s.ON_FOOT, "exit")
    check(pawn.get_component_by_class(u.CapsuleComponent).get_collision_enabled() != u.CollisionEnabled.NO_COLLISION,
          "walking capsule restored")
    report["passed"] = True


def tick(_dt):
    try:
        next(task)
        return
    except StopIteration:
        pass
    except Exception:
        report["error"] = traceback.format_exc()
        u.log_error(report["error"])
    save()
    u.unregister_slate_post_tick_callback(handle)
    if level.is_in_play_in_editor():
        level.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)


assert not level.is_in_play_in_editor() and editor.get_editor_world().get_package().get_name() == "/Game/Maps/L_SDB_HanbitOpenWorld"
u.EditorPythonScripting.set_keep_python_script_alive(True)
task = run()
handle = u.register_slate_post_tick_callback(tick)
