"""Blender 4.5. Generate the two ironwork modules used by the Geumhwa escape route."""
from pathlib import Path
import bpy,sys
dest=Path(__file__).resolve().parents[2]/'Game/SourceArt/Missions/Geumhwa'
dest.mkdir(parents=True,exist_ok=True)

def build(low):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    label='SM_M01_'+('IronGate' if low else 'YardFence')
    mesh=bpy.data.meshes.new(label)
    obj=bpy.data.objects.new(label,mesh)
    bpy.context.collection.objects.link(obj)
    verts,faces,slots,ids=[],[],[],[]
    def box(mat,x,y,z,w,d,h):
        if mat not in slots:
            mesh.materials.append(bpy.data.materials.new(mat))
            slots.append(mat)
        n=len(verts)
        for k in (-1,1):
            for i,j in ((-1,-1),(1,-1),(1,1),(-1,1)):
                verts.append((x+i*w*.5,y+j*d*.5,z+k*h*.5))
        for f in ((3,2,1,0),(4,5,6,7),(0,1,5,4),(1,2,6,5),(2,3,7,6),(3,0,4,7)):
            faces.append(tuple(n+i for i in f))
            ids.append(slots.index(mat))
    height=1.25 if low else 2.36
    for x in ((-1.20,1.20) if low else (-1.20,)):
        post=height if not low else 1.42
        box('Patina',x,0,post/2,.096,.104,post)
        box('dark',x,0,post+.012,.127,.134,.027)
        box('steel',x,0,.023,.21,.19,.046)
        box('dark',x,0,.165,.12,.13,.255)
        for j in range(3):
            box('gold' if low else 'steel',x,0,.37+j*.118,.103,.112,.052)
        for a in (-1,1):
            for b in (-1,1):box('Alloy',x+.08*a,.067*b,.054,.021,.021,.018)
    for i in range(0 if low else 17):
        x=(i-8)*.132
        box('Patina',x,0,height*.5,.030,.036,height-.16)
        for z in (.19,height-.2):box('steel',x,0,z,.044,.052,.055)
    if not low:
        for z in (.105,height-.098):
            box('dark',0,0,z,2.315,.068,.084)
        box('Patina',0,0,.30,2.31,.058,.043)
    box('steel',0,0,height-.028,2.319,.093,.056)
    if low:
        # Keep the hand contact surface and the worn yellow marker above the Fab panel.
        box('gold',0,0,height-.029,1.83,.104,.059)
        for x in (-.83,-.76,.76,.83):
            box('dark',x,0,height-.03,.039,.112,.067)
    else:
        box('Patina',0,0,1.10,2.315,.059,.052)
        box('steel',0,0,2.075,2.315,.059,.037)
    mesh.from_pydata(verts,[],faces)
    mesh.update()
    for p,i in zip(mesh.polygons,ids):p.material_index=i
    bpy.context.view_layer.objects.active=obj
    obj.select_set(True)
    mod=obj.modifiers.new('Rolled edges','BEVEL')
    mod.width=.004
    mod.segments=3
    mod.harden_normals=True
    bpy.ops.object.modifier_apply(modifier=mod.name)
    uv=mesh.uv_layers.new(name='UVMap')
    for p in mesh.polygons:
        a,b=((1,2),(0,2),(0,1))[max(range(3),key=lambda j:abs(p.normal[j]))]
        for i in p.loop_indices:
            v=mesh.vertices[mesh.loops[i].vertex_index].co
            uv.data[i].uv=(v[a]*.78,v[b]*.78)
    obj.modifiers.new('Normals','WEIGHTED_NORMAL')
    if low:
        src=Path(__file__).resolve().parents[2]/'.setup/HanbitDemoStudy/Club/Deliveries/GateSteel.blend'
        with bpy.data.libraries.load(str(src)) as (source,target):
            target.meshes=['GateSteel']
        panel=bpy.data.objects.new('GateSteel',target.meshes[0])
        bpy.context.collection.objects.link(panel)
        panel.scale=(2.36/2.26,1.,1.20)
        panel.select_set(True)
        bpy.ops.object.modifier_apply(modifier='Normals')
        bpy.ops.object.join()
    if not low:
        bpy.ops.mesh.primitive_cube_add(size=1,location=(0,0,height*.5))
        part=bpy.context.object
        part.name=part.data.name='UCX_'+label+'_00'
        part.dimensions=(2.4,.115,height)
        bpy.ops.object.transform_apply(location=True,rotation=True,scale=True)
    bpy.context.view_layer.objects.active=obj
    bpy.ops.export_scene.fbx(filepath=str(dest/(label+'.fbx')),object_types={'MESH'},use_triangles=True,bake_anim=False,mesh_smooth_type='FACE')

if '--gate-only' not in sys.argv:build(False)
build(True)
