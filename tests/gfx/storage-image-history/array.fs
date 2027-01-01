/*{
  "DESCRIPTION": "Shows what the previous frame wrote in a PERSISTENT storage image of three layers, and writes white.",
  "CREDIT": "test",
  "ISFVSN": "2.0",
  "INPUTS": [ { "NAME": "history", "TYPE": "image", "ACCESS": "read_write", "PERSISTENT": true, "FORMAT": "rgba8", "IS_ARRAY": true, "LAYERS": 3 } ]
}*/
void main()
{
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec3 lit = vec3(0.0);
    for(int i = 0; i < 3; i++)
    {
        lit = max(lit, imageLoad(history_prev, ivec3(p, i)).rgb);
        imageStore(history, ivec3(p, i), vec4(1.0));
    }
    gl_FragColor = vec4(lit, 1.0);
}
