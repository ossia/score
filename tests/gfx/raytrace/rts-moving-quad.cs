/*{
  "DESCRIPTION": "A square of half side 0.4 in the plane z = 0, centred on (cx, 0), written every frame as six vec4 positions (two triangles, counter clockwise seen from +z). Used by GfxSceneRtStatic as a mesh that is animated on the GPU.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "MODE": "COMPUTE_SHADER",
  "CATEGORIES": ["TEST"],
  "INPUTS": [
    { "NAME": "cx", "TYPE": "float", "DEFAULT": 0.0, "MIN": -2.0, "MAX": 2.0 }
  ],
  "RESOURCES": [
    {
      "NAME": "geo",
      "TYPE": "geometry",
      "VERTEX_COUNT": "6",
      "ATTRIBUTES": [
        { "NAME": "position", "SEMANTIC": "position", "TYPE": "vec4", "ACCESS": "write_only" }
      ]
    }
  ],
  "PASSES": [
    { "LOCAL_SIZE": [6, 1, 1], "EXECUTION_MODEL": { "TYPE": "PER_VERTEX" } }
  ]
}*/

void main()
{
    uint idx = gl_GlobalInvocationID.x;
    if(idx >= 6u)
        return;
    const vec2 corner[6] = vec2[6](
        vec2(-0.4, -0.4), vec2(0.4, -0.4), vec2(0.4, 0.4),
        vec2(-0.4, -0.4), vec2(0.4, 0.4), vec2(-0.4, 0.4));
    geo_position_out[idx] = vec4(corner[idx].x + cx, corner[idx].y, 0.0, 1.0);
}
