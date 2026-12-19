/*{
  "DESCRIPTION": "Geometry owner carrying a 16^3 r32ui storage image as a read_write AUXILIARY. Pass 0 is a 3D_IMAGE dispatch whose TARGET is that auxiliary and writes 1 into every cell; pass 1 counts the written cells and reads the far corner into geo_result. A 3D_IMAGE pass must be sized from the auxiliary it names: sized from nothing it ran one 4x4x4 workgroup, so 64 cells were written and the corner stayed 0. Used by GfxCsfAuxImageDispatch.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "MODE": "COMPUTE_SHADER",
  "CATEGORIES": ["TEST-AUXILIARY"],
  "RESOURCES": [
    {
      "NAME": "geo",
      "TYPE": "geometry",
      "VERTEX_COUNT": "3",
      "ATTRIBUTES": [
        { "NAME": "position", "SEMANTIC": "position", "TYPE": "vec4", "ACCESS": "write_only" }
      ],
      "AUXILIARY": [
        {
          "NAME": "grid",
          "TYPE": "storage_3d",
          "ACCESS": "read_write",
          "FORMAT": "r32ui",
          "DIMENSIONS": 3,
          "WIDTH": "16",
          "HEIGHT": "16",
          "DEPTH": "16"
        },
        {
          "NAME": "result",
          "ACCESS": "read_write",
          "LAYOUT": [
            { "NAME": "written", "TYPE": "uint" },
            { "NAME": "corner", "TYPE": "uint" },
            { "NAME": "pad", "TYPE": "uint[2]" }
          ]
        }
      ]
    }
  ],
  "PASSES": [
    { "LABEL": "Fill", "LOCAL_SIZE": [4, 4, 4],
      "EXECUTION_MODEL": { "TYPE": "3D_IMAGE", "TARGET": "grid" } },
    { "LABEL": "Count", "LOCAL_SIZE": [1, 1, 1],
      "EXECUTION_MODEL": { "TYPE": "MANUAL", "WORKGROUPS": [1, 1, 1] } }
  ]
}*/

void main()
{
    if(PASSINDEX == 0)
    {
        ivec3 cell = ivec3(gl_GlobalInvocationID.xyz);
        if(any(greaterThanEqual(cell, ivec3(16))))
            return;
        imageStore(ISF_IMG(geo, grid), cell, uvec4(1u));
    }
    else
    {
        uint written = 0u;
        for(int z = 0; z < 16; ++z)
            for(int y = 0; y < 16; ++y)
                for(int x = 0; x < 16; ++x)
                    written += imageLoad(ISF_IMG(geo, grid), ivec3(x, y, z)).r;
        geo_result.written = written;
        geo_result.corner = imageLoad(ISF_IMG(geo, grid), ivec3(15)).r;
        ISF_WRITE(geo, position)[0] = vec4(-1.0, -1.0, 0.0, 1.0);
        ISF_WRITE(geo, position)[1] = vec4(3.0, -1.0, 0.0, 1.0);
        ISF_WRITE(geo, position)[2] = vec4(-1.0, 3.0, 0.0, 1.0);
    }
}
