/*{
  "DESCRIPTION": "Modifies the position of its geometry and forwards the rest; without an input it makes a fullscreen triangle.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "MODE": "COMPUTE_SHADER",
  "RESOURCES": [
    { "NAME": "geo", "TYPE": "geometry", "VERTEX_COUNT": 3,
      "ATTRIBUTES": [ { "NAME": "position", "SEMANTIC": "position", "TYPE": "vec4", "ACCESS": "read_write" } ] }
  ],
  "PASSES": [ { "LOCAL_SIZE": [64, 1, 1], "EXECUTION_MODEL": { "TYPE": "PER_VERTEX" } } ]
}*/
void main()
{
    uint i = gl_GlobalInvocationID.x;
    if(i >= uint(ISF_WRITE(geo, position).length())) return;
    ISF_WRITE(geo, position)[i] = vec4(i == 1u ? 3.0 : -1.0, i == 2u ? 3.0 : -1.0, 0.0, 1.0);
}
