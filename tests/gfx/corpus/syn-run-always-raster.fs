/*{
  "DESCRIPTION": "RUN_ONCE test (always), RAW_RASTER_PIPELINE drawing into its own 16x16 target: writes the frame index in red and the control `level` in green. Without RUN_ONCE: the red moves in every frame.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "CATEGORIES": ["TEST"],
  "VERTEX_INPUTS": [],
  "VERTEX_OUTPUTS": [],
  "FRAGMENT_INPUTS": [],
  "FRAGMENT_OUTPUTS": [
    { "TYPE": "vec4", "NAME": "isf_FragColor" }
  ],
  "OUTPUTS": [
    { "NAME": "color", "TYPE": "color", "FORMAT": "rgba8", "WIDTH": 16, "HEIGHT": 16 }
  ],
  "PIPELINE_STATE": {
    "DEPTH_TEST": false,
    "DEPTH_WRITE": false,
    "CULL_MODE": "none",
    "VERTEX_COUNT": 3,
    "TOPOLOGY": "triangles"
  },
  "INPUTS": [
    { "NAME": "level", "TYPE": "float", "DEFAULT": 0.25, "MIN": 0.0, "MAX": 1.0 }
  ]
}*/

void main()
{
    isf_FragColor = vec4(float(FRAMEINDEX % 200) / 255.0, level, 0.0, 1.0);
}
