/*{
  "DESCRIPTION": "A grid of large points that never writes v_color.",
  "CREDIT": "test",
  "ISFVSN": "2",
  "MODE": "VERTEX_SHADER_ART",
  "POINT_COUNT": 64,
  "PRIMITIVE_MODE": "POINTS",
  "BACKGROUND_COLOR": [0, 0, 0, 1],
  "INPUTS": []
}*/
void main()
{
  gl_Position = vec4(
      (vec2(mod(vertexId, 8.0), floor(vertexId / 8.0)) + 0.5) / 4.0 - 1.0, 0.0, 1.0);
  gl_PointSize = 6.0;
}
