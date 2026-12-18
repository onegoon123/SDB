"""Generate the SDB weapon materials and impact systems in Unreal Editor."""
import unreal as u


OUTPUT = "/Game/Weapons/Shared/Effects"
IMPACTS = "/Game/VFX/NiagaraExamples/FX_Weapons/Impacts"
ASSETS = u.EditorAssetLibrary
MATERIALS = u.MaterialEditingLibrary
SURFACES = ("Concrete", "Metal", "Wood", "Glass")


def save(asset):
    if not ASSETS.save_loaded_asset(asset, False):
        raise RuntimeError(f"Could not save {asset.get_path_name()}")


def tracer_material():
    name = "M_SDBTracer"
    path = f"{OUTPUT}/{name}"
    if ASSETS.does_asset_exist(path):
        return u.load_asset(path)

    material = u.AssetToolsHelpers.get_asset_tools().create_asset(name, OUTPUT, u.Material, u.MaterialFactoryNew())
    material.set_editor_property("blend_mode", u.BlendMode.BLEND_ADDITIVE)
    material.set_editor_property("shading_model", u.MaterialShadingModel.MSM_UNLIT)
    color = MATERIALS.create_material_expression(material, u.MaterialExpressionConstant3Vector, -280, -80)
    color.set_editor_property("constant", u.LinearColor(6.0, 2.9, 0.95, 1.0))
    opacity = MATERIALS.create_material_expression(material, u.MaterialExpressionScalarParameter, -280, 90)
    opacity.set_editor_property("parameter_name", "Intensity")
    opacity.set_editor_property("default_value", 1.0)
    if not (MATERIALS.connect_material_property(color, "", u.MaterialProperty.MP_EMISSIVE_COLOR)
            and MATERIALS.connect_material_property(opacity, "", u.MaterialProperty.MP_OPACITY)):
        raise RuntimeError("Could not connect tracer material inputs")
    MATERIALS.recompile_material(material)
    save(material)
    return material


def impact_system(surface):
    path = f"{OUTPUT}/NS_SDBImpact_{surface}"
    if ASSETS.does_asset_exist(path):
        return u.load_asset(path)
    effect = ASSETS.duplicate_asset(f"{IMPACTS}/NS_Impact_{surface}", path)
    if not effect:
        raise RuntimeError(f"Could not load or duplicate {path}")
    save(effect)
    return effect


def bullet_hole_material():
    name = "M_SDBBulletHole"
    path = f"{OUTPUT}/{name}"
    if ASSETS.does_asset_exist(path):
        return u.load_asset(path)
    material = u.AssetToolsHelpers.get_asset_tools().create_asset(name, OUTPUT, u.Material, u.MaterialFactoryNew())
    if not material:
        raise RuntimeError(f"Could not create {path}")
    material.set_editor_property("blend_mode", u.BlendMode.BLEND_TRANSLUCENT)
    material.set_editor_property("material_domain", u.MaterialDomain.MD_DEFERRED_DECAL)
    textures = "/Game/VFX/NiagaraExamples/Textures/Decals"
    mask = MATERIALS.create_material_expression(material, u.MaterialExpressionTextureSample, -620, 40)
    mask.set_editor_property("texture", u.load_asset(f"{textures}/BulletHole"))
    normal = MATERIALS.create_material_expression(material, u.MaterialExpressionTextureSample, -280, 510)
    normal.set_editor_property("texture", u.load_asset(f"{textures}/BulletHole_Normals"))
    normal.set_editor_property("sampler_type", u.MaterialSamplerType.SAMPLERTYPE_NORMAL)
    color = MATERIALS.create_material_expression(material, u.MaterialExpressionVectorParameter, -280, -160)
    color.set_editor_property("parameter_name", "Crater Color")
    color.set_editor_property("default_value", u.LinearColor(.035, .026, .021, 1.0))
    roughness = MATERIALS.create_material_expression(material, u.MaterialExpressionConstant, -280, 355)
    roughness.set_editor_property("r", .94)
    fade = MATERIALS.create_material_expression(material, u.MaterialExpressionDecalLifetimeOpacity, -620, 350)
    opacity = MATERIALS.create_material_expression(material, u.MaterialExpressionMultiply, -280, 145)
    if not (MATERIALS.connect_material_expressions(mask, "A", opacity, "A")
            and MATERIALS.connect_material_expressions(fade, "", opacity, "B")
            and MATERIALS.connect_material_property(opacity, "", u.MaterialProperty.MP_OPACITY)
            and MATERIALS.connect_material_property(color, "", u.MaterialProperty.MP_BASE_COLOR)
            and MATERIALS.connect_material_property(normal, "RGB", u.MaterialProperty.MP_NORMAL)
            and MATERIALS.connect_material_property(roughness, "", u.MaterialProperty.MP_ROUGHNESS)):
        raise RuntimeError("Could not connect bullet hole material inputs")
    MATERIALS.recompile_material(material)
    save(material)
    return material


def bullet_hole_instance(material):
    name = "MI_SDBBulletHole"
    path = f"{OUTPUT}/{name}"
    instance = u.load_asset(path) if ASSETS.does_asset_exist(path) else u.AssetToolsHelpers.get_asset_tools().create_asset(
        name, OUTPUT, u.MaterialInstanceConstant, u.MaterialInstanceConstantFactoryNew())
    if not instance:
        raise RuntimeError(f"Could not create {path}")
    MATERIALS.set_material_instance_parent(instance, material)
    MATERIALS.set_material_instance_vector_parameter_value(instance, "Crater Color", u.LinearColor(.024, .019, .016, 1.0))
    save(instance)
    return instance


def check_assets():
    assets = {
        "/Game/VFX/NiagaraExamples/FX_Weapons/MuzzleFlashes/NS_MuzzleFlash": u.NiagaraSystem,
        f"{OUTPUT}/M_SDBBulletHole": u.Material,
        f"{OUTPUT}/MI_SDBBulletHole": u.MaterialInstanceConstant,
        "/Game/VFX/NiagaraExamples/Materials/MI_BulletHole_Glass": u.MaterialInstanceConstant,
        "/Game/VFX/Realistic_Starter_VFX_Pack_Vol2/Particles/Blood/P_Blood_Splat_Cone": u.ParticleSystem,
        f"{OUTPUT}/M_SDBTracer": u.Material,
        **{f"{OUTPUT}/NS_SDBImpact_{surface}": u.NiagaraSystem for surface in SURFACES},
    }
    for path, asset_class in assets.items():
        asset = u.load_asset(path)
        if not isinstance(asset, asset_class):
            raise RuntimeError(f"Invalid weapon effect asset: {path}")
    if u.load_asset(f"{OUTPUT}/MI_SDBBulletHole").get_editor_property("parent") != u.load_asset(f"{OUTPUT}/M_SDBBulletHole"):
        raise RuntimeError("The bullet-hole instance uses the wrong parent material")
    return list(assets)


if __name__ == "__main__":
    decal = bullet_hole_material()
    for effect in (tracer_material(), decal, bullet_hole_instance(decal), *(impact_system(s) for s in SURFACES)):
        u.log(f"SDB_WEAPON_EFFECT_SAVED {effect.get_path_name()}")
    check_assets()
