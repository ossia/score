/*{
  "DESCRIPTION": "A depth output whose values sit in a sliver below 1, as a perspective depth buffer's do: a horizontal ramp from 0.95 to 1. For the views of depth: they show it as a grey spanning its values, dark on the left, light on the right.",
  "ISFVSN": "2.0",
  "INPUTS": [],
  "OUTPUTS": [
    {
      "NAME": "color",
      "TYPE": "color"
    },
    {
      "NAME": "depth",
      "TYPE": "depth",
      "FORMAT": "d32f"
    }
  ],
  "PIPELINE_STATE": {
    "DEPTH_TEST": true,
    "DEPTH_WRITE": true,
    "DEPTH_COMPARE": "always"
  }
}*/
void main()
{
  gl_FragDepth = 0.95 + 0.05 * isf_FragNormCoord.x;
  color = vec4(isf_FragNormCoord.x, 0., 0., 1.);
}
