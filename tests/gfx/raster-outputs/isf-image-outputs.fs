/*{
  "DESCRIPTION": "A fragment shader with a storage image INPUT it writes, which has an outlet of its own, before three OUTPUTS: red, the depth 0.25, green.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "INPUTS": [ { "NAME": "written", "TYPE": "image", "ACCESS": "write_only", "FORMAT": "rgba8", "WIDTH": 16, "HEIGHT": 16 } ],
  "OUTPUTS": [ { "NAME": "first", "TYPE": "color" }, { "NAME": "depth", "TYPE": "depth", "FORMAT": "d32f" }, { "NAME": "second", "TYPE": "color" } ],
  "PIPELINE_STATE": { "DEPTH_TEST": true, "DEPTH_WRITE": true, "DEPTH_COMPARE": "always" }
}*/
void main()
{
    imageStore(written, ivec2(0), vec4(0.0, 0.0, 1.0, 1.0));
    first = vec4(1.0, 0.0, 0.0, 1.0);
    second = vec4(0.0, 1.0, 0.0, 1.0);
    gl_FragDepth = 0.25;
}
