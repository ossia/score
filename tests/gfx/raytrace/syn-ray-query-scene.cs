/*{
  "DESCRIPTION": "Ray queries in a compute shader that reads what it hits: the rays of syn-ray-query.cs, and at each hit the base colour of the material, times the z of the interpolated normal, through the helpers of SCENE_GEOMETRY. Dark blue where nothing is hit. Blue is 1 at a hit when light can be picked from the mesh hit (SCENE_EMITTERS).",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "MODE": "COMPUTE_SHADER",
  "CATEGORIES": ["TEST"],
  "TYPES": [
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
  ],
  "RESOURCES": [
    { "NAME": "scene", "TYPE": "geometry", "ATTRIBUTES": [],
      "SCENE_GEOMETRY": true, "SCENE_EMITTERS": true,
      "AUXILIARY": [
        { "NAME": "scene_materials", "ACCESS": "read_only",
          "LAYOUT": [ { "NAME": "entries", "TYPE": "Material[]" } ] }
      ] },
    { "NAME": "tex", "TYPE": "image", "ACCESS": "write_only", "FORMAT": "rgba8", "WIDTH": "64", "HEIGHT": "64" }
  ],
  "AUXILIARY": [ { "NAME": "scene_tlas", "TYPE": "acceleration_structure" } ],
  "PASSES": [
    { "LOCAL_SIZE": [8, 8, 1], "EXECUTION_MODEL": { "TYPE": "2D_IMAGE", "TARGET": "tex" } }
  ]
}*/

void main()
{
  ivec2 px = ivec2(gl_GlobalInvocationID.xy);
  ivec2 size = imageSize(tex);
  if(any(greaterThanEqual(px, size)))
    return;
  vec2 uv = (vec2(px) + 0.5) / vec2(size);
  vec3 origin = vec3(uv * 4.0 - 2.0, 5.0);

  rayQueryEXT q;
  rayQueryInitializeEXT(
      q, scene_tlas, gl_RayFlagsOpaqueEXT, 0xFF, origin, 0.0, vec3(0.0, 0.0, -1.0), 100.0);
  while(rayQueryProceedEXT(q)) { }

  vec4 c = vec4(0.0, 0.0, 0.5, 1.0);
  if(rayQueryGetIntersectionTypeEXT(q, true) != gl_RayQueryCommittedIntersectionNoneEXT)
  {
    c.rg = isf_rq_material(q).baseColor.rg * abs(isf_rq_normal(q).z);
    c.b = isf_rq_emitter_pdf(q) > 0.0 ? 1.0 : 0.0;
  }
  imageStore(tex, px, c);
}
