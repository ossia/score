const vec2 uvcorners[3] = vec2[3](vec2(-1.0, -1.0), vec2(3.0, -1.0), vec2(-1.0, 3.0));

void main()
{
  isf_vertShaderInit();
  vec2 p = uvcorners[gl_VertexIndex % 3];
  v_uv = p * 0.5 + 0.5;
  gl_Position = clipSpaceCorrMatrix * vec4(p, 0.0, 1.0);
  isf_vertShaderFinish();
}
