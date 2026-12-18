"""Blender background script. Units are metres. Origin is at the palm/wrist."""
from pathlib import Path
import bpy, math
from mathutils import Vector
from math import sin,cos,tau

out=Path(__file__).resolve().parents[2]/"Game/SourceArt/Street"
out.mkdir(parents=True,exist_ok=True)
bpy.ops.wm.read_factory_settings(use_empty=True)
mats={k:bpy.data.materials.new(k) for k in ["Canopy","Trim","Steel","Grip"]}
def finish(k):
    bpy.context.object.data.materials.append(mats[k])

def tube(a,b,r,k="Steel"):
    a,b=Vector(a),Vector(b)
    bpy.ops.mesh.primitive_cylinder_add(vertices=10,radius=r,depth=(a-b).length,location=(a+b)*.5)
    bpy.context.object.rotation_euler=(b-a).to_track_quat("Z","Y").to_euler()
    finish(k)

def export(name):
    bpy.ops.object.select_all(action="SELECT")
    bpy.ops.object.join()
    body=bpy.context.object
    bpy.ops.object.origin_set(type="ORIGIN_CURSOR")
    body.name=name
    bpy.ops.export_scene.fbx(filepath=str(out/(name+".fbx")),use_selection=True,object_types={"MESH"},
        bake_anim=False,use_triangles=True,apply_scale_options="FBX_SCALE_NONE",mesh_smooth_type="FACE")
    bpy.ops.object.delete()

tube((0,0,-.075),(0,0,.794),.005)
tube((0,0,-.10),(0,0,.08),.016,"Grip")
tube((0,0,.77),(0,0,.812),.012,"Trim")
for i in range(8):
    def pt(u,v):
        a=tau*(i+u)/8
        r=.58*v*(1-.055*sin(math.pi*u))
        return (r*cos(a),r*sin(a),.78-.196*v**1.68-.02*v*sin(math.pi*u))
    vertices=[pt(u/6,v/6) for v in range(7) for u in range(7)]
    faces=[(j,j+7,j+8,j+1) for j in range(42) if j%7!=6]
    mesh=bpy.data.meshes.new("cloth")
    mesh.from_pydata(vertices,[],faces)
    obj=bpy.data.objects.new("gore",mesh)
    bpy.context.collection.objects.link(obj)
    mesh.materials.append(mats["Canopy"])
    mesh.materials.append(mats["Trim"])
    for f in mesh.polygons:
        f.material_index=int(f.index>=30)
        f.use_smooth=True
    for v in range(6): tube(pt(0,v/6),pt(0,(v+1)/6),.003)
    tube((0,0,.52),pt(0,.6),.003)
export("SM_RainUmbrella")
# Hinge and ratchet pivot around local X.
for x in (-.009,.009):
    bpy.ops.mesh.primitive_torus_add(major_radius=.044,minor_radius=.005,major_segments=28,minor_segments=8,
        location=(x,0,0),rotation=(0,math.pi/2,0))
    finish("Steel")
tube((-.013,0,-.043),(.013,0,-.043),.016,"Grip")
tube((-.014,0,.043),(.014,0,.043),.009)
bpy.ops.mesh.primitive_torus_add(major_radius=.013,minor_radius=.003,major_segments=18,minor_segments=6,
    location=(0,0,-.063),rotation=(math.pi/2,0,0))
finish("Steel")
export("SM_Cuff")
