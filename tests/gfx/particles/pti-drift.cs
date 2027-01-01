/*{
  "DESCRIPTION": "One particle that moves right by 1/16 in every frame it runs: a simulation whose state is its own position buffer (zero at start). Alone it reads and writes the same buffer; with its geometry output wired back to its input it ping-pongs between two. For test_gfx_particles_through_instancer.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "MODE": "COMPUTE_SHADER",
  "CATEGORIES": ["TEST"],
  "RESOURCES": [
    {
      "NAME": "geo",
      "TYPE": "geometry",
      "VERTEX_COUNT": "1",
      "ATTRIBUTES": [
        { "NAME": "position", "SEMANTIC": "position", "TYPE": "vec4", "ACCESS": "read_write" }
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
    float x = ISF_READ(geo, position)[idx].x;
    ISF_WRITE(geo, position)[idx] = vec4(x + 0.0625, 0.0, 0.0, 1.0);
}
