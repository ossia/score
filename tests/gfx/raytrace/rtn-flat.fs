/*{
  "DESCRIPTION": "Raw raster drawing its geometry green over the view of rtn-basic.rt mirrored in x: a rasterizer reading the geometry a ray tracing node traces.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "VERTEX_INPUTS": [ { "TYPE": "vec4", "NAME": "position" } ],
  "VERTEX_OUTPUTS": [],
  "FRAGMENT_INPUTS": [],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "isf_FragColor" } ],
  "INPUTS": [],
  "PIPELINE_STATE": { "DEPTH_TEST": false, "DEPTH_WRITE": false, "CULL_MODE": "none" }
}*/
void main()
{
    isf_FragColor = vec4(0.0, 1.0, 0.0, 1.0);
}
