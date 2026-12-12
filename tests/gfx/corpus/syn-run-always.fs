/*{
  "DESCRIPTION": "RUN_ONCE test for a fragment shader (always): syn-run-once.fs without the key. Its red moves in every frame.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "CATEGORIES": ["TEST"],
  "INPUTS": [
    { "NAME": "level", "TYPE": "float", "DEFAULT": 0.25, "MIN": 0.0, "MAX": 1.0 }
  ]
}*/

void main()
{
    gl_FragColor = vec4(float(FRAMEINDEX % 200) / 255.0, level, 0.0, 1.0);
}
