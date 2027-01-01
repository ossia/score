/*{
  "DESCRIPTION": "A storage image INPUT the shader writes, which has an outlet of its own, before three OUTPUTS: red, the depth 0.25, green.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "VERTEX_INPUTS": [],
  "VERTEX_OUTPUTS": [],
  "FRAGMENT_INPUTS": [],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "first" }, { "TYPE": "vec4", "NAME": "second" } ],
  "OUTPUTS": [
    { "NAME": "first", "TYPE": "color", "FORMAT": "rgba8", "WIDTH": 16, "HEIGHT": 16 },
    { "NAME": "depth", "TYPE": "depth", "FORMAT": "d32f", "WIDTH": 16, "HEIGHT": 16 },
    { "NAME": "second", "TYPE": "color", "FORMAT": "rgba8", "WIDTH": 16, "HEIGHT": 16 }
  ],
  "INPUTS": [ { "NAME": "written", "TYPE": "image", "ACCESS": "write_only", "FORMAT": "rgba8", "WIDTH": 16, "HEIGHT": 16 } ],
  "PIPELINE_STATE": { "VERTEX_COUNT": 3, "TOPOLOGY": "triangles", "CULL_MODE": "none", "BLEND": false, "DEPTH_TEST": true, "DEPTH_WRITE": true, "DEPTH_COMPARE": "always" }
}*/
void main()
{
    imageStore(written, ivec2(0), vec4(0.0, 0.0, 1.0, 1.0));
    first = vec4(1.0, 0.0, 0.0, 1.0);
    second = vec4(0.0, 1.0, 0.0, 1.0);
}
