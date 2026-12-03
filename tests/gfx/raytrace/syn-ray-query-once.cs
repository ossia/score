/*{
  "DESCRIPTION": "syn-ray-query.cs with RUN_ONCE, which counts its frames: one orthographic ray per texel, cast along -z from z = 5 over the square [-2, 2]^2 of the world into `scene_tlas`, the acceleration structure the geometry cabled to `scene` carries (the Scene Preprocessor's). Red where it meets something. Green: the frame index, which stops moving when the passes stop. The picture is the same whichever way up it is read as long as the scene is symmetric about y = 0.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "MODE": "COMPUTE_SHADER",
  "RUN_ONCE": true,
  "CATEGORIES": ["TEST"],
  "RESOURCES": [
    { "NAME": "scene", "TYPE": "geometry", "ATTRIBUTES": [] },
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
  bool hit = rayQueryGetIntersectionTypeEXT(q, true)
             != gl_RayQueryCommittedIntersectionNoneEXT;
  imageStore(tex, px, vec4(hit ? 1.0 : 0.0, float(FRAMEINDEX % 200) / 255.0, 0.0, 1.0));
}
