/*{
  "DESCRIPTION": "Raw raster that reads its cabled texture with IMG_NORM_PIXEL at the texture coordinates of what it draws, v = 0 at the bottom, with the clip position put through clipSpaceCorrMatrix as the raw raster documentation asks: the picture is upright on every backend.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "MODE": "RAW_RASTER_PIPELINE",
  "CATEGORIES": [
    "TEST"
  ],
  "VERTEX_INPUTS": [],
  "FRAGMENT_OUTPUTS": [
    {
      "TYPE": "vec4",
      "NAME": "isf_FragColor"
    }
  ],
  "INPUTS": [
    {
      "NAME": "src",
      "TYPE": "image",
      "VISIBILITY": "fragment"
    }
  ],
  "PIPELINE_STATE": {
    "DEPTH_TEST": false,
    "DEPTH_WRITE": false,
    "CULL_MODE": "none",
    "VERTEX_COUNT": 3,
    "TOPOLOGY": "triangles"
  },
  "VERTEX_OUTPUTS": [
    {
      "TYPE": "vec2",
      "NAME": "v_uv"
    }
  ],
  "FRAGMENT_INPUTS": [
    {
      "TYPE": "vec2",
      "NAME": "v_uv"
    }
  ]
}*/

void main()
{
  isf_FragColor = IMG_NORM_PIXEL(src, v_uv);
}
