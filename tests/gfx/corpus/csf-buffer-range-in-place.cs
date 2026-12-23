/*{
  "DESCRIPTION": "Works in place (PERSISTENT) on a colour attribute published as a sub-range of a larger allocation: three elements whose x are 1, 2, 3. R: length() of the read and of the write side is 3. G: the elements read are the published ones. B: so are those written through.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "MODE": "COMPUTE_SHADER",
  "RESOURCES": [
    { "NAME": "outputImage", "TYPE": "image", "ACCESS": "write_only", "FORMAT": "RGBA8", "WIDTH": "64", "HEIGHT": "64" },
    { "NAME": "geo", "TYPE": "geometry", "PERSISTENT": true,
      "ATTRIBUTES": [ { "NAME": "color", "SEMANTIC": "color", "TYPE": "vec4", "ACCESS": "read_write" } ] }
  ],
  "PASSES": [ { "LOCAL_SIZE": [8, 8, 1], "EXECUTION_MODEL": { "TYPE": "2D_IMAGE", "TARGET": "outputImage" } } ]
}*/
void main()
{
    ivec2 p = ivec2(gl_GlobalInvocationID.xy);
    if (p.x >= imageSize(outputImage).x || p.y >= imageSize(outputImage).y) return;
    bool len = ISF_READ(geo, color).length() == 3 && ISF_WRITE(geo, color).length() == 3;
    bool rd = ISF_READ(geo, color)[0].x == 1.0 && ISF_READ(geo, color)[2].x == 3.0;
    bool wr = ISF_WRITE(geo, color)[0].x == 1.0 && ISF_WRITE(geo, color)[2].x == 3.0;
    IMG_STORE(outputImage, p, vec4(len ? 1.0 : 0.0, rd ? 1.0 : 0.0, wr ? 1.0 : 0.0, 1.0));
}
