/*{
  "DESCRIPTION": "Its input, unchanged.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "INPUTS": [ { "NAME": "picture", "TYPE": "image" } ]
}*/
void main() { gl_FragColor = vec4(texture(picture, vec2(0.5)).rgb, 1.0); }
