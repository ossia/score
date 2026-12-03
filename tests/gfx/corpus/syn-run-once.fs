/*{
  "DESCRIPTION": "RUN_ONCE test for a fragment shader (once): writes the frame index in red and the control `level` in green. With RUN_ONCE the red stops moving after the first frames and moves again when `level` changes.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "RUN_ONCE": true,
  "CATEGORIES": ["TEST"],
  "INPUTS": [
    { "NAME": "level", "TYPE": "float", "DEFAULT": 0.25, "MIN": 0.0, "MAX": 1.0 }
  ]
}*/

void main()
{
    gl_FragColor = vec4(float(FRAMEINDEX % 200) / 255.0, level, 0.0, 1.0);
}
