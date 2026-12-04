void main()
{
    isf_vertShaderInit();

    mat4 model = per_draws.data[draw_id].model;
    gl_Position = clipSpaceCorrMatrix
                * VIEWPROJECTION_MATRIX
                * model
                * vec4(position, 1.0);
    // The preprocessor's normal matrix: the inverse transpose of the model's
    // linear part.
    v_normal = mat3(per_draws.data[draw_id].normal) * normal;
    v_uv = texcoord_0;
    v_draw = float(draw_id);

    isf_vertShaderFinish();
}
