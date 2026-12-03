/*{
  "DESCRIPTION": "RUN_ONCE test (once): writes the frame index in red and the control `level` in green. With RUN_ONCE the red stops moving after the first frames and moves again when `level` changes.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "MODE": "COMPUTE_SHADER",
  "RUN_ONCE": true,
  "CATEGORIES": ["TEST"],
  "RESOURCES": [
    { "NAME": "level", "TYPE": "float", "DEFAULT": 0.25, "MIN": 0.0, "MAX": 1.0 },
    { "NAME": "tex", "TYPE": "image", "ACCESS": "write_only", "FORMAT": "rgba8", "WIDTH": "16", "HEIGHT": "16" }
  ],
  "PASSES": [
    { "LOCAL_SIZE": [8, 8, 1], "EXECUTION_MODEL": { "TYPE": "2D_IMAGE", "TARGET": "tex" } }
  ]
}*/

void main()
{
  ivec2 pos = ivec2(gl_GlobalInvocationID.xy);
  if(any(greaterThanEqual(pos, imageSize(tex))))
    return;
  imageStore(tex, pos, vec4(float(FRAMEINDEX % 200) / 255.0, level, 0.0, 1.0));
}
