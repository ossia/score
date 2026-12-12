/*{
  "DESCRIPTION": "What the first input drew in red, what the second drew in blue: the pictures of two rasterizers of one geometry, told apart.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "INPUTS": [
    { "NAME": "first", "TYPE": "image" },
    { "NAME": "second", "TYPE": "image" }
  ]
}*/

void main(void)
{
    vec2 uv = isf_FragNormCoord;
    gl_FragColor = vec4(texture(first, uv).g, 0.0, texture(second, uv).g, 1.0);
}
