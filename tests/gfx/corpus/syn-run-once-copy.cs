/*{
  "DESCRIPTION": "RUN_ONCE test: a compute shader that copies its input image. The input is drawn again where it is by another RUN_ONCE shader.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "RUN_ONCE": true,
  "CATEGORIES": ["TEST"],
  "MODE": "COMPUTE_SHADER",
  "RESOURCES": [
    { "NAME": "source", "TYPE": "texture" },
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
  imageStore(tex, pos, textureLod(source, vec2(0.5), 0.0));
}
