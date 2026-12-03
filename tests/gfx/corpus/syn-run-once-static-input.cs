/*{
  "DESCRIPTION": "RUN_ONCE test (once, with a STATIC image input): as syn-run-once.cs, and it reads `lut`, an input that takes its source's texture as it is. The render list points such an input at that texture in every frame; the passes must still run once.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "MODE": "COMPUTE_SHADER",
  "RUN_ONCE": true,
  "CATEGORIES": ["TEST"],
  "RESOURCES": [
    { "NAME": "level", "TYPE": "float", "DEFAULT": 0.25, "MIN": 0.0, "MAX": 1.0 },
    { "NAME": "lut", "TYPE": "texture", "STATIC": true },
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
  // `lut` is read so that it is bound; its value is not part of the picture.
  float unused = texelFetch(lut, ivec2(0), 0).a * 0.0;
  imageStore(tex, pos, vec4(float(FRAMEINDEX % 200) / 255.0, level + unused, 0.0, 1.0));
}
