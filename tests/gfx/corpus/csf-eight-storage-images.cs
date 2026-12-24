/*{
  "DESCRIPTION": "Eight storage images, as many as NVIDIA's OpenGL has units, next to a Params block, a storage buffer and a sampled texture. Red: every image gives back what the first pass wrote. Green: the texture. Blue: gain, through the buffer.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "MODE": "COMPUTE_SHADER",
  "CATEGORIES": ["TEST"],
  "RESOURCES": [
    { "NAME": "gain", "TYPE": "float", "DEFAULT": 0.5, "MIN": 0.0, "MAX": 1.0 },
    { "NAME": "outputImage", "TYPE": "image", "ACCESS": "write_only", "FORMAT": "rgba8", "WIDTH": "16", "HEIGHT": "16" },
    { "NAME": "kept", "TYPE": "storage", "ACCESS": "read_write", "LAYOUT": [ { "NAME": "value", "TYPE": "float" } ] },
    { "NAME": "picture", "TYPE": "texture" },
    { "NAME": "s0", "TYPE": "image", "ACCESS": "read_write", "FORMAT": "rgba8", "WIDTH": "16", "HEIGHT": "16" },
    { "NAME": "s1", "TYPE": "image", "ACCESS": "read_write", "FORMAT": "rgba8", "WIDTH": "16", "HEIGHT": "16" },
    { "NAME": "s2", "TYPE": "image", "ACCESS": "read_write", "FORMAT": "rgba8", "WIDTH": "16", "HEIGHT": "16" },
    { "NAME": "s3", "TYPE": "image", "ACCESS": "read_write", "FORMAT": "rgba8", "WIDTH": "16", "HEIGHT": "16" },
    { "NAME": "s4", "TYPE": "image", "ACCESS": "read_write", "FORMAT": "rgba8", "WIDTH": "16", "HEIGHT": "16" },
    { "NAME": "s5", "TYPE": "image", "ACCESS": "read_write", "FORMAT": "rgba8", "WIDTH": "16", "HEIGHT": "16" },
    { "NAME": "s6", "TYPE": "image", "ACCESS": "read_write", "FORMAT": "rgba8", "WIDTH": "16", "HEIGHT": "16" }
  ],
  "PASSES": [
    { "LOCAL_SIZE": [8, 8, 1], "EXECUTION_MODEL": { "TYPE": "2D_IMAGE", "TARGET": "outputImage" } },
    { "LOCAL_SIZE": [8, 8, 1], "EXECUTION_MODEL": { "TYPE": "2D_IMAGE", "TARGET": "outputImage" } }
  ]
}*/

vec4 level(int i) { return vec4(float(i + 1) * 0.1); }
float same(vec4 v, int i) { return distance(v, level(i)) < 0.02 ? 1.0 : 0.0; }

void main()
{
    ivec2 pos = ivec2(gl_GlobalInvocationID.xy);
    if(PASSINDEX == 0)
    {
        kept.value = gain;
        imageStore(s0, pos, level(0));
        imageStore(s1, pos, level(1));
        imageStore(s2, pos, level(2));
        imageStore(s3, pos, level(3));
        imageStore(s4, pos, level(4));
        imageStore(s5, pos, level(5));
        imageStore(s6, pos, level(6));
        return;
    }
    float ok = 1.0;
    ok *= same(imageLoad(s0, pos), 0);
    ok *= same(imageLoad(s1, pos), 1);
    ok *= same(imageLoad(s2, pos), 2);
    ok *= same(imageLoad(s3, pos), 3);
    ok *= same(imageLoad(s4, pos), 4);
    ok *= same(imageLoad(s5, pos), 5);
    ok *= same(imageLoad(s6, pos), 6);
    imageStore(outputImage, pos, vec4(ok, textureLod(picture, vec2(0.5), 0.0).g, kept.value, 1.0));
}
