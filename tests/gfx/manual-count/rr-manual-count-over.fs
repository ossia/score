/*{
  "DESCRIPTION": "MANUAL procedural raw raster whose COUNT, 100000, is more than a frame runs. Every invocation would paint the target green: it is left clear. Used by GfxRawRasterAuxCount.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "CATEGORIES": ["TEST-RAW-RASTER"],
  "VERTEX_INPUTS": [],
  "VERTEX_OUTPUTS": [],
  "FRAGMENT_INPUTS": [],
  "FRAGMENT_OUTPUTS": [
    { "TYPE": "vec4", "NAME": "counted" }
  ],
  "INPUTS": [],
  "EXECUTION_MODEL": { "TYPE": "MANUAL", "COUNT": 100000 },
  "PIPELINE_STATE": {
    "DEPTH_TEST": false,
    "DEPTH_WRITE": false,
    "CULL_MODE": "none",
    "VERTEX_COUNT": 3,
    "TOPOLOGY": "triangles"
  }
}*/

void main()
{
    counted = vec4(0.0, 1.0, 0.0, 1.0);
}
