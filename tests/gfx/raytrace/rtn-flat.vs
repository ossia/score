void main()
{
    isf_vertShaderInit();
    // The view of rtn-basic.rt, [-2, 2]^2, mirrored in x (and in y, which
    // the miss stage's lookup of this picture mirrors back): what this draws
    // of a mesh lands where the rays traced at the same mesh miss.
    gl_Position = clipSpaceCorrMatrix * vec4(-position.x * 0.5, -position.y * 0.5, 0.5, 1.0);
    isf_vertShaderFinish();
}
