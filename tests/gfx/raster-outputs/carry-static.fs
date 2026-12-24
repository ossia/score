/*{
  "DESCRIPTION": "Its input, unchanged, sampled from the texture of its source.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "INPUTS": [ { "NAME": "picture", "TYPE": "image", "STATIC": true } ]
}*/
void main() { gl_FragColor = vec4(texture(picture, vec2(0.5)).rgb, 1.0); }
