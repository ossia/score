/*{
  "DESCRIPTION": "Moves every particle of the geometry it receives right by 1/4, in place: a modifier that writes a buffer it does not own. For test_gfx_particles_through_instancer.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "MODE": "COMPUTE_SHADER",
  "CATEGORIES": ["TEST"],
  "RESOURCES": [
    {
      "NAME": "geo",
      "TYPE": "geometry",
      "ATTRIBUTES": [
        { "NAME": "position", "SEMANTIC": "position", "TYPE": "vec4", "ACCESS": "read_write" }
      ]
    }
  ],
  "PASSES": [
    { "LOCAL_SIZE": [64, 1, 1], "EXECUTION_MODEL": { "TYPE": "1D_BUFFER" } }
  ]
}*/

void main()
{
    uint idx = gl_GlobalInvocationID.x;
    uint count = uint(geo_position_in.length());
    if(idx >= count)
        return;
    vec4 p = geo_position_in[idx];
    geo_position_out[idx] = vec4(p.x + 0.25, p.y, p.z, 1.0);
}
