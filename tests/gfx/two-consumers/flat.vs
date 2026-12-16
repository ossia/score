void main()
{
    isf_vertShaderInit();
    // x and y in [-2, 2] over the whole target.
    gl_Position = clipSpaceCorrMatrix * vec4(position.x * 0.5, position.y * 0.5, 0.5, 1.0);
    isf_vertShaderFinish();
}
