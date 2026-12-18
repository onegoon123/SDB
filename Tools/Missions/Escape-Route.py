"""M01 yard props and traversal volumes. Called by Setup-Geumhwa.py in the Hanbit editor."""
from pathlib import Path
import unreal as u

def install(ctx):
    e,load,aa,pose,data,edit=[ctx[k] for k in ('e','load','aa','pose','data','edit')]
    src=ctx['root']/'Game/SourceArt/Missions/Geumhwa'
    folder=ctx['folder']
    assets,lib=e['assets'],e['lib']
    def metal(name):
        if assets.does_asset_exist(folder+name):
            return load(folder+name)
        assert edit,name
        return import_metal(e,src,folder,name)
    wall=metal('SM_M01_YardFence')
    gate=metal('SM_M01_IronGate')
    pallet=load('/Game/Megascans/3D_Assets/Wooden_Pallet_00/Wooden_Pallet_LOD0_texcdfcda')
    def create_visual():
        path=folder+'BP_M01_LoadingYard'
        if assets.does_asset_exist(path):bp=load(path)
        else:
            assert edit
            factory=u.BlueprintFactory()
            factory.set_editor_property('parent_class',u.Actor.static_class())
            bp=e['tools'].create_asset('BP_M01_LoadingYard',folder.rstrip('/'),u.Blueprint,factory)
        if not edit:return bp
        # Local positions use the same metre coordinates as the mission script.
        def transform(x,y,z,yaw=0,sx=1,sy=1,sz=1):
            return u.Transform(location=u.Vector(100*x,-100*y,100*z),rotation=u.Rotator(yaw=yaw),scale=u.Vector(sx,sy,sz))
        def group(key,mesh,poses,block=False):
            c=e['add'](bp,key,u.InstancedStaticMeshComponent)
            c.set_static_mesh(mesh)
            c.clear_instances()
            c.set_collision_profile_name('BlockAll' if block else 'NoCollision')
            c.set_editor_properties(dict(generate_overlap_events=False,can_ever_affect_navigation=False))
            c.add_instances(poses,False,False,False)
        group('YardRail',wall,[transform(-15.60,13.60-i*2.4,0,90) for i in range(10)]+
            [transform(-14.40+i*2.40,14.80,0) for i in range(5)],True)
        x,y,_,_=data['points']['Fence']
        group('IronGate',gate,[transform(x,y,0,0,1.012)])
        deck=[]
        def stack(x,y,h,count,width,depth):
            for i in range(count):
                yaw=(180 if i%2 else 0)+(1.6,-.5,.5,0,-1.25)[i%5]
                deck.append(transform(x+(.008 if i%2 else -.008),y,(i+.045)*h/count,yaw,
                    width/1.02,depth/.7064,h/(count*.1443)))
        x,y,_,_=data['points']['Hurdle']
        for side in (-1,1):stack(x+side*.585,y,1.,7,1.14,.62)
        stack(-15.03,-.15,1.54,11,.90,1.02)
        stack(-8.28,14.09,1.36,10,1.19,1.07)
        group('Freight',pallet,deck)
        for key,x,y,w,d,h in [('AlleyStack',-15.03,-.15,.90,1.02,1.54),('YardStack',-8.28,14.09,1.19,1.07,1.36)]:
            c=e['add'](bp,key,u.BoxComponent)
            c.set_box_extent(u.Vector(w*50,d*50,h*50),False)
            c.set_collision_profile_name('BlockAll')
            c.set_editor_properties(dict(relative_location=u.Vector(x*100,-y*100,h*50),
                generate_overlap_events=False,can_ever_affect_navigation=False))
        return e['compile_bp'](bp)
    visual=create_visual()
    names={'Vault':'M01 | 금화회관 골목 팔레트','IronGate':'M01 | 금화회관 탈출 철창','Yard':'M01 | 금화회관 하역장 울타리'}
    wp=u.WorldPartitionBlueprintLibrary
    wp.load_actors([d.guid for d in wp.get_actor_descs() if str(d.label) in list(names.values())+['M01 | 금화회관 옆 골목 난간']])
    saved=[]
    def instance(key,cls,pos,yaw):
        tag='SDB.M01.'+key
        candidates=[a for a in aa.get_all_level_actors() if a.actor_has_tag(tag)]
        assert len(candidates)<=1,key
        if not candidates:
            assert edit,key
            a=aa.spawn_actor_from_class(cls,pos,u.Rotator(yaw=yaw))
        else:a=candidates[0]
        assert a.get_class()==cls
        if edit:
            a.modify()
            a.tags=list({str(t) for t in a.tags}|{tag})
            a.set_actor_label(names[key])
            a.set_actor_location_and_rotation(pos,u.Rotator(yaw=yaw),False,True)
        assert a.is_spatially_loaded
        saved.append(a.get_package())
        return a
    yaw=data['club']['yaw']
    cls=assets.load_blueprint_class('/Game/Levels/LevelPrototyping/LevelBlock_Traversable')
    for key,location,depth,height in [('Vault','Hurdle',.62,1.),('IronGate','Fence',.34,1.25)]:
        pos=pose(location)
        a=instance(key,cls,pos,yaw+90)
        if edit:
            a.set_actor_scale3d(u.Vector(depth,2.44,height))
            a.set_editor_property('auto_name_from_height',False)
            a.set_editor_property('use_level_visuals_color',False)
            a.text_render.set_text('')
            for c in a.get_components_by_class(u.StaticMeshComponent)+a.get_components_by_class(u.TextRenderComponent):
                c.set_visibility(False)
                c.set_hidden_in_game(True)
            center,bounds=a.get_actor_bounds(True)
            a.set_actor_location(a.get_actor_location()+pos-u.Vector(center.x,center.y,center.z-bounds.z),False,True)
        assert not a.use_level_visuals_color,key
        c,b=a.get_actor_bounds(True)
        assert (c-u.Vector(0,0,b.z)-pos).length()<2 and abs(b.z-height*50)<1,(key,c,b,pos)
    yard=instance('Yard',visual.generated_class(),u.Vector(*data['club']['origin']),yaw)
    groups={c.get_name():c.get_instance_count() for c in yard.get_components_by_class(u.InstancedStaticMeshComponent)}
    assert groups=={'YardRail':15,'IronGate':1,'Freight':35},groups
    if edit:assert u.EditorLoadingAndSavingUtils.save_packages(saved,True)
    return [p.get_name() for p in saved]

