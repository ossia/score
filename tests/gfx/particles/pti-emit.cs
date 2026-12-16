/*{
  "DESCRIPTION": "One particle at (cx, 0, 0), rewritten in every frame from the control: the stateless emitter of test_gfx_particles_through_instancer.",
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
      "VERTEX_COUNT": "1",
      "ATTRIBUTES": [
        { "NAME": "position", "SEMANTIC": "position", "TYPE": "vec4", "ACCESS": "write_only" }
      ]
    }
  ],
  "PASSES": [
    { "LOCAL_SIZE": [64, 1, 1], "EXECUTION_MODEL": { "TYPE": "PER_VERTEX" } }
  ]
}*/

void main()
{
    uint idx = gl_GlobalInvocationID.x;
    uint count = uint(ISF_WRITE(geo, position).length());
    if(idx >= count)
        return;
    ISF_WRITE(geo, position)[idx] = vec4(cx, 0.0, 0.0, 1.0);
}
