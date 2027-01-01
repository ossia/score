/*{
  "DESCRIPTION": "Makes its own fullscreen triangle and publishes the colour buffer of geoIn with it, as it is, through COPY_FROM.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "MODE": "COMPUTE_SHADER",
  "RESOURCES": [
    { "NAME": "geoOut", "TYPE": "geometry", "VERTEX_COUNT": 3,
      "ATTRIBUTES": [
        { "NAME": "position", "SEMANTIC": "position", "TYPE": "vec4", "ACCESS": "write_only" },
        { "NAME": "color", "SEMANTIC": "color", "TYPE": "vec4", "ACCESS": "none",
          "COPY_FROM": { "GEOMETRY": "geoIn", "ATTRIBUTE": "color" } }
      ] },
    { "NAME": "geoIn", "TYPE": "geometry",
      "ATTRIBUTES": [ { "NAME": "in_position", "SEMANTIC": "position", "TYPE": "vec4", "ACCESS": "read_only" } ] }
  ],
  "PASSES": [ { "LOCAL_SIZE": [64, 1, 1], "EXECUTION_MODEL": { "TYPE": "PER_VERTEX" } } ]
}*/
void main()
{
    uint i = gl_GlobalInvocationID.x;
    if(i >= uint(ISF_WRITE(geoOut, position).length())) return;
    ISF_WRITE(geoOut, position)[i] = vec4(i == 1u ? 3.0 : -1.0, i == 2u ? 3.0 : -1.0, 0.0, 1.0);
}
