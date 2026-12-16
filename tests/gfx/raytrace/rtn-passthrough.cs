/*{
  "DESCRIPTION": "A compute shader a geometry goes through: it declares none of its attributes, so the positions and the indices of the upstream mesh are published as they are, in the upstream's own buffers.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "MODE": "COMPUTE_SHADER",
  "RESOURCES": [
    { "NAME": "outputImage", "TYPE": "image", "ACCESS": "write_only", "WIDTH": "8", "HEIGHT": "8" },
    { "NAME": "geo", "TYPE": "geometry", "ATTRIBUTES": [] }
  ],
  "PASSES": [ { "LOCAL_SIZE": [8, 8, 1], "EXECUTION_MODEL": { "TYPE": "2D_IMAGE", "TARGET": "outputImage" } } ]
}*/
void main()
{
    ivec2 p = ivec2(gl_GlobalInvocationID.xy);
    if (p.x >= imageSize(outputImage).x || p.y >= imageSize(outputImage).y) return;
    IMG_STORE(outputImage, p, vec4(0, 1, 0, 1));
}
