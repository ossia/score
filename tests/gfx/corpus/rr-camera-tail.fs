/*{
  "DESCRIPTION": "Green when the first entry of the injected camera block holds a camera, red added when any of the others, camera.data[1] to camera.data[15], has a bit set. Used by GfxRawRasterCameraInlet with one camera in the scene.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "CATEGORIES": ["TEST"],
  "VERTEX_INPUTS": [],
  "VERTEX_OUTPUTS": [],
  "FRAGMENT_INPUTS": [],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "isf_FragColor" } ],
  "INPUTS": [
    { "NAME": "gain", "TYPE": "float", "DEFAULT": 1.0, "MIN": 0.0, "MAX": 1.0 }
  ],
  "PIPELINE_STATE": {
    "DEPTH_TEST": false,
    "DEPTH_WRITE": false,
    "CULL_MODE": "none",
    "VERTEX_COUNT": 3,
    "TOPOLOGY": "triangles"
  }
}*/
uint bits(vec4 v)
{
    uvec4 b = floatBitsToUint(v);
    return b.x | b.y | b.z | b.w;
}
uint bits(int i)
{
    uint b = bits(camera.data[i].cameraPosition_) | bits(camera.data[i].cameraRenderSize_)
           | bits(camera.data[i].cameraParams_);
    for(int c = 0; c < 4; c++)
        b |= bits(camera.data[i].view_[c]) | bits(camera.data[i].projection_[c])
           | bits(camera.data[i].viewProjection_[c]);
    return b;
}
void main()
{
    uint others = 0u;
    for(int i = 1; i < 16; i++)
        others |= bits(i);
    isf_FragColor = vec4(others != 0u ? gain : 0.0, bits(0) != 0u ? gain : 0.0, 0.0, 1.0);
}
