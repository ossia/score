/*{
  "DESCRIPTION": "Its two inputs next to one another.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "INPUTS": [ { "NAME": "left", "TYPE": "image" }, { "NAME": "right", "TYPE": "image" } ]
}*/
void main() { gl_FragColor = vec4(isf_FragNormCoord.x < 0.5 ? texture(left, vec2(0.5)).rgb : texture(right, vec2(0.5)).rgb, 1.0); }
