/*{
  "DESCRIPTION": "RUN_ONCE test: a raster pipeline that copies its input image. The input is drawn again where it is by another RUN_ONCE shader.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "RUN_ONCE": true,
  "CATEGORIES": ["TEST"],
  "MODE": "RAW_RASTER_PIPELINE",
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
    { "NAME": "source", "TYPE": "image", "VISIBILITY": "fragment" }
  ]
}*/

void main()
{
    isf_FragColor = texture(source, vec2(0.5));
}