def import_metal(e,src,folder,name,replace=False):
    task=u.AssetImportTask()
    task.filename=str(src/(name+'.fbx'))
    task.destination_path=folder.rstrip('/')
    task.automated=True
    task.replace_existing=task.replace_existing_settings=replace
    task.factory=u.FbxFactory()
    opts=u.FbxImportUI()
    opts.automated_import_should_detect_type=False
    opts.mesh_type_to_import=u.FBXImportType.FBXIT_STATIC_MESH
    opts.import_as_skeletal=opts.import_materials=opts.import_textures=False
    d=opts.static_mesh_import_data
    d.auto_generate_collision=d.generate_lightmap_u_vs=False
    d.combine_meshes=d.convert_scene=d.convert_scene_unit=True
    task.options=opts
    world=u.get_editor_subsystem(u.UnrealEditorSubsystem).get_editor_world()
    flag='Interchange.FeatureFlags.Import.FBX'
    old=u.SystemLibrary.get_console_variable_int_value(flag)
    try:
        if replace:u.SystemLibrary.execute_console_command(world,flag+' 0')
        e['tools'].import_asset_tasks([task])
    finally:
        if replace:u.SystemLibrary.execute_console_command(world,flag+' '+str(old))
    a=e['load'](folder+name)
    assert a.get_name()==name
    for i,slot in enumerate(a.get_editor_property('static_materials')):
        mat=str(slot.get_editor_property('imported_material_slot_name'))
        a.set_material(i,e['load'](e['folder']+'MI_840_'+mat))
    e['save'](a)
    return a

