/*{
  "DESCRIPTION": "A single-channel float image, as a depth estimator writes it: a horizontal ramp from 2 to 10 (metres), far outside [0, 1]. For the views of one float channel: they show it as a grey spanning its values, dark on the left, light on the right.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "MODE": "COMPUTE_SHADER",
  "CATEGORIES": ["TEST-IMAGE-FORMAT"],
  "RESOURCES": [
    { "NAME": "outputImage", "TYPE": "image", "ACCESS": "write_only", "FORMAT": "r32f", "WIDTH": "64", "HEIGHT": "32" }
  ],
  "PASSES": [
    { "LOCAL_SIZE": [16, 16, 1], "EXECUTION_MODEL": { "TYPE": "2D_IMAGE" } }
  ]
}*/

void main()
{
    ivec2 pos = ivec2(gl_GlobalInvocationID.xy);
    ivec2 size = imageSize(outputImage);
    if(pos.x >= size.x || pos.y >= size.y)
        return;

    float u = (float(pos.x) + 0.5) / float(size.x);
    IMG_STORE(outputImage, pos, vec4(2.0 + 8.0 * u, 0.0, 0.0, 1.0));
}
