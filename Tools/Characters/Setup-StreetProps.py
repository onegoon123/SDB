"""Import original city props and sound effects into a dedicated editor session."""
from pathlib import Path
import unreal as u

tools=u.AssetToolsHelpers.get_asset_tools()
assets=u.EditorAssetLibrary
ed=u.get_editor_subsystem(u.UnrealEditorSubsystem)
assert not ed.get_game_world()
out="/Game/Street"
source=Path(__file__).resolve().parents[2]/"Game/SourceArt/Street"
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
    path=out+"/M_Street"+name
    if assets.does_asset_exist(path):
        return u.load_asset(path)
    mat=tools.create_asset("M_Street"+name,out,u.Material,u.MaterialFactoryNew())
    e=u.MaterialEditingLibrary
    mat.set_editor_property("two_sided",True)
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


slots=dict(Canopy=((.018,.070,.13),.04,.44),Trim=((.17,.39,.46),.12,.42),
           Steel=((.43,.48,.53),.82,.22),Grip=((.025,.026,.034),.38,.52))
for model in ("SM_RainUmbrella","SM_Cuff"):
    mesh=load_file(model+".fbx",u.StaticMesh)
    for i,slot in enumerate(mesh.get_editor_property("static_materials")):
        key=str(slot.get_editor_property("material_slot_name"))
        mesh.set_material(i,finish(key,*slots[key]))
    save(mesh)
    u.log("STREET_MESH "+model+" "+str(mesh.get_bounding_box()))
for name in ("S_Cuff", "S_Glass", "S_Beep"):
    sound=load_file(name+".wav",u.SoundWave)
    save(sound)
    u.log("STREET_SOUND "+name)
u.log("STREET_READY")
