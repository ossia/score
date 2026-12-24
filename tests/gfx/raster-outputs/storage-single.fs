/*{
  "DESCRIPTION": "Green into its consumer's target, with a storage buffer INPUT the shader writes: the outlet of the picture is not the first one.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "VERTEX_INPUTS": [],
  "VERTEX_OUTPUTS": [],
  "FRAGMENT_INPUTS": [],
  "FRAGMENT_OUTPUTS": [ { "TYPE": "vec4", "NAME": "isf_FragColor" } ],
  "INPUTS": [ { "NAME": "written", "TYPE": "storage", "ACCESS": "read_write", "VISIBILITY": "fragment", "LAYOUT": [ { "NAME": "value", "TYPE": "float" } ] } ],
  "PIPELINE_STATE": { "VERTEX_COUNT": 3, "TOPOLOGY": "triangles", "CULL_MODE": "none", "BLEND": false, "DEPTH_TEST": false, "DEPTH_WRITE": false, "DEPTH_COMPARE": "always" }
}*/
void main()
{
    written.value = 1.0;
    isf_FragColor = vec4(0.0, 1.0, 0.0, 1.0);
}
