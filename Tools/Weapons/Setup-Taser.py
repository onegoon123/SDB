"""Import the original police stun device in a dedicated UE editor. Never change DA_Pistol."""
from pathlib import Path
import json
import unreal as u

tools=u.AssetToolsHelpers.get_asset_tools()
assets=u.EditorAssetLibrary
ed=u.get_editor_subsystem(u.UnrealEditorSubsystem)
assert not ed.get_game_world()
out="/Game/Weapons/Taser"
source=Path(__file__).resolve().parents[2]/"Game/SourceArt/Weapons/Taser"
assets.make_directory(out)


def save(obj):
    assert assets.save_loaded_asset(obj,False),obj


def load_file(filename,kind):
    task=u.AssetImportTask()
    task.filename=str(source/filename)
    task.destination_path=out
    task.automated=task.replace_existing=True
    if kind==u.StaticMesh:
        task.factory=u.FbxFactory()
        opt=u.FbxImportUI()
        opt.automated_import_should_detect_type=False
        opt.mesh_type_to_import=u.FBXImportType.FBXIT_STATIC_MESH
        opt.import_materials=opt.import_textures=opt.import_as_skeletal=False
        data=opt.static_mesh_import_data
        data.auto_generate_collision=data.generate_lightmap_u_vs=False
        data.combine_meshes=data.convert_scene=data.convert_scene_unit=True
        task.options=opt
    tools.import_asset_tasks([task])
    obj,=[a for a in task.get_objects() if isinstance(a,kind)]
    return obj


def finish(name,color,metal,rough,glow=False):
    path=out+"/M_Taser"+name
    if assets.does_asset_exist(path):
        return u.load_asset(path)
    mat=tools.create_asset("M_Taser"+name,out,u.Material,u.MaterialFactoryNew())
    e=u.MaterialEditingLibrary
    mp=u.MaterialProperty
    rgb=e.create_material_expression(mat,u.MaterialExpressionConstant3Vector,-320,0)
    rgb.set_editor_property("constant",u.LinearColor(*color,1))
    assert e.connect_material_property(rgb,"",mp.MP_BASE_COLOR)
    if glow:
        assert e.connect_material_property(rgb,"",mp.MP_EMISSIVE_COLOR)
    for y,v,prop in [(180,metal,mp.MP_METALLIC),(310,rough,mp.MP_ROUGHNESS)]:
        node=e.create_material_expression(mat,u.MaterialExpressionConstant,-320,y)
        node.set_editor_property("r",v)
        assert e.connect_material_property(node,"",prop)
    e.recompile_material(mat)
    save(mat)
    return mat


mesh=load_file("SM_SDB_Taser.fbx",u.StaticMesh)
slots=dict(Signal=((1.,.55,.009),.06,.33),Rubber=((.009,.014,.019),.01,.66),
           Gunmetal=((.054,.072,.095),.62,.32),Contact=((.52,.59,.66),.86,.22),Diode=((.23,3.,5.),0.,.22,True))
used=set()
for i,slot in enumerate(mesh.get_editor_property("static_materials")):
    key=str(slot.get_editor_property("material_slot_name"))
    u.log("TASER_SLOT "+key)
    mesh.set_material(i,finish(key,*slots[key]))
    used.add(key)
assert used==set(slots)
bounds=mesh.get_bounding_box()
u.log("TASER_BOUNDS "+str(bounds))
assert 10.9<bounds.max.x<11.9 and -8.7<bounds.min.x<-7.8 and bounds.min.z<-9.4
save(mesh)
sound=load_file("S_Taser.wav",u.SoundWave)
save(sound)
path=out+"/DA_Taser"
data=u.load_asset(path) if assets.does_asset_exist(path) else assets.duplicate_asset("/Game/Weapons/Pistol/DA_Pistol",path)
cal=json.loads(Path(__file__).with_name("WeaponGripOffsets.json").read_text())["Pistol"]
grip=u.Transform(location=u.Vector(*cal["translation"]),rotation=u.Quat(*cal["quaternion"]).rotator())
grip.translation+=u.MathLibrary.transform_direction(grip,u.Vector(6,0,1))
data.modify()
data.set_editor_properties(dict(display_name=u.Text("테이저"),weapon_mesh=None,hud_icon=None,
    taser_model=mesh,wire_material=finish("Wire",(.8,3.6,6.5),0.,.38,True),discharge_sound=sound,
    grip_transform=grip,damage=0.,range=600.,magazine_size=1,starting_reserve=0,fire_interval=4.,
    automatic=False,recoil_pitch=0.,reload_animation=None))
assert data.equip_animation and data.aim_animation and data.fire_animation
save(data)
u.log("TASER_READY "+str(mesh.get_num_triangles(0)))
