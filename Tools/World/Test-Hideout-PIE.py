"""Run in an isolated offscreen Hanbit editor. Only the first PIE raid uses a short cooldown."""
from pathlib import Path
import runpy
import time
import unreal as u

here = Path(__file__).resolve().parent
weapons_only = '-sdbhideoutloadouts' in u.SystemLibrary.get_command_line().lower()
out = here.parents[1] / '.setup/Yards' / ('Loadouts' if weapons_only else 'Layouts')
if '-sdbdemoyards' in u.SystemLibrary.get_command_line().lower():
    out = here.parents[1] / '.setup/Demo/Yards'
g = u.GameplayStatics


def capture(world, pc, cmd, report):
    pawn = pc.get_controlled_pawn()
    nav = pc.get_component_by_class(u.SDBNavigationComponent)
    sites = g.get_all_actors_of_class(world, u.SDBHideout)
    by_id = {s.get_editor_property('site_id'): s for s in sites}
    site = by_id[1]
    progress = u.get_game_instance_subsystem(g.get_game_instance(world), u.SDBHideoutProgress)
    frame = site.get_actor_transform()
    point = lambda x, y: u.MathLibrary.transform_location(frame, u.Vector(x, y, 108))
    now = lambda: g.get_time_seconds(world)
    report['checks'] = []
    if '-sdbdemoyards' in u.SystemLibrary.get_command_line().lower():
        log = here.parents[1] / '.setup/Logs/DemoYards.log'
        with log.open('rb') as fh:
            content = b''
            while b'Hanbit loading removed: inputIgnored=0' not in content:
                yield
                content = content[-128:] + fh.read()
    cmd('DisableAllScreenMessages')
    clock = u.SDBHanbitTimeSubsystem.for_world(pc)
    clock.set_clock_running(False)
    clock.set_hour(14.5)

    def check(condition, label):
        assert condition, label
        report['checks'].append(label)
        u.log('HIDEOUT_OK ' + label)

    def until(predicate, seconds=60):
        deadline = time.monotonic() + seconds
        while not predicate():
            if time.monotonic() > deadline:
                raise TimeoutError(report['checks'])
            yield

    def wait(seconds):
        end = now() + seconds
        yield from until(lambda: now() > end)

    def tap(key):
        for down in (True, False):
            u.SDBWeaponEditorLibrary.send_test_key(pc, key, down)
            yield

    def photo(name, ui=True):
        for _ in range(4):
            yield
        path = out / f'{name}-{time.time_ns()}.png'
        cmd(('Shot ShowUI' if ui else 'Shot') + ' -nosuffix filename=' + path.as_posix())
        yield from until(path.exists, 15)
        report[name] = path.name

    def crew():
        return [p for p in g.get_all_actors_of_class(world, u.Pawn)
                if (npc := p.get_component_by_class(u.SDBNPCComponent)) and
                npc.get_editor_property('group') == u.SDBNPCGroup.GANG]

    def move(x, y):
        pawn.set_actor_location(point(x, y), False, True)

    def count(target):
        return len(target.get_editor_property('posts'))

    def approach(target):
        v = u.MathLibrary.inverse_transform_location(frame, target.loot_position())
        move(v.x, v.y + 125)
        pc.set_control_rotation(u.Rotator(yaw=target.get_actor_rotation().yaw - 90, pitch=-15))

    # Gate centre, width in panels, side, side door centre, crew and landmark.
    specs = {
        1: (0, 4, 1, 840, 12, 'SM_P2_Depot'),
        2: (-120, 3, -1, 1080, 5, 'SM_IF_Workshop'),
        3: (960, 4, 1, -1080, 12, 'SM_P1_Print_3'),
        4: (1080, 3, -1, -360, 4, 'SM_IF_Parking6'),
        5: (360, 3, 1, 1080, 14, 'Cylinder'),
        6: (480, 2, -1, -120, 10, 'SM_IF_Court'),
        7: (-1080, 3, 1, -600, 10, 'SM_P2_Depot'),
        8: (-480, 4, 1, 600, 16, 'SM_P1_Office_B'),
        9: (1320, 3, -1, 360, 10, 'SM_P2_Recycle'),
        10: (-720, 2, 1, -840, 12, 'SM_P2_Pavilion'),
    }
    layouts = set()
    paths = {}

    payouts = [0, 50000, 30000, 100000, 30000, 200000, 100000, 50000, 200000, 50000, 100000]

    def verify_loadout(target, guards):
        ident = target.get_editor_property('site_id')
        armed = ident in (3, 5, 6, 8, 10)
        brains = [p.get_component_by_class(u.SDBEnemyComponent) for p in guards]
        check(target.get_editor_property('has_firearms') == armed and len(brains) == specs[ident][4]
              and all(b and b.is_armed_enemy() == armed for b in brains)
              and sum(b.is_pistol_enemy() for b in brains) == (len(brains) if armed else 0)
                  - ((len(brains)+3)//4 if ident in (5, 8) else 0),
              f'yard {ident} · {len(brains)} guards · armed {armed}')
        return brains

    def assemble(target):
        ident = target.get_editor_property('site_id')
        gate, width, side, door, size, landmark = specs[ident]
        move(gate, 2240)
        pc.set_control_rotation(u.Rotator(yaw=target.get_actor_rotation().yaw - 90, pitch=-8))
        yield from wait(1.)
        yield from until(u.get_world_subsystem(world, u.WorldPartitionSubsystem).is_all_streaming_completed, 120)
        move(gate, 2240)
        yield from until(lambda: len(crew()) == count(target), 30)
        yield from wait(.5)
        guards = crew()
        verify_loadout(target, guards)
        if weapons_only:
            return
        coords = [u.MathLibrary.inverse_transform_location(frame, a.get_actor_location()) for a in guards]
        report[str(target.get_editor_property('site_id'))] = [v.to_tuple() for v in coords]
        check(len(guards) == count(target) == size and all(abs(v.x)<2400 and abs(v.y)<1920 and 40<v.z<170
              for v in coords), f'{count(target)} guards on yard floor at {target.get_name()}')
        parts = target.get_components_by_class(u.InstancedStaticMeshComponent)
        check(all(c.static_mesh for c in parts) and any(c.static_mesh.get_name() == 'SM_M01_YardFence'
              and c.get_instance_count() == 71 - width for c in parts), f'fence and meshes at {target.get_name()}')

        def blocked(a, b):
            return bool(u.SystemLibrary.line_trace_single(world, point(*a), point(*b),
                        u.TraceTypeQuery.ECC_VISIBILITY, False, guards + [pawn], u.DrawDebugTrace.NONE, True))

        names = {c.static_mesh.get_name() for c in parts}
        # Include counts and local footprints. A different paint job alone must not pass.
        footprint = tuple(sorted((c.static_mesh.get_name(), round(t.translation.x), round(t.translation.y),
                                  round(t.translation.z), round(t.scale3d.x, 2), round(t.scale3d.y, 2))
                                 for c in parts if c.static_mesh.get_name() != 'SM_M01_YardFence'
                                 for i in range(c.get_instance_count()) if (t := c.get_instance_transform(i, False))))
        check(landmark in names and footprint not in layouts, f'distinct facilities {ident}')
        layouts.add(footprint)
        wall = gate - width*120 - 120
        check(blocked((wall, 1750), (wall, 2120)) and not blocked((gate, 1730), (gate, 2130))
              and not blocked((side*2200, door), (side*2620, door)), f'fence blocks, both gates open at {ident}')
        if ident == 3:
            check(not blocked((-2050, 380), (-20, 380)), 'through printworks')

        # Conservative metre grid over static collision. A swept sphere models
        # the free space needed at the feet, torso and head of a standing pawn.
        free = set()
        for x in range(-2300, 2301, 100):
            for y in range(-1800, 1801, 100):
                a = point(x,y)
                if not u.SystemLibrary.sphere_trace_single(world, a-u.Vector(0,0,47), a+u.Vector(0,0,34),
                        49, u.TraceTypeQuery.ECC_VISIBILITY, False, guards+[pawn], u.DrawDebugTrace.NONE, True):
                    free.add((x,y))
        reachable = set()
        todo = [(round(gate/100)*100, 1800)]
        while todo:
            x,y = todo.pop()
            if (x,y) not in free:
                continue
            free.remove((x,y))
            reachable.add((x,y))
            todo.extend(((x-100,y),(x+100,y),(x,y-100),(x,y+100)))
        v = u.MathLibrary.inverse_transform_location(frame, target.loot_position())
        goals = [(side*2300,door), (v.x,v.y+125)] + [(p.x,p.y) for p in coords]
        misses = [(x,y) for x,y in goals if not any((x-a)**2+(y-b)**2 < 140**2 for a,b in reachable)]
        paths[ident] = {'reachable': len(reachable), 'misses': misses}
        report['paths'] = paths
        u.log(f'YARD_PATH {ident} {paths[ident]}')

    def birdseye(target):
        cams = g.get_all_actors_of_class(world, u.CameraActor)
        if not cams:
            cmd('summon /Script/Engine.CameraActor')
            yield
            cams = g.get_all_actors_of_class(world, u.CameraActor)
        cam = cams[0]
        camera = cam.get_component_by_class(u.CameraComponent)
        camera.set_editor_property('constrain_aspect_ratio', False)
        camera.set_field_of_view(76)
        eye = point(450,3000) + u.Vector(0,0,6200)
        cam.set_actor_location_and_rotation(eye, u.MathLibrary.find_look_at_rotation(eye, point(0,200)+u.Vector(0,0,160)), False, True)
        pc.set_view_target_with_blend(cam, 0.)
        yield from wait(1.4)
        yield from photo('Yard' + str(target.get_editor_property('site_id')), ui=False)
        pc.set_view_target_with_blend(pawn, 0.)
        yield from wait(.5)

    check(len(sites) == len(by_id) == 10, 'ten distinct hideouts')
    check(all(s.get_editor_property('respawn_seconds') == 600 and not s.is_looted() for s in sites)
          and not crew(), 'default timers, unloaded crews')
    check(all(count(s) == specs[i][4] and s.get_editor_property('cash_reward') == payouts[i]
              for i, s in by_id.items()), 'guard counts and payouts for all ten yards')
    yield from tap('M')
    yield from photo('Active')
    if weapons_only:
        yield from tap('M')
        for ident in (8, 9, 10, 6, 7, 5, 4, 3, 2, 1):
            target = by_id[ident]
            frame = target.get_actor_transform()
            yield from assemble(target)
            if ident == 8:
                move(specs[ident][0], 1780)
                yield from photo('Pistol')
        # Cross the western depot gate and let an unarmed guard close the distance.
        move(0, 1710)
        yield from photo('Melee')
        fight = pc.get_editor_property('fight')
        guards = crew()
        yield from until(lambda: fight.incoming_attacker() in guards, 45)
        check(not fight.incoming_attacker().get_component_by_class(u.SDBEnemyComponent).is_armed_enemy(),
              'unarmed guard approached and initiated melee')
        yield from photo('Strike')
        return
    for ident in sorted(by_id, reverse=True):
        if not nav.map_open:
            yield from tap('M')
        anchor = by_id[ident].get_actor_location()
        delta = (anchor - pawn.get_actor_location()) / 360.
        for axis, amount in [('MouseX', delta.x), ('MouseY', (-38 if anchor.y < -101520 else 38) - delta.y)]:
            u.SDBWeaponEditorLibrary.send_test_axis(pc, axis, u.Vector2D(amount, 0))
        yield from tap('Enter' if ident % 2 == 0 else 'Gamepad_FaceButton_Bottom')
        check(nav.has_destination and (nav.destination - anchor).length() < 20, f'pin {ident}')
        nav.clear_destination()
    yield from assemble(site)
    yield from birdseye(site)
    yield from photo('Nearby')
    site.set_editor_property('respawn_seconds', 12.)
    for member in crew()[:-1]:
        g.apply_damage(member, 1000, pc, pawn, None)
    yield from wait(.4)
    approach(site)
    yield from wait(.3)
    yield from tap('F')
    check(progress.cash == 0, 'no loot with one defender left')
    for member in crew():
        g.apply_damage(member, 1000, pc, pawn, None)
    yield from wait(.4)
    move(0, 1380)
    yield from wait(.3)
    yield from tap('F')
    check(progress.cash == 0, 'no remote loot')
    yield from photo('Cleared')
    approach(site)
    yield from wait(.4)
    yield from photo('Stash')
    yield from tap('F')
    yield from wait(.3)
    check(progress.cash == 50000, 'keyboard payout')
    yield from tap('Gamepad_FaceButton_Top')
    check(progress.cash == 50000, 'duplicate blocked')
    yield from photo('Reward')
    yield from tap('Gamepad_Special_Left')
    remaining = site.remaining_seconds()
    yield from photo('Cooldown')
    check(nav.map_open and 0 < remaining <= 12 and site.remaining_seconds() == remaining,
          'paused cooldown on map')
    yield from tap('Gamepad_FaceButton_Right')
    move(0, 19000)
    yield from wait(.7)
    check(not crew(), 'old crew removed')
    move(0, 2240)
    yield from wait(3.5)
    check(site.remaining_seconds() > 0 and not crew(), 'no respawn on early return')
    yield from until(lambda: site.remaining_seconds() == 0)
    yield from wait(.5)
    check(not crew(), 'no respawn on top of player')
    yield from tap('M')
    yield from photo('Leave')
    yield from tap('M')
    move(0, 8100)
    yield from until(lambda: len(crew()) == count(site), 25)
    check(len(crew()) == count(site), 'full replacement crew')
    verify_loadout(site, crew())
    site.set_editor_property('respawn_seconds', 600.)
    for member in crew():
        g.apply_damage(member, 1000, pc, pawn, None)
    approach(site)
    yield from wait(.6)
    yield from tap('Gamepad_FaceButton_Top')
    yield from wait(.3)
    check(progress.cash == 100000 and 598 < site.remaining_seconds() <= 600,
          'gamepad payout and default cooldown')
    nav.clear_destination()
    yield from tap('M')
    yield from photo('Looted')
    yield from tap('M')

    claimed = [site]
    for ident in [8, 3, 4, 5, 6, 7, 2, 9, 10]:
        target = by_id[ident]
        frame = target.get_actor_transform()
        check(not target.is_looted(), f'independent availability {ident}')
        yield from assemble(target)
        yield from birdseye(target)
        if ident in (8, 3):
            yield from photo(f'Entrance{ident}')
        for member in crew():
            g.apply_damage(member, 1000, pc, pawn, None)
        yield from wait(.4)
        if ident == 8:
            move(0, 19000)
            yield from wait(.7)
            check(not crew(), 'unload cleared yard')
            move(0, 2240)
            yield from wait(1.5)
            check(not crew(), 'restore cleared yard without defenders')
        approach(target)
        yield from wait(.5)
        check((target.loot_position() - pawn.get_actor_location()).length() < 185, f'loot within reach {ident}')
        if ident == 8:
            yield from photo('Prompt8')
        yield from tap('F' if ident % 2 else 'Gamepad_FaceButton_Top')
        yield from wait(.3)
        check(target.is_looted() and target.remaining_seconds() > 598 and
              all(s.is_looted() and s.remaining_seconds() < target.remaining_seconds() for s in claimed),
              f'independent cooldown {ident}')
        claimed.append(target)
        check(progress.cash ==
              50000 + sum(payouts[s.get_editor_property('site_id')] for s in claimed),
              f'shared rewards {ident}')
    yield from tap('M')
    yield from photo('AllLooted')
    for ident, path in paths.items():
        check(not path['misses'], f'connected doors, stash and posts {ident}')
    report['remaining'] = {k: s.remaining_seconds() for k, s in by_id.items()}
    yield from tap('M')


if weapons_only:
    ed = u.get_editor_subsystem(u.UnrealEditorSubsystem)
    assert '-renderoffscreen' in u.SystemLibrary.get_command_line().lower() and not ed.get_game_world()
    assert ed.get_editor_world().get_package().get_name() == '/Game/Maps/L_SDB_Integration'
    runpy.run_path(str(here.parent / 'Core/Check-Editor.py'))
    assert u.get_editor_subsystem(u.LevelEditorSubsystem).load_level('/Game/Maps/L_SDB_HanbitOpenWorld')

runpy.run_path(str(here / 'HanbitCity/Time/Session.py'),
               init_globals={'output_dir': out, 'capture': capture})
