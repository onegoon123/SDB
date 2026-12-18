"""Blender -b --factory-startup -P Tools/Weapons/Build-Taser.py. Centimetres, +X forward."""
from pathlib import Path
import bpy, bmesh, math, wave, random, struct

out=Path(__file__).resolve().parents[2]/"Game/SourceArt/Weapons/Taser"
out.mkdir(parents=True,exist_ok=True)
bpy.ops.wm.read_factory_settings(use_empty=True)
materials={}
for name, rgb in {"Signal":(1,.62,.018),"Rubber":(.017,.022,.03),"Gunmetal":(.085,.11,.14),
                  "Contact":(.48,.53,.57),"Diode":(.15,.92,1.)}.items():
    mat=bpy.data.materials.new(name)
    mat.diffuse_color=(*rgb,1)
    materials[name]=mat

def part(name,mat,rounding):
    obj=bpy.context.object
    obj.name=name
    bpy.ops.object.transform_apply(location=True,rotation=True,scale=True)
    obj.data.materials.append(materials[mat])
    bm=bmesh.new()
    bm.from_mesh(obj.data)
    bmesh.ops.recalc_face_normals(bm,faces=list(bm.faces))
    bm.to_mesh(obj.data)
    bm.free()
    if rounding:
        mod=obj.modifiers.new("Mould radius","BEVEL")
        mod.width=rounding*.01
        mod.segments=3
        mod.limit_method="ANGLE"
        bpy.ops.object.modifier_apply(modifier=mod.name)

def shell(name,mat,outline,width,r=.12,y=0):
    n=len(outline)
    vs=[(x*.01,(y+s*width/2)*.01,z*.01) for s in (-1,1) for x,z in outline]
    fs=[tuple(range(n)),tuple(reversed(range(n,n*2)))]
    fs+=[(i,i+n,(i+1)%n+n,(i+1)%n) for i in range(n)]
    data=bpy.data.meshes.new(name)
    data.from_pydata(vs,[],fs)
    obj=bpy.data.objects.new(name,data)
    bpy.context.collection.objects.link(obj)
    bpy.context.view_layer.objects.active=obj
    part(name,mat,r)

def box(name,mat,x,y,z,dx,dy,dz,r=.08,a=0):
    bpy.ops.mesh.primitive_cube_add(size=1,location=(x*.01,y*.01,z*.01),rotation=(0,math.radians(a),0))
    bpy.context.object.dimensions=(dx*.01,dy*.01,dz*.01)
    part(name,mat,r)

def pin(mat,x,y,z,r,length,side=False):
    bpy.ops.mesh.primitive_cylinder_add(vertices=16,radius=r*.01,depth=length*.01,
        location=(x*.01,y*.01,z*.01),rotation=(math.pi/2,0,0) if side else (0,math.pi/2,0))
    part("Pin",mat,.035)

# Sculpted two-piece shell, rubberised grip, inset side panels and replaceable tip.
shell("Frame","Rubber",[(-6,2),(-5,4.6),(5.1,4.6),(6,3.2),(6,-1.1),(3,-1.2),(2.6,.73),(-1.6,.73),
    (-1.5,-2.3),(-3.8,-9.3),(-7.8,-9.1),(-5.2,-.6),(-5.7,1)],3.1,.29)
shell("Housing","Signal",[(-6,1.4),(-6,4),(-4.9,5.5),(4.8,5.5),(6,4.6),(6,.4),
    (3.2,.4),(2.6,1),(-2.2,1),(-3.6,-.1),(-5,-.1)],3.75,.27)
shell("Battery","Rubber",[(-8.3,-9.7),(-7.9,-8.2),(-3.6,-8.2),(-3.2,-9.7)],3.45,.2)
box("Heel","Signal",-5.75,0,-9.44,4.95,3.54,.52)
box("Guard","Gunmetal",.36,0,-2.06,5.7,1.45,.57,.18)
box("Guard","Gunmetal",2.97,0,-.65,.55,1.45,3.1,.16,12)
# Opening for the trigger is cut into the frame profile below the housing.
box("Trigger","Signal",.08,0,-.18,.58,1.24,2.12,.12,-19)
box("TopRail","Gunmetal",-.2,0,5.53,9.3,2,.44)
box("RearSight","Rubber",-4.6,0,5.92,1.28,2.3,.66)
box("FrontSight","Rubber",5.75,0,5.54,.68,.54,.77)
box("Pack","Rubber",8,0,2.49,5,4.02,5.82,.28)
box("Band","Signal",8.88,0,2.49,.76,4.10,5.91,.15)
box("Face","Gunmetal",10.57,0,2.47,.56,3.84,5.38,.16)
for z in (1.12,3.86):
    pin("Rubber",10.91,0,z,1.02,.38)
    pin("Contact",11.12,0,z,.78,.19)
    pin("Rubber",11.24,0,z,.51,.11)
for s in (-1,1):
    shell("Insert","Gunmetal",[(-5.2,3.85),(-4.4,4.8),(.85,4.8),(.22,3),(-4.76,3)],.13,.05,1.87*s)
    for i in range(5):
        box("Vent","Rubber",1.45+.72*i,1.89*s,3.95,.31,.13,1.54,.045,19)
    for i in range(6):
        box("GripTread","Gunmetal",-3.94-.29*i,1.54*s,-2.45-.87*i,2.77,.18,.32,.075,5)
    for x in (-4.8,4.87):
        pin("Gunmetal",x,1.87*s,1.88,.29,.21,True)
        pin("Contact",x,1.98*s,1.88,.125,.04,True)
    box("Latch","Gunmetal",6.8,2*s,2.47,1.54,.32,1.34,.14)
    for i in range(3):
        box("LED","Diode",-3.94+.64*i,1.96*s,3.91,.37,.12,.56,.04)
    shell("Bolt","Signal",[(-.63,4.63),(-1.34,3.87),(-.88,3.87),(-1.05,3.18),
                          (.02,4.08),(-.52,4.08),(-.1,4.63)],.12,.012,2*s)
    pin("Contact",10.96,s*1.33,2.49,.16,.62)
box("Status","Diode",-6.01,0,3.5,.14,1.43,.36)
bpy.ops.object.select_all(action="SELECT")
bpy.ops.object.join()
body=bpy.context.object
body.name="SM_SDB_Taser"
bpy.ops.export_scene.fbx(filepath=str(out/"SM_SDB_Taser.fbx"),use_selection=True,object_types={"MESH"},
    bake_anim=False,use_triangles=True,apply_scale_options="FBX_SCALE_NONE",mesh_smooth_type="FACE")
# Original short stylised electric snap with a decaying train of clicks.
rng=random.Random(419)
rate=44100
sound=bytearray()
for i in range(int(.46*rate)):
    t=i/rate
    n=rng.uniform(-1,1)
    pulse=math.exp(-410*(t%.041))
    value=(.52*n+.35*math.sin(2*math.pi*3260*t))*pulse*math.exp(-4*t)
    value+=(.48*math.sin(2*math.pi*(290-850*t)*t)+.35*n)*math.exp(-86*t)
    sound.extend(struct.pack("<h",int(29200*max(-1,min(1,value)))))
with wave.open(str(out/"S_Taser.wav"),"wb") as f:
    f.setparams((1,2,rate,0,"NONE","NONE"))
    f.writeframes(sound)
print("SDB_TASER",body.dimensions[:],len(body.data.polygons))
