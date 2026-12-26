/*{
  "DESCRIPTION": "Draws the flattened scene with, per `what`: the material's base colour (factor times texture, from the shared material texture arrays), the world-space normal as a colour, or the texture coordinates. The reference test_gfx_raytrace_scene_shading compares a ray traced picture of the same scene with.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "CATEGORIES": ["TEST-SYNTHETIC", "TEST-SCENE"],
  "VERTEX_INPUTS": [
    { "TYPE": "vec3", "NAME": "position" },
    { "TYPE": "vec3", "NAME": "normal" },
    { "TYPE": "vec2", "NAME": "texcoord_0" },
    { "TYPE": "uint", "NAME": "draw_id", "SEMANTIC": "instance_draw_id", "REQUIRED": true }
  ],
  "VERTEX_OUTPUTS": [
    { "TYPE": "vec3", "NAME": "v_normal" },
    { "TYPE": "vec2", "NAME": "v_uv" },
    { "TYPE": "float", "NAME": "v_draw" }
  ],
  "FRAGMENT_INPUTS": [
    { "TYPE": "vec3", "NAME": "v_normal" },
    { "TYPE": "vec2", "NAME": "v_uv" },
    { "TYPE": "float", "NAME": "v_draw" }
  ],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "isf_FragColor" } ],
  "PIPELINE_STATE": { "CULL_MODE": "none" },
  "INPUTS": [
    { "NAME": "what", "TYPE": "long", "DEFAULT": 0, "VALUES": [0, 1, 2],
      "LABELS": ["base colour", "normal", "texture coordinates"] }
  ],
  "AUXILIARY": [
    { "NAME": "per_draws", "ACCESS": "read_only",
      "LAYOUT": [ { "NAME": "data", "TYPE": "PerDraw[]" } ] },
    { "NAME": "scene_materials", "ACCESS": "read_only",
      "LAYOUT": [ { "NAME": "entries", "TYPE": "Material[]" } ] },
    { "NAME": "materialArray3", "TYPE": "image", "IS_ARRAY": true, "WRAP": "repeat" },
    { "NAME": "materialArray2", "TYPE": "image", "IS_ARRAY": true, "WRAP": "repeat" },
    { "NAME": "materialArray1", "TYPE": "image", "IS_ARRAY": true, "WRAP": "repeat" },
    { "NAME": "materialArray0", "TYPE": "image", "IS_ARRAY": true, "WRAP": "repeat" }
  ],
  "TYPES": [
    { "NAME": "PerDraw", "LAYOUT": [
        { "NAME": "model",           "TYPE": "mat4" },
        { "NAME": "normal",          "TYPE": "mat4" },
        { "NAME": "material_index",  "TYPE": "uint" },
        { "NAME": "tag_hash",        "TYPE": "uint" },
        { "NAME": "transform_slot",  "TYPE": "uint" },
        { "NAME": "skeleton_offset", "TYPE": "uint" }
    ] },
    { "NAME": "Material", "LAYOUT": [
        { "NAME": "baseColor",                       "TYPE": "vec4" },
        { "NAME": "metallicRoughnessOcclusionUnlit", "TYPE": "vec4" },
        { "NAME": "emissive_strength",               "TYPE": "vec4" },
        { "NAME": "textureRefs",                     "TYPE": "uvec4" },
        { "NAME": "feature_mask",                    "TYPE": "uint" },
        { "NAME": "hit_group_id",                    "TYPE": "uint" },
        { "NAME": "occlusion_textureRef",            "TYPE": "uint" },
        { "NAME": "alpha_cutoff",                    "TYPE": "float" }
    ] }
  ]
}*/

// A material texture ref: 0xFFFFFFFF none; else source in the top two bits
// (1: a layer of one of the shared texture arrays), then 7 bits of array and
// 23 of layer. The first four arrays are declared, last one first: declared
// from 0 upwards they would be a run, which becomes an array of textures, and
// not every shading language this corpus is baked for has those. A ref into
// a fifth array shows magenta.
vec4 materialTexture(uint ref, vec2 uv)
{
    if(ref == 0xFFFFFFFFu || (ref >> 30u) != 1u)
        return vec4(1.0);
    vec3 at = vec3(uv, float(ref & 0x007FFFFFu));
    switch((ref >> 23u) & 0x7Fu)
    {
        case 0u: return texture(materialArray0, at);
        case 1u: return texture(materialArray1, at);
        case 2u: return texture(materialArray2, at);
        case 3u: return texture(materialArray3, at);
    }
    return vec4(1.0, 0.0, 1.0, 1.0);
}

void main()
{
    if(what == 0)
    {
        // The draw index is the same at the three vertices of a triangle.
        Material m = scene_materials.entries[per_draws.data[uint(v_draw + 0.5)].material_index];
        isf_FragColor = vec4((m.baseColor * materialTexture(m.textureRefs.x, v_uv)).rgb, 1.0);
    }
    else if(what == 1)
    {
        isf_FragColor = vec4(normalize(v_normal) * 0.5 + 0.5, 1.0);
    }
    else
    {
        isf_FragColor = vec4(fract(v_uv), 0.0, 1.0);
    }
}
