"""Create street event materials in a dedicated editor session."""
import unreal as u

tools=u.AssetToolsHelpers.get_asset_tools()
assets=u.EditorAssetLibrary
ed=u.get_editor_subsystem(u.UnrealEditorSubsystem)
assert not ed.get_game_world()
out="/Game/Street"
assets.make_directory(out)


def save(obj):
    assert assets.save_loaded_asset(obj,False),obj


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


for name,color in (("Amber",(6.,1.4,.015)),("Rescue",(6.,.02,.005)),("Ice",(.03,.71,6.)),("White",(.88,.91,.97))):
    finish(name,color,.1,.38,name!="White")

if not assets.does_asset_exist(out+"/M_StreetDrop"):
    m=tools.create_asset("M_StreetDrop",out,u.Material,u.MaterialFactoryNew())
    m.set_editor_property("blend_mode",u.BlendMode.BLEND_TRANSLUCENT)
    m.set_editor_property("material_domain",u.MaterialDomain.MD_DEFERRED_DECAL)
    lib=u.MaterialEditingLibrary
    def node(cls,x,y=0):
        return lib.create_material_expression(m,cls,x,y)
    uv=node(u.MaterialExpressionTextureCoordinate,-1200)
    sub=node(u.MaterialExpressionSubtract,-1000)
    sub.set_editor_property("const_b",.5)
    length=node(u.MaterialExpressionLength,-800)
    fall=node(u.MaterialExpressionSubtract,-650)
    fall.set_editor_property("const_a",.49)
    scale=node(u.MaterialExpressionMultiply,-490)
    scale.set_editor_property("const_b",24.)
    clamp=node(u.MaterialExpressionSaturate,-340)
    fade=node(u.MaterialExpressionDecalLifetimeOpacity,-360,200)
    opacity=node(u.MaterialExpressionMultiply,-160)
    color=node(u.MaterialExpressionConstant3Vector,-250,-230)
    color.set_editor_property("constant",u.LinearColor(.082,.0015,.0025,1.))
    for a,b,pin in [(uv,sub,"A"),(sub,length,""),(length,fall,"B"),(fall,scale,"A"),(scale,clamp,""),(clamp,opacity,"A"),(fade,opacity,"B")]:
        assert lib.connect_material_expressions(a,"",b,pin),(a,b,pin)
    assert lib.connect_material_property(color,"",u.MaterialProperty.MP_BASE_COLOR)
    assert lib.connect_material_property(opacity,"",u.MaterialProperty.MP_OPACITY)
    lib.recompile_material(m)
    save(m)
u.log("CITY_EVENTS_READY")
