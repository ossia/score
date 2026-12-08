/*{
  "DESCRIPTION": "RUN_ONCE test: a fragment shader that copies its input image. The input is drawn again where it is by another RUN_ONCE shader.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "RUN_ONCE": true,
  "CATEGORIES": ["TEST"],
  "INPUTS": [ { "NAME": "source", "TYPE": "image" } ]
}*/

void main()
{
    gl_FragColor = IMG_NORM_PIXEL(source, vec2(0.5));
}
