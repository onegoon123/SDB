"""Run in a clean Hanbit editor. Missing sequences are created, existing artist edits are left intact."""
from pathlib import Path
import json,runpy,math
import unreal as u
root=Path(__file__).resolve().parents[2]
club=root/'Tools/World/HanbitCity/Club840'
e=runpy.run_path(str(club/'Entrance.py'))
load,save,assets,tools,template,add,compile_bp=(e[k] for k in ('load','save','assets','tools','template','add','compile_bp'))
folder='/Game/Missions/Geumhwa/'
data=json.loads((root/'Game/Content/Missions/Geumhwa/Mission.json').read_text(encoding='utf-8-sig'))
edit=globals().get('mode','verify')=='apply'
ed=u.get_editor_subsystem(u.UnrealEditorSubsystem)
aa=u.get_editor_subsystem(u.EditorActorSubsystem)
assert not ed.get_game_world() and ed.get_editor_world().get_package().get_name()==data['map']
frame=u.Transform(location=u.Vector(*data['club']['origin']),rotation=u.Rotator(yaw=data['club']['yaw']))
def point(coords,absolute=False):
    x,y,z=coords[:3]
    return u.Vector(x,y,z) if absolute else u.MathLibrary.transform_location(frame,u.Vector(x*100,-y*100,z*100))
def pose(key):return point(data['points'][key],key in data['worldPoints'])
def partner():
    name='BP_M01_Partner'
    if assets.does_asset_exist(folder+name):return load(folder+name)
    assert edit
    kh=e['api']
    visual=assets.duplicate_asset(kh['kh']+'BP_KH',folder+'BP_M01_Junho')
    b=template(visual,'Body')
    b.set_editor_property('anim_class',load(kh['out']+'/ABP_KH_Retarget').generated_class())
    b.set_editor_property('animation_mode',u.AnimationMode.ANIMATION_BLUEPRINT)
    template(visual,'SkeletalMesh1').set_editor_properties(dict(visible=False,hidden_in_game=True))
    top=template(visual,'SkeletalMesh3')
    coat=assets.duplicate_asset(kh['kh']+'Clothing/MI_WI_OA_Hoodie_M_top_hoodie',folder+'MI_M01_Wine')
    for k in ('C_color','diffuse_color_1','diffuse_color_2','B_diffuse_color_1'):
        u.MaterialEditingLibrary.set_material_instance_vector_parameter_value(coat,k,u.LinearColor(.164,.022,.012,1.))
    u.MaterialEditingLibrary.update_material_instance(coat)
    save(coat)
    for i in range(top.get_num_materials()):top.set_material(i,coat)
    compile_bp(visual)
    factory=u.BlueprintFactory()
    factory.set_editor_property('parent_class',u.Actor.static_class())
    actor=tools.create_asset(name,folder.rstrip('/'),u.Blueprint,factory)
    driver=add(actor,'PartnerPose',u.SkeletalMeshComponent)
    driver.set_skeletal_mesh_asset(load('/Game/Characters/UEFN_Mannequin/Meshes/SKM_UEFN_Mannequin'))
    driver.set_editor_properties(dict(relative_rotation=u.Rotator(yaw=-90),hidden_in_game=True,cast_shadow=False,
        visibility_based_anim_tick_option=u.VisibilityBasedAnimTickOption.ALWAYS_TICK_POSE_AND_REFRESH_BONES))
    driver.set_collision_profile_name('NoCollision')
    driver.override_animation_data(load(data['idle']),True,True,.31,1.)
    add(actor,'Outfit',u.ChildActorComponent,'PartnerPose').set_editor_properties(dict(
        child_actor_class=visual.generated_class(),relative_scale3d=u.Vector(.94,.94,.914)))
    return compile_bp(actor)

def extras(seq):
    cls=load(e['folder']+'BP_840_Doorman').generated_class()
    for key in ['AmbushA','AmbushB']:
        p=pose(key)
        p.z-=101
        r=u.Rotator(yaw=data['club']['yaw']+data['points'][key][3])
        visitor=aa.spawn_actor_from_class(cls,p,r,True)
        try:
            visitor.set_actor_enable_collision(False)
            binding=seq.add_spawnable_from_instance(visitor)
            binding.set_name('M01_Visitor_'+key[-1])
            section=binding.add_track(u.MovieScene3DTransformTrack).add_section()
            section.set_range(0,seq.get_playback_end())
            for ch,v in zip(section.get_all_channels(),[p.x,p.y,p.z,0.,0.,r.yaw,1.,1.,1.]):
                ch.set_default(v)
        finally:aa.destroy_actor(visitor)

