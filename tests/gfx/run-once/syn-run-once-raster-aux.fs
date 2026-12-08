/*{
  "DESCRIPTION": "RUN_ONCE test, RAW_RASTER_PIPELINE drawing into its own 16x16 target: writes the frame index in red and, in green, the first element of the auxiliary buffer `tint` its geometry publishes (syn-run-once-aux-producer.cs). The green must follow the buffer when its producer writes it in place.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "RUN_ONCE": true,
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
  "AUXILIARY": [
    { "NAME": "tint", "ACCESS": "read_only", "LAYOUT": [ { "NAME": "data", "TYPE": "vec4[]" } ] }
  ],
  "PIPELINE_STATE": {
    "DEPTH_TEST": false,
    "DEPTH_WRITE": false,
    "CULL_MODE": "none",
    "VERTEX_COUNT": 3,
    "TOPOLOGY": "triangles"
  },
  "INPUTS": []
}*/

void main()
{
    isf_FragColor = vec4(float(FRAMEINDEX % 200) / 255.0, tint.data[0].x, 0.0, 1.0);
}
