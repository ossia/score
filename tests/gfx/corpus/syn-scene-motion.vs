void main()
{
    isf_vertShaderInit();

    PerDraw pd = per_draws.data[draw_id];
    mat3 instLinear = pd.normal[3].x > 0.5
        ? mat3(inst_matrix0.xyz, inst_matrix1.xyz, inst_matrix2.xyz)
        : mat3(1.0);
    vec4 world = pd.model * vec4(instLinear * position + inst_translation, 1.0);
    gl_Position = clipSpaceCorrMatrix * world;

    v_motion = vec4(0.5, 0.5, 0.0, 1.0);
    if(pd.transform_slot != 0xFFFFFFFFu)
    {
        mat4 now = world_transforms.data[pd.transform_slot];
        mat4 before = world_transforms_prev.data[pd.transform_slot];
        if(before[3][3] != 0.0)
        {
            vec4 was = now == before ? world : before * (inverse(now) * world);
            v_motion = vec4(0.5 + was.xy - world.xy, 1.0, 1.0);
        }
    }

    isf_vertShaderFinish();
}