def sequence(stage):
    path=stage['sequence'].split('.')[0]
    if assets.does_asset_exist(path):return load(path)
    assert edit,path
    seq=tools.create_asset(path.split('/')[-1],folder.rstrip('/'),u.LevelSequence,u.LevelSequenceFactoryNew())
    seq.set_display_rate(u.FrameRate(30,1))
    seq.set_playback_start(0)
    seq.set_playback_end(round(stage['seconds']*30))
    track=seq.add_track(u.MovieSceneCameraCutTrack)
    shots=data['scenes'][stage['scene']]
    absolute=stage['point'] in data['worldPoints']
    for i,shot in enumerate(shots):
        a=round(shot['at']*30)
        b=round(shots[i+1]['at']*30) if i+1<len(shots) else seq.get_playback_end()
        p,t=point(shot['eye'],absolute),point(shot['look'],absolute)
        r=u.MathLibrary.find_look_at_rotation(p,t)
        cam=aa.spawn_actor_from_class(u.CameraActor,p,r,True)
        try:
            cam.camera_component.set_field_of_view(68.)
            binding=seq.add_spawnable_from_instance(cam)
            binding.set_name('M01_'+stage['scene']+'_'+str(i+1))
            section=binding.add_track(u.MovieScene3DTransformTrack).add_section()
            section.set_range(a,b)
            channels=section.get_all_channels()
            for ch,value in zip(channels,[p.x,p.y,p.z,r.roll,r.pitch,r.yaw,1.,1.,1.]):
                ch.set_default(value)
            channels[2].add_key(u.FrameNumber(a),p.z)
            channels[2].add_key(u.FrameNumber(b-1),p.z+5.)
            cut=track.add_section()
            cut.set_range(a,b)
            cut.set_camera_binding_id(seq.get_binding_id(binding))
        finally:aa.destroy_actor(cam)
    if stage['scene']=='Cross':extras(seq)
    save(seq)
    return seq

def escape_route():
    route=runpy.run_path(str(Path(__file__).with_name('Escape-Route.py')))
    return route['install'](globals())

def validate_script():
    stages=data['stages']
    pts=data['points']
    assert data['version']==1 and stages[0]['radius']>0 and stages[0]['checkpoint'] in pts
    assert len({s['id'].lower() for s in stages})==len(stages)
    assert set(data['worldPoints'])<=set(pts)
    for key in ('walk','idle'):
        assert isinstance(load(data[key].split('.')[0]),u.AnimSequence)
    car=None
    checks=[]
    total=0
    for s in stages:
        stage=s['id']
        action=s['kind']
        assert action in ('Board','Scene','Walk','Park','Chase','Drive','Encounter'),stage
        assert s['objective'].strip() and s['point'] in pts,stage
        for ref in ['partnerPoint','vehiclePoint','checkpoint']:
            if ref in s:assert s[ref] in pts,(stage,ref,s[ref])
        if 'checkpoint' in s:
            car=None
            checks.append(stage)
        car=s.get('vehiclePoint',car)
        if action in ('Board','Chase','Drive','Park'):assert car,(stage,'vehiclePoint')
        if action=='Board':assert car==s['point'],stage
        if action in ('Chase','Drive','Walk','Park'):assert s['radius']>0,stage
        if action in ('Scene','Chase'):assert s['seconds']>0,stage
        if action=='Encounter':assert s['spawns'] and set(s['spawns'])<=set(pts),stage
        last=0
        for cue in sorted(s.get('lines',[]),key=lambda c:c['at']):
            assert cue['seconds']>0 and cue['at']>=last-.001 and cue['text'].strip(),(stage,cue)
            last=cue['at']+cue['seconds']
            if cue.get('voice'):assert isinstance(load(cue['voice'].split('.')[0]),u.SoundBase),stage
            total+=1
        if action=='Scene' and not s.get('sequence'):assert last<=s['seconds']+.001,stage
    return dict(stages=len(stages),lines=total,checkpoints=checks)
def setup():
    stats=validate_script()
    assert assets.load_blueprint_class(data['vehicle'].split('.')[0])
    assert partner().generated_class().get_path_name()==data['partner']
    report=dict(escapeRoute=escape_route(),sequences={},**stats)
    for stage in data['stages']:
        assert stage['point'] in data['points']
        if 'sequence' in stage:
            s=sequence(stage)
            assert len(s.find_tracks_by_exact_type(u.MovieSceneCameraCutTrack)) and s.get_playback_end()>0
            rate=s.get_display_rate()
            duration=(s.get_playback_end()-s.get_playback_start())*rate.denominator/rate.numerator
            assert all(c['at']+c['seconds']<=duration+.001 for c in stage.get('lines',[])),stage['id']
            report['sequences'][stage['id']]=[s.get_playback_end(),len(s.get_bindings())]
    return report
if __name__ in ('__main__','<run_path>'):report=setup()
