/*{
  "DESCRIPTION": "A fullscreen triangle whose colour is a control: solid green at 0, solid blue at 1. Two of these are the same geometry with other buffers.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "MODE": "COMPUTE_SHADER",
  "RESOURCES": [
    { "NAME": "blue", "TYPE": "float", "DEFAULT": 0.0, "MIN": 0.0, "MAX": 1.0 },
    { "NAME": "geo", "TYPE": "geometry", "VERTEX_COUNT": 3,
      "ATTRIBUTES": [
        { "NAME": "position", "SEMANTIC": "position", "TYPE": "vec4", "ACCESS": "write_only" },
        { "NAME": "color", "SEMANTIC": "color", "TYPE": "vec4", "ACCESS": "write_only" }
      ] }
  ],
  "PASSES": [ { "LOCAL_SIZE": [64, 1, 1], "EXECUTION_MODEL": { "TYPE": "PER_VERTEX" } } ]
}*/
void main()
{
    uint i = gl_GlobalInvocationID.x;
    if(i >= uint(geo_position_out.length())) return;
    geo_position_out[i] = vec4(i == 1u ? 3.0 : -1.0, i == 2u ? 3.0 : -1.0, 0.0, 1.0);
    geo_color_out[i] = vec4(0.0, 1.0 - blue, blue, 1.0);
}
